"""Бренди групи LPP: Reserved, Cropp, House, Mohito — однаковий движок сайту.

Дані беремо з того, що сайт уже віддає в HTML:
  * дерево категорій — JSON {"tree": [...]} у шапці сторінки;
  * товари категорії — масив `products: [...]` у window.getCatalogData;
  * товар — `"mobileFinalPrice"` / `"mobileRegularPrice"` і schema.org ld+json.
"""
from __future__ import annotations

import json
import re
import time
from urllib.parse import urlsplit

from .base import Category, Product, Store, StoreError

GENDER = {"WOMAN": "Жінки", "WOMEN": "Жінки", "MAN": "Чоловіки", "MEN": "Чоловіки"}
CLOTHES = {"CLOTHES", "ALL"}
# Показуємо лише категорії-типи одягу (без «Joy to all», «Xmas», колабів тощо)
TYPE_WORDS = (
    "джинс", "штан", "куртк", "пальт", "пухов", "светр", "світшот", "cвітшот", "худі", "футбол", "топ",
    "сорочк", "блузк", "сукн", "спідниц", "шорт", "піджак", "костюм", "комплект", "kомплект", "кардиган",
    "верхній одяг", "взутт", "трикотаж", "в’язан", "розпродаж", "спеціальна пропозиція", "special offer",
    "поло", "лонгслів",
)
CATEGORIES_TTL = 6 * 3600


def _decode_at(text: str, marker: str, start: str):
    """Знаходить marker і декодує JSON, що починається з першого символу `start` від нього."""
    i = text.find(marker)
    if i < 0:
        return None
    try:
        return json.JSONDecoder().raw_decode(text, text.index(start, i))[0]
    except ValueError:
        return None


def _num(value) -> float | None:
    if value is None:
        return None
    if isinstance(value, (int, float)):
        return float(value)
    cleaned = re.sub(r"[^\d.,]", "", str(value)).replace(",", ".")
    try:
        return float(cleaned) if cleaned else None
    except ValueError:
        return None


