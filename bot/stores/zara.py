from __future__ import annotations

import re
import time
from urllib.parse import parse_qsl, unquote, urlencode, urlsplit, urlunsplit

from .base import Category, Product, Store, StoreError

# Розділи верхнього рівня, які показуємо, і їхні назви в боті
SECTIONS = {
    "ЖІНКИ": "Жінки",
    "ЧОЛОВІКИ": "Чоловіки",
    "WOMAN": "Жінки",
    "MAN": "Чоловіки",
}
# Підрозділ, у якому лежать звичайні категорії товарів
COLLECTION_NAMES = {"КОЛЕКЦІЯ", "COLLECTION", "KOLEKCJA", "KOLLEKTION"}
# Категорії-«збірки», які не є типом одягу
SKIP_WORDS = ("ПЕРЕГЛЯНУТИ ВСЕ", "VIEW ALL", "GIFT", "ВЕЧІРНЯ", "SKI ", "SUMMERY", "WINTER WARDROBE",
              "БЕСТСЕЛЕРИ", "ZARA ATHLETICZ", "ПАРФУМИ",
              "BEST SELLERS", "PARTY", "PERFUME", "SEE ALL", "LINGERIE")

CATEGORIES_TTL = 6 * 3600
_CURRENCY_RE = re.compile(r'"currencyCode"\s*:\s*"([A-Z]{3})"')


