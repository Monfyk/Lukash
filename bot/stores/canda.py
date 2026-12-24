"""C&A (c-and-a.com). Дані беремо з window.__REACT_QUERY_STATE__, який сайт уже вбудовує в HTML.

Обмеження: сторінка категорії містить лише перші 60 товарів (решту сайт довантажує в браузері).
Тому окремо показуємо розділ «Sale», де всі товари — зі знижкою.
"""
from __future__ import annotations

import json
import re
import time
from urllib.parse import urlsplit

from ..categories import ALL_WORDS, name_matches
from .base import Category, Product, Store, StoreError

BASE = "https://www.c-and-a.com"
IMG = BASE + "/img/product/q_auto:good,w_750,h_1125,c_pad"
# Мова сайту -> (слаг жінок, слаг чоловіків)
GENDER_SLUGS = {"de": ("damen", "herren"), "es": ("mujer", "hombre"), "en": ("women", "men")}
CLOTHES_TITLES = ("bekleidung", "clothing", "ropa")
SALE_TITLES = ("sale", "promo")
CATEGORIES_TTL = 6 * 3600


def _state(html: str) -> dict[str, dict]:
    i = html.find("window.__REACT_QUERY_STATE__")
    if i < 0:
        raise StoreError("C&A змінили сторінку — не знайшов дані")
    try:
        data = json.JSONDecoder().raw_decode(html, html.index("{", i))[0]
    except ValueError as e:
        raise StoreError("C&A: не вдалося прочитати дані") from e
    return {str(q["queryKey"][0]): q["state"].get("data") or {} for q in data.get("queries", [])}


def _image(img: dict | None) -> str | None:
    if not img or not img.get("file"):
        return None
    return f"{IMG}/{img['file'].split('/', 1)[0]}{img.get('folder', '/productimages')}/{img['file'].split('/', 1)[-1]}"


class CandA(Store):
    key = "canda"
    title = "C&A"

    def __init__(self, client, locale: str = "at/de"):
        super().__init__(client)
        self.locale = locale
        self._cats: list[Category] = []
        self._urls: dict[str, str] = {}
        self._cats_at = 0.0

    async def _html(self, url: str) -> str:
        resp = await self.get(url)
        if resp.status_code == 404:
            raise StoreError("Сторінку не знайдено")
        if resp.status_code != 200:
            raise StoreError(f"C&A відповів {resp.status_code}")
        return resp.text

    # ---------- категорії ----------
    async def categories(self) -> list[Category]:
        if self._cats and time.time() - self._cats_at < CATEGORIES_TTL:
            return self._cats
        women, men = GENDER_SLUGS[self.locale.split("/")[-1]]
        html = await self._html(f"{BASE}/{self.locale}/shop/{women}")
        nav = (_state(html).get("navigation") or {}).get("navigation") or {}
        gender_by_url = {f"/{self.locale}/shop/{women}": "Жінки", f"/{self.locale}/shop/{men}": "Чоловіки"}
        cats, urls = [], {}
        for top in nav.get("navigationItems") or []:
            section = gender_by_url.get((top.get("target") or {}).get("url"))
            if not section:
                continue
            for child in self._children(top):
                title = (child.get("title") or "").strip()
                url = (child.get("target") or {}).get("url")
                if title.lower() in CLOTHES_TITLES:
                    for c in self._children(child):
                        self._add(cats, urls, section, c)
                elif title.lower() in SALE_TITLES and url:
                    self._add(cats, urls, section, child, name="Sale (усе зі знижкою)")
        if not cats:
            raise StoreError("Не вдалося отримати категорії C&A")
        self._cats, self._urls, self._cats_at = cats, urls, time.time()
        return cats

    @staticmethod
    def _children(node: dict) -> list[dict]:
        out = []
        for k, v in node.items():
            if k != "navigationItemTeaser" and isinstance(v, list) and v and isinstance(v[0], dict) and "title" in v[0]:
                out += v
        return out

    @staticmethod
    def _add(cats: list, urls: dict, section: str, node: dict, name: str | None = None) -> None:
        title = (node.get("title") or "").strip()
        url = (node.get("target") or {}).get("url")
        if not url or not title or (name is None and not name_matches(title, ALL_WORDS)):
            return
        cid = str(len(urls))
        urls[cid] = url
        cats.append(Category(id=cid, name=name or title, section=section))

    # ---------- товари ----------
    def _product(self, raw: dict, variant: dict, name: str | None = None) -> Product | None:
        price = (variant.get("price") or {})
        current, strike = price.get("grossPrice"), price.get("strikePrice")
        if current is None:
            return None
        uri = variant.get("uri") or raw.get("uri")
        color = (variant.get("color") or {}).get("label")
        return Product(
            store=self.key, id=f"{raw.get('usim')}/{(variant.get('color') or {}).get('colorCode')}",
            name=(name or raw.get("name") or "").strip(), url=BASE + uri if uri and uri.startswith("/") else (uri or ""),
            price=round(float(current) * 100),
            old_price=round(float(strike) * 100) if strike and float(strike) > float(current) else None,
            currency=price.get("currency") or "EUR",
            image=_image(variant.get("modelImage") or variant.get("variantImage")
                         or ((variant.get("images") or [None])[0])),
            colors=[color] if color else [],
        )

    async def discounted(self, category_id: str) -> list[Product]:
        if category_id not in self._urls:
            await self.categories()
        url = self._urls.get(category_id)
        if not url:
            raise StoreError("Невідома категорія")
        state = _state(await self._html(BASE + url))
        pages = (state.get("list.infinite") or {}).get("pages") or []
        products: dict[str, Product] = {}
        for page in pages:
            for raw in (page.get("list") or {}).get("products") or []:
                for v in raw.get("variants") or []:
                    p = self._product(raw, v)
                    if p and p.on_sale and p.url:
                        products.setdefault(p.url, p)
        return sorted(products.values(), key=lambda p: p.discount, reverse=True)

    # ---------- товар за посиланням ----------
    def matches_url(self, url: str) -> bool:
        parts = urlsplit(url)
        return parts.netloc.endswith("c-and-a.com") and bool(re.search(r"-\d{5,}(/\d+)?/?$", parts.path))

    async def product_by_url(self, url: str) -> Product:
        parts = urlsplit(url.strip())
        clean = f"{BASE}{parts.path}"
        page = (_state(await self._html(clean)).get("productPage") or {}).get("productPage") or {}
        raw = page.get("product") or {}
        variants = raw.get("variants") or []
        if not variants:
            raise StoreError("Не знайшов товар за цим посиланням")
        color = str(page.get("colorId") or "")
        variant = next((v for v in variants if str((v.get("color") or {}).get("colorCode")) == color), variants[0])
        p = self._product({**raw, "uri": parts.path}, {**variant, "uri": parts.path}, name=page.get("productName"))
        if not p:
            raise StoreError("Не вдалося прочитати ціну товару")
        return p
