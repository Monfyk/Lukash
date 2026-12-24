from __future__ import annotations

import asyncio
import logging
from dataclasses import dataclass, field

import httpx

USER_AGENT = (
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
)


@dataclass
class Category:
    id: str
    name: str
    section: str  # напр. "Жінки" / "Чоловіки"


@dataclass
class Product:
    store: str
    id: str
    name: str
    url: str
    price: int  # у мінімальних одиницях (копійки/центи)
    old_price: int | None = None
    currency: str = "UAH"
    image: str | None = None
    colors: list[str] = field(default_factory=list)
    country: str | None = None  # заповнюється в пошуку «з усіх країн»
    others: list[str] = field(default_factory=list)  # ціни тієї ж речі в інших країнах

    @property
    def on_sale(self) -> bool:
        return bool(self.old_price and self.old_price > self.price)

    @property
    def discount(self) -> int:
        if not self.on_sale:
            return 0
        return round(100 * (self.old_price - self.price) / self.old_price)


class StoreError(Exception):
    pass


class Store:
    """Базовий клас магазину. Щоб додати новий магазин — успадкуй і зареєструй у stores/__init__.py."""

    key: str = ""
    title: str = ""

    def __init__(self, client: httpx.AsyncClient):
        self.client = client

    async def get(self, url: str, params: dict | None = None, tries: int = 3) -> httpx.Response:
        """GET з повторами на мережевих збоях і 5xx."""
        last: Exception | None = None
        for attempt in range(tries):
            try:
                resp = await self.client.get(url, params=params)
                if resp.status_code < 500:
                    return resp
                last = StoreError(f"{self.title} відповів {resp.status_code}")
            except httpx.HTTPError as e:
                last = e
            await asyncio.sleep(1.5 * (attempt + 1))
        logging.getLogger(__name__).warning("GET %s failed: %s", url, last)
        raise StoreError(f"{self.title} зараз не відповідає") from last

    async def categories(self) -> list[Category]:
        raise NotImplementedError

    async def discounted(self, category_id: str) -> list[Product]:
        raise NotImplementedError

    def matches_url(self, url: str) -> bool:
        raise NotImplementedError

    async def product_by_url(self, url: str) -> Product:
        raise NotImplementedError


def make_client() -> httpx.AsyncClient:
    return httpx.AsyncClient(
        headers={
            "User-Agent": USER_AGENT,
            "Accept": "application/json, text/plain, */*",
            "Accept-Language": "uk-UA,uk;q=0.9,en;q=0.8",
        },
        timeout=httpx.Timeout(30.0),
        follow_redirects=True,
    )


def format_price(amount: int, currency: str) -> str:
    value = amount / 100
    text = f"{value:,.0f}" if value == int(value) else f"{value:,.2f}"
    text = text.replace(",", " ")
    symbol = {"UAH": "грн", "EUR": "€", "PLN": "zł", "USD": "$", "GBP": "£"}.get(currency, currency)
    return f"{text} {symbol}"