class Zara(Store):
    key = "zara"
    title = "Zara"

    def __init__(self, client, locale: str = "ua/uk"):
        super().__init__(client)
        self.locale = locale
        self.base = f"https://www.zara.com/{locale}"
        self._cats: list[Category] = []
        self._cats_at = 0.0
        self._currency = "UAH" if locale.startswith("ua/") else "EUR"

    async def _get_json(self, url: str, params: dict | None = None) -> dict:
        resp = await self.get(url, params=params)
        if resp.status_code == 403:
            raise StoreError("Zara блокує запити з сервера, на якому працює бот (антибот-захист), "
                             "тому за Zara поки стежити не можу 😔 Інші магазини працюють як слід.")
        if resp.status_code != 200:
            raise StoreError(f"Zara відповіла {resp.status_code}")
        try:
            data = resp.json()
        except ValueError as e:
            raise StoreError("Zara повернула не JSON") from e
        if m := _CURRENCY_RE.search(resp.text):
            data["_currency"] = m.group(1)
        return data

    # ---------- категорії ----------
    async def categories(self) -> list[Category]:
        if self._cats and time.time() - self._cats_at < CATEGORIES_TTL:
            return self._cats
        data = await self._get_json(f"{self.base}/categories", {"ajax": "true"})
        result: list[Category] = []
        seen: set[str] = set()
        for top in data.get("categories", []):
            section = SECTIONS.get((top.get("name") or "").strip().upper())
            if not section:
                continue
            for sub in top.get("subcategories", []):
                sub_name = (sub.get("name") or "").strip().upper()  # «КОЛЕКЦІЯ», «НОВА КОЛЕКЦІЯ», «COLLECTION»…
                if not any(w in sub_name for w in COLLECTION_NAMES):
                    continue
                # іноді колекція вкладена ще раз: «НОВА КОЛЕКЦІЯ» → «КОЛЕКЦІЯ» → типи одягу
                inner = [c for c in sub.get("subcategories", [])
                         if (c.get("name") or "").strip().upper() in COLLECTION_NAMES]
                if inner:
                    sub = inner[0]
                for cat in sub.get("subcategories", []):
                    name = (cat.get("name") or "").strip()
                    if cat.get("layout") != "products-category-view" or not name:
                        continue
                    if any(w in name.upper() for w in SKIP_WORDS):
                        continue
                    cid = str(cat["id"])
                    if cid in seen:
                        continue
                    seen.add(cid)
                    result.append(Category(id=cid, name=name.capitalize(), section=section))
        if not result:
            raise StoreError("Не вдалося отримати категорії Zara")
        self._cats, self._cats_at = result, time.time()
        return result

    # ---------- товари зі знижкою ----------
    def _product_url(self, seo: dict) -> str | None:
        keyword, pid, discern = seo.get("keyword"), seo.get("seoProductId"), seo.get("discernProductId")
        if not keyword or not pid:
            return None
        return f"{self.base}/{unquote(keyword)}-p{pid}.html?v1={discern}"

    @staticmethod
    def _image(color: dict) -> str | None:
        media = color.get("pdpMedia") or {}
        url = media.get("url")
        if not url:
            for m in color.get("xmedia") or []:
                if m.get("type") == "image" and m.get("url"):
                    url = m["url"]
                    break
        return url.replace("{width}", "750") if url else None

    def _to_product(self, raw: dict, currency: str, url: str | None = None,
                    color_id: str | None = None) -> Product | None:
        colors = (raw.get("detail") or {}).get("colors") or []
        if not colors:
            return None
        chosen = [c for c in colors if color_id and str(c.get("productId")) == str(color_id)]
        if chosen:
            # посилання на конкретний колір (?v1=…) — стежимо саме за ним
            best = chosen[0]
        else:
            # у пошуку знижок беремо колір з найнижчою ціною
            best = min(colors, key=lambda c: c.get("price") or raw.get("price") or 0)
        price = best.get("price") or raw.get("price")
        if not price:
            return None
        url = url or self._product_url(raw.get("seo") or {})
        if not url:
            return None
        sale_colors = ([best.get("name", "")] if chosen else
                       [c.get("name", "") for c in colors if c.get("oldPrice") and c.get("price") == price])
        return Product(
            store=self.key,
            id=str(best.get("productId") if chosen else raw.get("id")),
            name=(raw.get("name") or "").strip().capitalize(),
            url=url,
            price=int(price),
            old_price=int(best["oldPrice"]) if best.get("oldPrice") else None,
            currency=currency,
            image=self._image(best),
            colors=list(dict.fromkeys(c for c in sale_colors if c)),
        )

    async def discounted(self, category_id: str) -> list[Product]:
        data = await self._get_json(f"{self.base}/category/{category_id}/products", {"ajax": "true"})
        currency = data.get("_currency", self._currency)
        products: dict[str, Product] = {}
        for group in data.get("productGroups", []):
            for el in group.get("elements", []):
                for raw in el.get("commercialComponents", []):
                    if raw.get("type") != "Product":
                        continue
                    p = self._to_product(raw, currency)
                    if not (p and p.on_sale):
                        continue
                    # одна модель може бути в сітці кілька разів (різні кольори)
                    key = (raw.get("seo") or {}).get("seoProductId") or p.id
                    prev = products.get(key)
                    if prev is None or p.discount > prev.discount:
                        if prev:
                            p.colors = list(dict.fromkeys(prev.colors + p.colors))
                        products[key] = p
                    elif prev.price == p.price:
                        prev.colors = list(dict.fromkeys(prev.colors + p.colors))
        return sorted(products.values(), key=lambda p: p.discount, reverse=True)

    # ---------- товар за посиланням ----------
    def matches_url(self, url: str) -> bool:
        parts = urlsplit(url)
        return parts.netloc.endswith("zara.com") and bool(re.search(r"-p\d+\.html", parts.path))

    async def product_by_url(self, url: str) -> Product:
        parts = urlsplit(url.strip())
        query = dict(parse_qsl(parts.query))
        clean_query = {k: v for k, v in query.items() if k in ("v1",)}
        clean_url = urlunsplit(("https", parts.netloc, parts.path, urlencode(clean_query), ""))
        data = await self._get_json(clean_url, {**clean_query, "ajax": "true"})
        raw = data.get("product")
        if not raw:
            raise StoreError("Не знайшов товар за цим посиланням")
        p = self._to_product(raw, data.get("_currency", self._currency), url=clean_url, color_id=query.get("v1"))
        if not p:
            raise StoreError("Не вдалося прочитати ціну товару")
        return p
