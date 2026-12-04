from __future__ import annotations

import asyncio
import html
import logging

from aiogram import Bot
from aiogram.exceptions import TelegramForbiddenError

from .db import DB
from .stores import Store, StoreError, format_price

log = logging.getLogger(__name__)

MAX_FAILS = 48  # після стількох невдалих перевірок поспіль (товар зник) — прибираємо


def drop_message(name: str, url: str, old: int, new: int, start: int, currency: str, old_price: int | None) -> str:
    lines = [
        "🔥 <b>Ціна знизилась!</b>",
        f'<a href="{html.escape(url)}">{html.escape(name)}</a>',
        f"Було: <s>{format_price(old, currency)}</s>",
        f"Зараз: <b>{format_price(new, currency)}</b>",
    ]
    if old_price and old_price > new:
        pct = round(100 * (old_price - new) / old_price)
        lines.append(f"Знижка в магазині: −{pct}%")
    if start != old and start > new:
        lines.append(f"Від ціни при додаванні: −{format_price(start - new, currency)}")
    return "\n".join(lines)


async def check_once(bot: Bot, db: DB, stores: dict[str, Store]) -> None:
    items = await db.all()
    if not items:
        return
    log.info("Перевіряю %d відстежуваних речей", len(items))
    cache: dict[str, object] = {}  # url -> Product | Exception: одну річ кількох людей тягнемо один раз
    for item in items:
        store = stores.get(item.store)
        if not store:
            continue
        if item.url not in cache:
            try:
                cache[item.url] = await store.product_by_url(item.url)
            except (StoreError, Exception) as e:  # мережеві збої теж не повинні валити цикл
                cache[item.url] = e
            await asyncio.sleep(1.5)  # не долбимо сайт
        result = cache[item.url]
        if isinstance(result, Exception):
            fails = await db.mark_fail(item.id)
            log.warning("Не вдалося перевірити %s: %s (спроба %d)", item.url, result, fails)
            if fails >= MAX_FAILS:
                await db.delete_by_id(item.id)
                await _send(bot, db, item.user_id, item.id,
                            f"⚠️ Річ <b>{html.escape(item.name)}</b> більше недоступна — прибрав з відстеження.")
            continue
        product = result
        if product.price < item.price:
            text = drop_message(item.name, item.url, item.price, product.price, item.start_price,
                                product.currency, product.old_price)
            await _send(bot, db, item.user_id, item.id, text)
        if product.price != item.price or item.fails:
            await db.update_price(item.id, product.price)


async def _send(bot: Bot, db: DB, user_id: int, item_id: int, text: str) -> None:
    try:
        await bot.send_message(user_id, text, parse_mode="HTML")
    except TelegramForbiddenError:
        # користувач заблокував бота — прибираємо його річ
        await db.delete_by_id(item_id)
    except Exception as e:
        log.warning("Не вдалося надіслати повідомлення %s: %s", user_id, e)


async def watch_loop(bot: Bot, db: DB, stores: dict[str, Store], interval_min: int) -> None:
    await asyncio.sleep(10)
    while True:
        try:
            await check_once(bot, db, stores)
        except Exception:
            log.exception("Помилка в циклі перевірки")
        await asyncio.sleep(interval_min * 60)
