"""Mango (shop.mango.com) — лише відстеження за посиланням.

Ціни беремо з того самого API, яким користується сайт: online-orchestrator.mango.com/v4/prices/products
(по одному товару, з цінами для кожного кольору). Назву — зі slug у посиланні.
Каталог знижок не підтримуємо: API списку товарів не віддає назв, а ціни — лише по одному товару.
"""
from __future__ import annotations

import re
from urllib.parse import urlsplit

from .base import Category, Product, Store, StoreError

PRICES = "https://online-orchestrator.mango.com/v4/prices/products"
IMAGE = "https://media.mango.com/is/image/punto/{pid}-{color}-002?wid=800"
# /at/de/p/damen/mantel/lange-kleider/doppelreihiger-manteco-wollmantel/37029145/92/00
_URL_RE = re.compile(r"^/([a-z]{2})/[a-z]{2}(?:/[^/]+)*?/p/(?:[^/]+/)*?([^/]+)/(\d{8})(?:/(\d{2}))?")


class Mango(Store):
    key = "mango"
    title = "Mango"

    async def categories(self) -> list[Category]:
        return []

    async def discounted(self, category_id: str) -> list[Product]:
        return []

    def matches_url(self, url: str) -> bool:
        parts = urlsplit(url)
        return parts.netloc.endswith("mango.com") and bool(_URL_RE.match(parts.path))

    async def product_by_url(self, url: str) -> Product:
        parts = urlsplit(url.strip())
        m = _URL_RE.match(parts.path)
        if not m:
            raise StoreError("Не схоже на посилання на товар Mango")
        country, slug, pid, color = m.group(1), m.group(2), m.group(3), m.group(4)
        resp = await self.get(PRICES, {"channelId": "shop", "countryIso": country.upper(), "productId": pid})
        if resp.status_code in (403, 429):
            raise StoreError("Mango блокує запити з цього сервера")
        if resp.status_code != 200:
            raise StoreError(f"Mango відповів {resp.status_code}")
        data = resp.json() or {}
        if not data:
            raise StoreError("Не знайшов ціну цього товару в Mango")
        color = color if color in data else next(iter(data))
        info = (data.get(color) or {}).get("default") or {}
        price = info.get("price")
        if price is None:
            raise StoreError("Не вдалося прочитати ціну товару Mango")
        old = (info.get("previousPrices") or {}).get("originalShop")
        name = slug.replace("-", " ").strip()
        return Product(
            store=self.key, id=f"{pid}:{color}", name=name[:1].upper() + name[1:],
            url=f"https://{parts.netloc}{parts.path}",
            price=round(float(price) * 100),
            old_price=round(float(old) * 100) if old and float(old) > float(price) else None,
            currency=info.get("currency") or "EUR",
            image=IMAGE.format(pid=pid, color=color),
        )
