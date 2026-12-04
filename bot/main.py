from __future__ import annotations

import asyncio
import hashlib
import html
import logging
import os
import re
import ssl
import time

from aiogram import Bot, Dispatcher, F, Router
from aiogram.client.default import DefaultBotProperties
from aiogram.client.session.aiohttp import AiohttpSession
from aiogram.filters import Command, CommandStart
from aiogram.types import (
    CallbackQuery,
    InlineKeyboardButton,
    InlineKeyboardMarkup,
    KeyboardButton,
    Message,
    ReplyKeyboardMarkup,
)

from . import config
from .db import DB
from .stores import Product, Store, StoreError, build_stores, format_price, make_client, store_for_url
from .watcher import watch_loop

log = logging.getLogger(__name__)
router = Router()

BTN_SALES = "🔥 Знижки"
BTN_TRACKED = "📌 Мої відстеження"
BTN_HELP = "❓ Допомога"
PAGE_SIZE = 6
RESULTS_TTL = 15 * 60
URL_RE = re.compile(r"https?://\S+")

# Режим «Усі бренди»: тип одягу -> ключові слова в назвах категорій магазинів
ALL_SECTIONS = ["Жінки", "Чоловіки"]
ALL_TYPES: list[tuple[str, tuple[str, ...]]] = [
    ("Джинси", ("джинс",)),
    ("Штани", ("штан",)),
    ("Куртки / пальта", ("куртк", "пальт", "пухов", "верхній одяг")),
    ("Светри / трикотаж", ("светр", "трикотаж", "в’язан", "кардиган", "джемпер")),
    ("Світшоти / худі", ("світшот", "cвітшот", "светшот", "худі")),
    ("Футболки / топи", ("футбол", "топ", "лонгслів", "поло")),
    ("Сорочки / блузки", ("сорочк", "блузк")),
    ("Сукні", ("сукн",)),
    ("Спідниці", ("спідниц",)),
    ("Шорти", ("шорт",)),
    ("Піджаки / блейзери", ("піджак", "блейзер")),
    ("Взуття", ("взутт",)),
]

MAIN_KB = ReplyKeyboardMarkup(
    keyboard=[[KeyboardButton(text=BTN_SALES), KeyboardButton(text=BTN_TRACKED)], [KeyboardButton(text=BTN_HELP)]],
    resize_keyboard=True,
)

HELP_TEXT = (
    "Що я вмію:\n\n"
    f"<b>{BTN_SALES}</b> — обери бренд і категорію (джинси, куртки, футболки…), "
    "і я покажу речі, на які зараз є знижка, від найбільшої. "
    "Або натисни <b>🛍 Усі бренди разом</b> — і побачиш, напр., усі джинси зі знижкою з усіх магазинів.\n\n"
    "<b>Відстеження</b> — просто надішли мені посилання на річ з будь-якого підтримуваного магазину. "
    "Я запам'ятаю ціну і напишу, щойно вона знизиться.\n\n"
    f"<b>{BTN_TRACKED}</b> — список речей, за якими я стежу, там же можна їх прибрати.\n\n"
    "Підтримувані магазини: {stores}"
)

# Спільний стан (заповнюється в main)
stores: dict[str, Store] = {}
db: DB


class Cache:
    """Кеш результатів категорій + короткі id для посилань (callback_data ≤ 64 байт)."""

    def __init__(self) -> None:
        self.results: dict[tuple[str, str], tuple[float, list[Product]]] = {}
        self.urls: dict[str, tuple[str, str]] = {}  # short -> (store, url)

    async def discounted(self, store: Store, cat_id: str) -> list[Product]:
        key = (store.key, cat_id)
        hit = self.results.get(key)
        if hit and time.time() - hit[0] < RESULTS_TTL:
            return hit[1]
        products = await store.discounted(cat_id)
        self.results[key] = (time.time(), products)
        return products

    async def discounted_all(self, section: str, type_idx: int) -> tuple[list[Product], list[str]]:
        """Знижки на тип одягу з усіх магазинів. Повертає (товари, магазини з помилкою)."""
        key = ("*", f"{section}:{type_idx}")
        hit = self.results.get(key)
        if hit and time.time() - hit[0] < RESULTS_TTL:
            return hit[1], []
        words = ALL_TYPES[type_idx][1]

        async def one(store: Store) -> list[Product]:
            cats = [c for c in await store.categories()
                    if c.section == section and any(w in c.name.lower() for w in words)]
            found: list[Product] = []
            for c in cats:
                found += await self.discounted(store, c.id)
            return found

        stores_list = list(stores.values())
        results = await asyncio.gather(*(one(st) for st in stores_list), return_exceptions=True)
        merged: dict[str, Product] = {}
        failed = []
        for st, res in zip(stores_list, results):
            if isinstance(res, Exception):
                log.warning("%s: %s", st.key, res)
                failed.append(st.title)
                continue
            for p in res:
                merged.setdefault(p.url, p)
        products = sorted(merged.values(), key=lambda p: p.discount, reverse=True)
        if not failed:
            self.results[key] = (time.time(), products)
        return products, failed

    def short(self, store: str, url: str) -> str:
        s = hashlib.sha1(url.encode()).hexdigest()[:12]
        self.urls[s] = (store, url)
        return s


