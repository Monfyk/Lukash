"""Mango (shop.mango.com).

Дані — з тих самих API, якими користується сайт:
  * меню з каталогами розпродажу за типами: api.shop.mango.com/ecs/menu-service/v5/menu
    (каталоги виду «rebajas_she.vaqueros_she» — «Sale → Jeans» для жінок);
  * товари каталогу (лише id і колір): api.shop.mango.com/cs/product-lists-drive-thru/v2/…/catalogs/{id};
  * ціни товару по кольорах: online-orchestrator.mango.com/v4/prices/products;
  * назва й адреса товару: online-orchestrator.mango.com/v4/products.
Ціни й назви API віддає лише по одному товару, тому з кожного каталогу беремо перші MAX_ITEMS речей.
"""
from __future__ import annotations

import asyncio
import re
import time
from urllib.parse import urlsplit

from .base import Category, Product, Store, StoreError

API = "https://api.shop.mango.com"
ORCH = "https://online-orchestrator.mango.com"
SITE = "https://shop.mango.com"
MEDIA = "https://media.mango.com"
MAX_ITEMS = 36          # скільки товарів каталогу перевіряти (кожен — 2 запити)
PARALLEL = 5            # одночасних маленьких запитів до API
CATEGORIES_TTL = 6 * 3600
SECTIONS = {"she": "Жінки", "he": "Чоловіки"}
# labelId меню -> назва категорії (беремо лише одяг і взуття)
NAMES = {
    "abrigos": "Пальта", "vestidosymonos": "Сукні та комбінезони", "vestidos": "Сукні",
    "jerseisycardigans": "Светри та кардигани", "jerseis": "Светри", "cardigans": "Кардигани",
    "chaquetasyamericanas": "Куртки та жакети", "chaquetas": "Куртки", "abrigosychaquetas": "Куртки та пальта",
    "zapatos": "Взуття", "vaqueros": "Джинси", "pantalones": "Штани", "blazers": "Блейзери",
    "camisas": "Сорочки та блузки", "faldas": "Спідниці", "tops": "Топи", "camisetas": "Футболки",
    "polos": "Поло", "shorts": "Шорти", "bermudas": "Шорти", "gabardinasyparkas": "Тренчі та парки (куртки)",
    "sudaderas": "Світшоти", "trajes": "Костюми", "piel": "Шкіряні речі",
}
# /at/de/p/damen/mantel/lange-kleider/doppelreihiger-manteco-wollmantel/37029145/92/00
_URL_RE = re.compile(r"^/([a-z]{2})/([a-z]{2})(?:/[^/]+)*?/p/(?:[^/]+/)*?([^/]+)/(\d{8})(?:/([A-Z0-9]{2}))?")


def _label_key(label_id: str) -> str:
    """'she.vaqueros' / 'seo.shop.blazers_she' -> 'vaqueros' / 'blazers'."""
    return re.sub(r"_(she|he)$", "", (label_id or "").split(".")[-1])


