from __future__ import annotations

import httpx

from .base import Category, Product, Store, StoreError, format_price, make_client
from .lpp import LPPStore
from .newyorker import NewYorker
from .zara import Zara

__all__ = ["Category", "Product", "Store", "StoreError", "format_price", "make_client", "build_stores", "store_for_url"]


def build_stores(client: httpx.AsyncClient, zara_locale: str) -> dict[str, Store]:
    """Реєстр магазинів. Новий магазин = новий клас у цій папці + рядок тут."""
    stores: list[Store] = [
        Zara(client, zara_locale),
        NewYorker(client),
        LPPStore(client, "reserved", "Reserved", "reserved.com"),
        LPPStore(client, "cropp", "Cropp", "cropp.com"),
        LPPStore(client, "house", "House", "housebrand.com"),
        LPPStore(client, "mohito", "Mohito", "mohito.com"),
    ]
    return {s.key: s for s in stores}


def store_for_url(stores: dict[str, Store], url: str) -> Store | None:
    for s in stores.values():
        if s.matches_url(url):
            return s
    return None