cache = Cache()


# ---------- допоміжне ----------
def product_caption(p: Product) -> str:
    store = stores.get(p.store)
    prefix = f"{store.title} · " if store else ""
    lines = [f'<b>{html.escape(prefix + p.name)}</b>']
    if p.on_sale:
        lines.append(f"<s>{format_price(p.old_price, p.currency)}</s> → <b>{format_price(p.price, p.currency)}</b>  (−{p.discount}%)")
    else:
        lines.append(f"<b>{format_price(p.price, p.currency)}</b>")
    if p.colors:
        lines.append("Колір: " + ", ".join(html.escape(c) for c in p.colors[:4]))
    lines.append(f'<a href="{html.escape(p.url)}">Відкрити в магазині</a>')
    return "\n".join(lines)


async def send_product(msg: Message, p: Product, with_track_btn: bool = True) -> None:
    kb = None
    if with_track_btn:
        kb = InlineKeyboardMarkup(inline_keyboard=[[
            InlineKeyboardButton(text="🔔 Стежити за ціною", callback_data=f"trk:{cache.short(p.store, p.url)}"),
        ]])
    caption = product_caption(p)
    if p.image:
        try:
            await msg.answer_photo(p.image, caption=caption, reply_markup=kb)
            return
        except Exception as e:  # картинку не вдалося завантажити — шлемо текстом
            log.info("photo failed: %s", e)
    await msg.answer(caption, reply_markup=kb, disable_web_page_preview=True)


def stores_keyboard() -> InlineKeyboardMarkup:
    btns = [InlineKeyboardButton(text=s.title, callback_data=f"st:{s.key}") for s in stores.values()]
    rows = [[InlineKeyboardButton(text="🛍 Усі бренди разом", callback_data="all")]]
    rows += [btns[i:i + 2] for i in range(0, len(btns), 2)]
    return InlineKeyboardMarkup(inline_keyboard=rows)


async def track_url(msg: Message, user_id: int, url: str) -> None:
    store = store_for_url(stores, url)
    if not store:
        names = ", ".join(s.title for s in stores.values())
        await msg.answer(f"Цей магазин поки не підтримується 😔\nПідтримую: {names}")
        return
    wait = await msg.answer("🔎 Дивлюсь на річ…")
    try:
        p = await store.product_by_url(url)
    except StoreError as e:
        await wait.edit_text(f"Не вийшло: {e}")
        return
    except Exception:
        log.exception("product_by_url")
        await wait.edit_text("Магазин зараз не відповідає, спробуй трохи пізніше.")
        return
    added = await db.add(user_id, store.key, p.url, p.name, p.price, p.currency)
    await wait.delete()
    head = "✅ Додав до відстеження!" if added else "ℹ️ Ця річ уже відстежується."
    tail = ("\n\n🔥 На неї вже діє знижка!" if p.on_sale else "") + \
        "\n\nЯ напишу, коли ціна знизиться."
    await msg.answer(f"{head}\n\n{product_caption(p)}{tail}", disable_web_page_preview=True)


# ---------- команди ----------
@router.message(CommandStart())
async def cmd_start(msg: Message) -> None:
    await msg.answer(
        "Привіт! 👋 Я шукаю знижки на одяг.\n\n"
        f"Натисни <b>{BTN_SALES}</b>, щоб побачити речі зі знижкою за категорією, "
        "або просто надішли посилання на річ — і я повідомлю, коли вона подешевшає.",
        reply_markup=MAIN_KB,
    )


@router.message(Command("help"))
@router.message(F.text == BTN_HELP)
async def cmd_help(msg: Message) -> None:
    await msg.answer(HELP_TEXT.format(stores=", ".join(s.title for s in stores.values())), reply_markup=MAIN_KB)


@router.message(Command("sales"))
@router.message(F.text == BTN_SALES)
async def cmd_sales(msg: Message) -> None:
    await msg.answer("Обери бренд або шукай одразу по всіх:", reply_markup=stores_keyboard())


@router.message(Command("list"))
@router.message(F.text == BTN_TRACKED)
async def cmd_list(msg: Message) -> None:
    await show_list(msg, msg.from_user.id)