class LPPStore(Store):
    def __init__(self, client, key: str, title: str, domain: str, locale: str = "ua/uk",
                 default_section: str = "Жінки"):
        super().__init__(client)
        self.key, self.title, self.domain = key, title, domain
        self.base = f"https://www.{domain}/{locale}/"
        self.default_section = default_section
        self._cats: list[Category] = []
        self._urls: dict[str, str] = {}
        self._cats_at = 0.0

    async def _html(self, url: str) -> str:
        resp = await self.get(url)
        if resp.status_code == 404:
            raise StoreError("Сторінку не знайдено")
        if resp.status_code != 200:
            raise StoreError(f"{self.title} відповів {resp.status_code}")
        return resp.text

    # ---------- категорії ----------
    async def categories(self) -> list[Category]:
        if self._cats and time.time() - self._cats_at < CATEGORIES_TTL:
            return self._cats
        html = await self._html(self.base)
        tree = (_decode_at(html, '{"tree":[', "{") or {}).get("tree") or []
        found: list[tuple[str, dict]] = []

        def take(parent: dict, section: str):
            for c in parent.get("children") or []:
                found.append((section, c))

        genders = [n for n in tree if (n.get("system_name") or "").strip().upper() in GENDER]
        for g in genders:
            section = GENDER[g["system_name"].strip().upper()]
            clothes = [c for c in g.get("children") or []
                       if (c.get("system_name") or "").strip().upper() in CLOTHES
                       or (c.get("name") or "").strip().lower() == "одяг"]
            for parent in clothes or [g]:
                take(parent, section)
        if not genders:  # бренд лише для одної статі (Mohito)
            for n in tree:
                if (n.get("system_name") or "").strip().upper() in CLOTHES:
                    take(n, self.default_section)

        cats, urls, seen = [], {}, set()
        for section, c in found:
            name, url = (c.get("name") or "").strip(), c.get("url")
            if not url or "PRODUCTS" not in (c.get("display_mode") or ""):
                continue
            if not any(w in name.lower() for w in TYPE_WORDS) or url in seen:
                continue
            seen.add(url)
            cid = str(c.get("id"))
            urls[cid] = url
            cats.append(Category(id=cid, name=name[:1].upper() + name[1:], section=section))
        if not cats:
            raise StoreError(f"Не вдалося отримати категорії {self.title}")
        self._cats, self._urls, self._cats_at = cats, urls, time.time()
        return cats

    # ---------- товари зі знижкою ----------
    @staticmethod
    def _image(raw: dict) -> str | None:
        photo = raw.get("previewPhoto") or raw.get("photo")
        if isinstance(photo, str) and photo.startswith("http"):
            return photo.replace("/cache/40/", "/cache/850/").replace("/cache/160/", "/cache/850/")
        first = raw.get("firstPhoto") or {}
        if (first.get("sizes") or {}).get("medium"):
            return first["sizes"]["medium"]
        imgs = raw.get("img") or []
        return imgs[0] if imgs else None

    async def discounted(self, category_id: str) -> list[Product]:
        if category_id not in self._urls:
            await self.categories()
        url = self._urls.get(category_id)
        if not url:
            raise StoreError("Невідома категорія")
        html = await self._html(url)
        items = _decode_at(html, "products: [", "[") or []
        currency = (re.search(r"currency:\s*'([A-Z]{3})'", html) or [None, "UAH"])[1]
        products: dict[str, Product] = {}
        for item in items:
            # кожен колір — окремий товар зі своєю ціною
            for opt in item.get("colorOptions") or [item]:
                prices = opt.get("prices") or opt
                price = _num(prices.get("mobileFinalPrice") or prices.get("finalPrice"))
                old = _num(prices.get("mobileRegularPrice") or prices.get("price"))
                link = opt.get("url") or item.get("url")
                if not price or not old or old <= price or not link:
                    continue
                color = (opt.get("color") or {}).get("name") if isinstance(opt.get("color"), dict) else None
                p = Product(
                    store=self.key, id=str(opt.get("sku") or link), name=(opt.get("name") or item.get("name") or "").strip(),
                    url=link, price=round(price * 100), old_price=round(old * 100), currency=currency,
                    image=self._image(item if opt is item else {**opt, "firstPhoto": item.get("firstPhoto")}),
                    colors=[color] if color else [],
                )
                if link not in products:
                    products[link] = p
        return sorted(products.values(), key=lambda p: p.discount, reverse=True)

    # ---------- товар за посиланням ----------
    def matches_url(self, url: str) -> bool:
        host = urlsplit(url).netloc
        return host == f"www.{self.domain}" or host == self.domain

    async def product_by_url(self, url: str) -> Product:
        parts = urlsplit(url.strip())
        clean = f"https://{parts.netloc}{parts.path}"
        html = await self._html(clean)
        ld = None
        for m in re.finditer(r'<script type="application/ld\+json"[^>]*>(.*?)</script>', html, re.S):
            try:
                data = json.loads(m.group(1))
            except ValueError:
                continue
            if isinstance(data, dict) and data.get("@type") == "Product":
                ld = data
                break
        final = re.search(r'"mobileFinalPrice":\s*"?([\d.]+)', html)
        regular = re.search(r'"mobileRegularPrice":\s*"?([\d.]+)', html)
        price = _num(final.group(1)) if final else _num(((ld or {}).get("offers") or {}).get("price"))
        if not price:
            raise StoreError("Не вдалося прочитати ціну товару")
        old = _num(regular.group(1)) if regular else None
        offers = (ld or {}).get("offers") or {}
        name = (ld or {}).get("name") or (re.search(r"<title>(.*?)</title>", html, re.S) or [None, "Товар"])[1].strip()
        return Product(
            store=self.key, id=(ld or {}).get("sku") or clean, name=name, url=clean,
            price=round(price * 100), old_price=round(old * 100) if old and old > price else None,
            currency=offers.get("priceCurrency") or "UAH", image=(ld or {}).get("image"),
        )