class Mango(Store):
    key = "mango"
    title = "Mango"

    def __init__(self, client, country: str = "at", lang: str = "de"):
        super().__init__(client)
        self.country, self.lang = country, lang
        self._cats: list[Category] = []
        self._cats_at = 0.0

    async def _json(self, url: str, params: dict):
        resp = await self.get(url, params)
        if resp.status_code in (403, 429):
            raise StoreError("Mango блокує запити з цього сервера")
        if resp.status_code == 404:
            return None
        if resp.status_code != 200:
            raise StoreError(f"Mango відповів {resp.status_code}")
        return resp.json()

    # ---------- категорії ----------
    async def categories(self) -> list[Category]:
        if self._cats and time.time() - self._cats_at < CATEGORIES_TTL:
            return self._cats
        menu = await self._json(f"{API}/ecs/menu-service/v5/menu",
                                {"channelId": "shop", "countryIso": self.country.upper(), "languageIso": self.lang})
        cats: dict[str, Category] = {}

        def walk(node):
            if isinstance(node, dict):
                cid = node.get("catalogId") or ""
                m = re.match(r"^rebajas_(she|he)\.\w+$", cid)
                if node.get("type") == "CATALOG" and m:
                    name = NAMES.get(_label_key(node.get("labelId", "")))
                    if name and cid not in cats:
                        cats[cid] = Category(id=cid, name=name, section=SECTIONS[m.group(1)])
                for v in node.values():
                    walk(v)
            elif isinstance(node, list):
                for v in node:
                    walk(v)

        walk(menu or {})
        if not cats:
            raise StoreError("Зараз у Mango немає розпродажу в цій країні")
        self._cats, self._cats_at = list(cats.values()), time.time()
        return self._cats

    # ---------- товари зі знижкою ----------
    async def _price(self, pid: str) -> dict:
        return await self._json(f"{ORCH}/v4/prices/products",
                                {"channelId": "shop", "countryIso": self.country.upper(), "productId": pid}) or {}

    async def _info(self, pid: str) -> dict:
        return await self._json(f"{ORCH}/v4/products", {"productId": pid, "countryIso": self.country.upper(),
                                                         "languageIso": self.lang, "channelId": "shop"}) or {}

    def _make(self, pid: str, color: str, prices: dict, info: dict, image_id: str = "002") -> Product | None:
        color = color if color in prices else next(iter(prices), color)
        p = (prices.get(color) or {}).get("default") or {}
        price = p.get("price")
        if price is None:
            return None
        old = (p.get("previousPrices") or {}).get("originalShop")
        path = info.get("url") or f"/{self.country}/{self.lang}/p/x/x/x/{pid}"
        color_label = next((c.get("label") for c in info.get("colors") or [] if c.get("id") == color), None)
        return Product(
            store=self.key, id=f"{pid}:{color}", name=(info.get("name") or "Mango").strip(),
            url=f"{SITE}{path}/{color}/00" if path.rstrip("/").endswith(pid) else f"{SITE}{path}",
            price=round(float(price) * 100),
            old_price=round(float(old) * 100) if old and float(old) > float(price) else None,
            currency=p.get("currency") or "EUR",
            image=f"{info.get('assetsDomain') or MEDIA}/is/image/punto/{pid}-{color}-{image_id}?wid=800&fmt=jpeg",
            colors=[color_label] if color_label else [],
        )

    async def discounted(self, category_id: str) -> list[Product]:
        data = await self._json(
            f"{API}/cs/product-lists-drive-thru/v2/channels/shop/countries/{self.country}/catalogs/{category_id}",
            {"languageIso": self.lang, "page": 1})
        items, seen = [], set()
        for it in (data or {}).get("items") or []:
            k = (it.get("productId"), it.get("colorId"))
            if k[0] and k not in seen:
                seen.add(k)
                items.append(it)
            if len(items) >= MAX_ITEMS:
                break
        sem = asyncio.Semaphore(PARALLEL)

        async def one(it) -> Product | None:
            async with sem:
                try:
                    prices = await self._price(it["productId"])
                    p = (prices.get(it["colorId"]) or {}).get("default") or {}
                    if not (p.get("previousPrices") or {}).get("originalShop"):
                        return None  # без знижки — назву навіть не запитуємо
                    info = await self._info(it["productId"])
                except Exception:  # одна річ не повинна зривати весь список
                    return None
            return self._make(it["productId"], it["colorId"], prices, info,
                              (it.get("media") or {}).get("portraitId") or "002")

        products = [p for p in await asyncio.gather(*(one(it) for it in items)) if p and p.on_sale]
        return sorted(products, key=lambda p: p.discount, reverse=True)

    # ---------- товар за посиланням ----------
    def matches_url(self, url: str) -> bool:
        parts = urlsplit(url)
        return parts.netloc.endswith("mango.com") and bool(_URL_RE.match(parts.path))

    async def product_by_url(self, url: str) -> Product:
        parts = urlsplit(url.strip())
        m = _URL_RE.match(parts.path)
        if not m:
            raise StoreError("Не схоже на посилання на товар Mango")
        country, lang, slug, pid, color = m.groups()
        local = Mango(self.client, country, lang)  # ціни й назва — для країни з посилання
        prices = await local._price(pid)
        if not prices:
            raise StoreError("Не знайшов ціну цього товару в Mango")
        try:
            info = await local._info(pid)
        except StoreError:
            info = {}
        if not info.get("name"):
            name = slug.replace("-", " ").strip()
            info = {**info, "name": name[:1].upper() + name[1:]}
        p = local._make(pid, color or "", prices, info)
        if not p:
            raise StoreError("Не вдалося прочитати ціну товару Mango")
        p.url = f"https://{parts.netloc}{parts.path}"  # стежимо саме за тим, що надіслав користувач
        return p