async def show_list(msg: Message, user_id: int) -> None:
    items = await db.list_for(user_id)
    if not items:
        await msg.answer("Ти ще нічого не відстежуєш. Надішли мені посилання на річ 🙂")
        return
    lines, buttons = [], []
    for i, it in enumerate(items, 1):
        change = ""
        if it.price < it.start_price:
            change = f" (було {format_price(it.start_price, it.currency)})"
        lines.append(f'{i}. <a href="{html.escape(it.url)}">{html.escape(it.name)}</a> — '
                     f"{format_price(it.price, it.currency)}{change}")
        buttons.append(InlineKeyboardButton(text=f"❌ {i}", callback_data=f"del:{it.id}"))
    rows = [buttons[i:i + 5] for i in range(0, len(buttons), 5)]
    await msg.answer("📌 <b>Відстежую:</b>\n\n" + "\n".join(lines) + "\n\nНатисни ❌, щоб прибрати.",
                     reply_markup=InlineKeyboardMarkup(inline_keyboard=rows), disable_web_page_preview=True)


@router.message(F.text.func(lambda t: bool(URL_RE.search(t))))
async def on_url(msg: Message) -> None:
    url = URL_RE.search(msg.text).group(0)
    await track_url(msg, msg.from_user.id, url)


@router.message()
async def fallback(msg: Message) -> None:
    await msg.answer("Не зрозумів 🤔 Надішли посилання на річ або скористайся кнопками.", reply_markup=MAIN_KB)


# ---------- кнопки ----------
async def send_page(msg: Message, products: list[Product], offset: int, more_cb: str) -> None:
    page = products[offset:offset + PAGE_SIZE]
    for p in page:
        await send_product(msg, p)
        await asyncio.sleep(0.3)
    rest = len(products) - offset - len(page)
    if rest > 0:
        kb = InlineKeyboardMarkup(inline_keyboard=[[
            InlineKeyboardButton(text=f"Показати ще ({rest})", callback_data=f"{more_cb}:{offset + PAGE_SIZE}"),
        ]])
        await msg.answer("Ще є 👇", reply_markup=kb)


@router.callback_query(F.data == "stores")
async def cb_stores(cq: CallbackQuery) -> None:
    await cq.message.edit_text("Обери бренд або шукай одразу по всіх:", reply_markup=stores_keyboard())
    await cq.answer()


@router.callback_query(F.data == "all")
async def cb_all(cq: CallbackQuery) -> None:
    kb = InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=s, callback_data=f"alls:{i}") for i, s in enumerate(ALL_SECTIONS)],
        [InlineKeyboardButton(text="⬅️ Назад", callback_data="stores")],
    ])
    await cq.message.edit_text("🛍 <b>Усі бренди</b> — для кого шукаємо?", reply_markup=kb)
    await cq.answer()


@router.callback_query(F.data.startswith("alls:"))
async def cb_all_section(cq: CallbackQuery) -> None:
    sec = int(cq.data.split(":")[1])
    btns = [InlineKeyboardButton(text=name, callback_data=f"allc:{sec}:{i}:0") for i, (name, _) in enumerate(ALL_TYPES)]
    rows = [btns[i:i + 2] for i in range(0, len(btns), 2)]
    rows.append([InlineKeyboardButton(text="⬅️ Назад", callback_data="all")])
    await cq.message.edit_text(f"🛍 <b>Усі бренди · {ALL_SECTIONS[sec]}</b>\nЩо шукаємо?",
                               reply_markup=InlineKeyboardMarkup(inline_keyboard=rows))
    await cq.answer()


@router.callback_query(F.data.startswith("allc:"))
async def cb_all_category(cq: CallbackQuery) -> None:
    _, sec, type_idx, offset = cq.data.split(":")
    sec, type_idx, offset = int(sec), int(type_idx), int(offset)
    section, type_name = ALL_SECTIONS[sec], ALL_TYPES[type_idx][0]
    await cq.answer("Шукаю по всіх брендах…")
    if offset == 0:
        wait = await cq.message.answer(f"🔎 Збираю знижки: {type_name.lower()} ({section.lower()}) з усіх брендів…")
    products, failed = await cache.discounted_all(section, type_idx)
    if offset == 0:
        await wait.delete()
        note = f"\n⚠️ Не відповіли: {', '.join(failed)}" if failed else ""
        if not products:
            await cq.message.answer(f"Зараз немає знижок у категорії «{type_name}» 😔{note}")
            return
        by_store: dict[str, int] = {}
        for p in products:
            by_store[stores[p.store].title] = by_store.get(stores[p.store].title, 0) + 1
        summary = ", ".join(f"{k}: {v}" for k, v in sorted(by_store.items(), key=lambda x: -x[1]))
        await cq.message.answer(f"🔥 <b>{type_name} · {section}</b>: {len(products)} речей зі знижкою\n"
                                f"{summary}\nСпочатку найбільші знижки 👇{note}")
    await send_page(cq.message, products, offset, f"allc:{sec}:{type_idx}")


