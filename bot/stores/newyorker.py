from __future__ import annotations

import re
import time
from urllib.parse import urlsplit

from .base import Category, Product, Store, StoreError

API = "https://api.newyorker.de/csp/products/public"
IMAGES = "https://api.newyorker.de/csp/images/image/public"

GENDERS = {"FEMALE": ("women", "Жінки"), "MALE": ("men", "Чоловіки")}
# Внутрішні (німецькі) назви категорій New Yorker -> українські
CATEGORY_NAMES = {k.lower(): v for k, v in {
    "Jacken": "Куртки",
    "jacken_westen_maentel": "Куртки, жилети, пальта",
    "sweatshirts_pullover": "Світшоти та светри",
    "Sweatshirts": "Світшоти",
    "Strick": "Трикотаж",
    "Hemden": "Сорочки",
    "Blusen": "Блузки",
    "T-Shirts": "Футболки",
    "tops_t-shirts": "Топи та футболки",
    "Hosen": "Штани",
    "denim": "Джинси",
    "Jeans": "Джинси",
    "kleider_jumpsuits": "Сукні та комбінезони",
    "Roecke": "Спідниці",
    "Blazer": "Блейзери",
    "matching_sets": "Комплекти",
    "underwear_socken": "Білизна та шкарпетки",
    "underwear_sleepwear": "Білизна та піжами",
    "Schuhe": "Взуття",
    "Taschen": "Сумки",
    "Accessoires": "Аксесуари",
    "Beauty": "Краса",
    "Sport": "Спорт",
    "Shorts": "Шорти",
    "Bademode": "Купальники",
}.items()}
CATEGORIES_TTL = 6 * 3600
MAX_ITEMS = 240
_URL_RE = re.compile(r"/detail/([\w.]+)/(\w+)")


class NewYorker(Store):
    key = "newyorker"
    title = "New Yorker"

    def __init__(self, client, country: str = "ua", lang: str = "UK"):
        super().__init__(client)
        self.country = country
        self.lang = lang
        self._cats: list[Category] = []
        self._subs: dict[str, str] = {}  # category id -> рядок фільтра web_category
        self._cats_at = 0.0

    async def _json(self, url: str, params: dict | None = None):
        resp = await self.get(url, params)
        if resp.status_code == 404:
            raise StoreError("Товар не знайдено")
        if resp.status_code != 200:
            raise StoreError(f"New Yorker відповів {resp.status_code}")
        return resp.json()

    # ---------- категорії ----------
    async def categories(self) -> list[Category]:
        if self._cats and time.time() - self._cats_at < CATEGORIES_TTL:
            return self._cats
        data = await self._json(f"{API}/v2/filters", {"country": self.country})
        cats, subs = [], {}
        for gender, (key, section) in GENDERS.items():
            for c in (data.get(key) or {}).get("categories", []):
                if self.country not in (c.get("countries") or [self.country]):
                    continue
                name = c.get("name")
                cid = f"{gender}.{name}"
                subs[cid] = ",".join([name] + [s["name"] for s in c.get("filters") or []])
                cats.append(Category(id=cid, name=CATEGORY_NAMES.get(name.lower(), name.replace("_", " ").capitalize()),
                                     section=section))
        if not cats:
            raise StoreError("Не вдалося отримати категорії New Yorker")
        self._cats, self._subs, self._cats_at = cats, subs, time.time()
        return cats

    # ---------- розбір товару ----------
    def _name(self, raw: dict) -> str:
        descs = {d.get("language"): d.get("description") for d in raw.get("descriptions") or []}
        name = descs.get(self.lang) or descs.get("EN") or raw.get("maintenance_group") or "Товар"
        brand = raw.get("brand")
        return f"{brand} · {name}" if brand else name

    def _to_product(self, raw: dict, variant_id: str | None = None) -> Product | None:
        variants = raw.get("variants") or []
        if variant_id:
            variants = [v for v in variants if v.get("id") == variant_id] or variants
        if not variants:
            return None
        best = min(variants, key=lambda v: v.get("current_price") or 1e12)
        price, orig = best.get("current_price"), best.get("original_price")
        if price is None:
            return None
        images = best.get("images") or []
        image = f"{IMAGES}/{images[0]['key']}?res=high&frame=2_3" if images else None
        pid = raw.get("id")
        return Product(
            store=self.key,
            id=f"{pid}/{best.get('id')}",
            name=self._name(raw),
            url=f"https://www.newyorker.de/{self.country}/products/detail/{pid}/{best.get('id')}",
            price=round(float(price) * 100),
            old_price=round(float(orig) * 100) if orig and float(orig) > float(price) else None,
            currency=best.get("currency") or "UAH",
            image=image,
        )

    # ---------- товари зі знижкою ----------
    async def discounted(self, category_id: str) -> list[Product]:
        if category_id not in self._subs:
            await self.categories()
        gender = category_id.split(".", 1)[0]
        web_category = self._subs.get(category_id)
        if not web_category:
            raise StoreError("Невідома категорія")
        products: dict[str, Product] = {}
        offset, limit = 0, 60
        while offset < MAX_ITEMS:
            params = {
                "limit": limit, "offset": offset,
                "filters[country]": self.country,
                "filters[gender]": gender,
                "filters[web_category]": web_category,
                "filters[sale]": "true",
            }
            data = await self._json(f"{API}/query", params)
            items = data.get("items") or []
            for raw in items:
                sale_variants = [v for v in raw.get("variants") or []
                                 if v.get("original_price") and v.get("current_price") is not None
                                 and v["current_price"] < v["original_price"]]
                if not sale_variants:
                    continue
                best = max(sale_variants, key=lambda v: 1 - v["current_price"] / v["original_price"])
                p = self._to_product(raw, best.get("id"))
                if p and p.on_sale:
                    products.setdefault(raw.get("id"), p)
            offset += limit
            if offset >= (data.get("totalCount") or 0) or not items:
                break
        return sorted(products.values(), key=lambda p: p.discount, reverse=True)

    # ---------- товар за посиланням ----------
    def matches_url(self, url: str) -> bool:
        return "newyorker.de" in urlsplit(url).netloc and bool(_URL_RE.search(url))

    async def product_by_url(self, url: str) -> Product:
        m = _URL_RE.search(url)
        if not m:
            raise StoreError("Не схоже на посилання на товар New Yorker")
        pid, vid = m.groups()
        path = urlsplit(url).path.strip("/").split("/")
        country = path[0] if path and len(path[0]) == 2 else self.country
        raw = await self._json(f"{API}/product/{pid}", {"country": country})
        p = self._to_product(raw, vid)
        if not p:
            raise StoreError("Не вдалося прочитати ціну товару")
        return p
