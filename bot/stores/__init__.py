from __future__ import annotations

import httpx

from .base import Category, Product, Store, StoreError, format_price, make_client
from .canda import CandA
from .lpp import LPPStore
from .mango import Mango
from .newyorker import NewYorker
from .zara import Zara

__all__ = ["Category", "Product", "Store", "StoreError", "format_price", "make_client", "build_stores", "store_for_url", "COUNTRIES", "build_link_only"]


# Країни: які магазини там працюють і з якою локаллю сайту
COUNTRIES: dict[str, dict] = {
    "ua": {"title": "🇺🇦 Україна", "zara": "ua/uk", "newyorker": ("ua", "UK"), "lpp": "ua/uk",
           "lpp_brands": ["reserved", "cropp", "house", "mohito", "sinsay"]},
    "at": {"title": "🇦🇹 Австрія", "zara": "at/en", "newyorker": ("at", "EN"), "lpp": "at/de",
           "lpp_brands": ["reserved"], "canda": "at/de"},
    "es": {"title": "🇪🇸 Іспанія", "zara": "es/en", "newyorker": ("es", "EN"), "lpp": "es/es",
           "lpp_brands": ["reserved", "cropp", "house", "mohito"], "canda": "es/es"},
    "pt": {"title": "🇵🇹 Португалія", "zara": "pt/en", "newyorker": ("pt", "EN"), "lpp": "pt/pt",
           "lpp_brands": ["reserved"]},  # Cropp, House, Mohito в Португалії онлайн не продають
}
LPP_BRANDS = {
    "reserved": ("Reserved", "reserved.com"),
    "cropp": ("Cropp", "cropp.com"),
    "house": ("House", "housebrand.com"),
    "mohito": ("Mohito", "mohito.com"),
    "sinsay": ("Sinsay", "sinsay.com"),
}


def build_stores(client: httpx.AsyncClient, country: str = "ua") -> dict[str, Store]:
    """Магазини, доступні в країні. Новий магазин = новий клас у цій папці + рядок тут."""
    cfg = COUNTRIES[country]
    stores: list[Store] = [
        Zara(client, cfg["zara"]),
        NewYorker(client, *cfg["newyorker"]),
    ]
    for key in cfg["lpp_brands"]:
        title, domain = LPP_BRANDS[key]
        stores.append(LPPStore(client, key, title, domain, cfg["lpp"]))
    if cfg.get("canda"):
        stores.append(CandA(client, cfg["canda"]))
    return {s.key: s for s in stores}


def build_link_only(client: httpx.AsyncClient) -> dict[str, Store]:
    """Магазини лише для відстеження за посиланням (без каталогу знижок у меню)."""
    return {s.key: s for s in [Mango(client)]}


def store_for_url(stores: dict[str, Store], url: str) -> Store | None:
    for s in stores.values():
        if s.matches_url(url):
            return s
    return None