@router.callback_query(F.data.startswith("st:"))
async def cb_store(cq: CallbackQuery) -> None:
    store = stores.get(cq.data.split(":", 1)[1])
    if not store:
        await cq.answer("Невідомий магазин", show_alert=True)
        return
    try:
        cats = await store.categories()
    except Exception as e:
        log.exception("categories")
        await cq.answer(f"Не вдалося завантажити категорії: {e}", show_alert=True)
        return
    sections = list(dict.fromkeys(c.section for c in cats))
    kb = InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=s, callback_data=f"sec:{store.key}:{i}") for i, s in enumerate(sections)],
        [InlineKeyboardButton(text="⬅️ Назад", callback_data="stores")],
    ])
    await cq.message.edit_text(f"<b>{store.title}</b> — для кого шукаємо?", reply_markup=kb)
    await cq.answer()


@router.callback_query(F.data.startswith("sec:"))
async def cb_section(cq: CallbackQuery) -> None:
    _, key, idx = cq.data.split(":")
    store = stores[key]
    cats = await store.categories()
    sections = list(dict.fromkeys(c.section for c in cats))
    section = sections[int(idx)]
    btns = [InlineKeyboardButton(text=c.name, callback_data=f"cat:{key}:{c.id}:0")
            for c in cats if c.section == section]
    rows = [btns[i:i + 2] for i in range(0, len(btns), 2)]
    rows.append([InlineKeyboardButton(text="⬅️ Назад", callback_data=f"st:{key}")])
    await cq.message.edit_text(f"<b>{store.title} · {section}</b>\nОбери категорію:",
                               reply_markup=InlineKeyboardMarkup(inline_keyboard=rows))
    await cq.answer()


@router.callback_query(F.data.startswith("cat:"))
async def cb_category(cq: CallbackQuery) -> None:
    _, key, cat_id, offset = cq.data.split(":")
    offset = int(offset)
    store = stores[key]
    await cq.answer("Шукаю знижки…")
    try:
        products = await cache.discounted(store, cat_id)
    except Exception as e:
        log.exception("discounted")
        await cq.message.answer(f"Не вдалося завантажити товари: {e}")
        return
    cat_name = next((c.name for c in await store.categories() if c.id == cat_id), "")
    if not products:
        await cq.message.answer(f"У категорії «{cat_name}» зараз немає знижок 😔")
        return
    if offset == 0:
        await cq.message.answer(f"🔥 <b>{store.title} · {cat_name}</b>: знайдено {len(products)} речей зі знижкою")
    await send_page(cq.message, products, offset, f"cat:{key}:{cat_id}")


@router.callback_query(F.data.startswith("trk:"))
async def cb_track(cq: CallbackQuery) -> None:
    hit = cache.urls.get(cq.data.split(":", 1)[1])
    if not hit:
        await cq.answer("Кнопка застаріла — надішли посилання на річ вручну", show_alert=True)
        return
    await cq.answer()
    await track_url(cq.message, cq.from_user.id, hit[1])


@router.callback_query(F.data.startswith("del:"))
async def cb_delete(cq: CallbackQuery) -> None:
    ok = await db.delete(cq.from_user.id, int(cq.data.split(":", 1)[1]))
    await cq.answer("Прибрав ✅" if ok else "Вже прибрано")
    if ok:
        await cq.message.delete()
        await show_list(cq.message, cq.from_user.id)


# ---------- запуск ----------
def make_tg_session() -> AiohttpSession:
    """Сесія Telegram, що поважає HTTPS_PROXY і SSL_CERT_FILE (корпоративні мережі, проксі)."""
    proxy = os.environ.get("HTTPS_PROXY") or os.environ.get("https_proxy")
    session = AiohttpSession(proxy=proxy) if proxy else AiohttpSession()
    cafile = os.environ.get("SSL_CERT_FILE")
    if cafile and os.path.exists(cafile):
        session._connector_init["ssl"] = ssl.create_default_context(cafile=cafile)
    return session



async def main() -> None:
    global db
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    if not config.BOT_TOKEN:
        raise SystemExit("Не задано BOT_TOKEN (дивись .env.example)")

    db = DB(config.DB_PATH)
    await db.connect()
    client = make_client()
    stores.update(build_stores(client, config.ZARA_LOCALE))

    bot = Bot(config.BOT_TOKEN, session=make_tg_session(), default=DefaultBotProperties(parse_mode="HTML"))
    dp = Dispatcher()
    dp.include_router(router)

    watcher = asyncio.create_task(watch_loop(bot, db, stores, config.CHECK_INTERVAL_MIN))
    try:
        await bot.delete_webhook(drop_pending_updates=True)
        await dp.start_polling(bot)
    finally:
        watcher.cancel()
        await client.aclose()
        await db.close()
        await bot.session.close()


if __name__ == "__main__":
    asyncio.run(main())
