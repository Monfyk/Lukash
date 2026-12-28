from __future__ import annotations

import asyncio
import dataclasses
import hashlib
import html
import logging
import re
import time

from .tg import (
    Bot,
    CallbackQuery,
    Dispatcher,
    InlineKeyboardButton,
    InlineKeyboardMarkup,
    KeyboardButton,
    Message,
    ReplyKeyboardMarkup,
    Router,
    command,
    data_is,
    data_prefix,
    text_is,
)

from . import config
from .categories import SECTIONS as ALL_SECTIONS
from .categories import TYPES as ALL_TYPES
from .categories import name_matches
from .db import DB, PgDB, open_db
from .stores import (COUNTRIES, Product, Store, StoreError, build_link_only, build_stores, format_price, make_client,
                     store_for_url)
from .watcher import watch_loop

log = logging.getLogger(__name__)
router = Router()

BTN_SALES = "🔥 Знижки"
BTN_TRACKED = "📌 Мої відстеження"
BTN_HELP = "❓ Допомога"
BTN_SETTINGS = "⚙️ Налаштування"
PAGE_SIZE = 6
RESULTS_TTL = 15 * 60
URL_RE = re.compile(r"https?://\S+")

MAIN_KB = ReplyKeyboardMarkup(
    keyboard=[[KeyboardButton(text=BTN_SALES), KeyboardButton(text=BTN_TRACKED)],
              [KeyboardButton(text=BTN_SETTINGS), KeyboardButton(text=BTN_HELP)]],
    resize_keyboard=True,
)

HELP_TEXT = (
    "Що я вмію:\n\n"
    f"<b>{BTN_SALES}</b> — обери бренд і категорію (джинси, куртки, футболки…), "
    "і я покажу речі, на які зараз є знижка, від найбільшої. "
    "Або натисни <b>🛍 Усі бренди разом</b> — і побачиш, напр., усі джинси зі знижкою з усіх магазинів.\n\n"
    "<b>🌍 Найвигідніше з усіх країн</b> (або /best) — найбільші знижки одразу з України, Австрії, Іспанії та Португалії.\n\n"
    "<b>Відстеження</b> — просто надішли мені посилання на річ з будь-якого підтримуваного магазину. "
    "Я запам'ятаю ціну і напишу, щойно вона знизиться.\n\n"
    f"<b>{BTN_TRACKED}</b> — список речей, за якими я стежу, там же можна їх прибрати.\n\n"
    f"<b>{BTN_SETTINGS}</b> — країна (від неї залежать магазини, ціни й валюта) і галочки: "
    "які магазини показувати.\n\n"
    "Твоя країна: {country}\nТвої магазини: {stores}"
)

# Спільний стан (заповнюється в main)
registry: dict[str, dict[str, Store]] = {}  # країна -> {ключ магазину -> магазин}
titles: dict[str, str] = {}                 # ключ магазину -> назва
link_only: dict[str, Store] = {}            # магазини лише для посилань (Mango)
db: DB | PgDB


async def user_settings(user_id: int) -> tuple[str, set[str]]:
    """(країна, вимкнені магазини) користувача."""
    row = await db.get_user(user_id)
    if row and row[0] in registry:
        return row
    return (config.DEFAULT_COUNTRY if config.DEFAULT_COUNTRY in registry else "ua"), set()


async def user_stores(user_id: int) -> dict[str, Store]:
    """Увімкнені магазини користувача в його країні."""
    country, disabled = await user_settings(user_id)
    return {k: s for k, s in registry[country].items() if k not in disabled}


def any_stores() -> dict[str, Store]:
    """По одному екземпляру кожного магазину — для перевірки цін за посиланням (вона не залежить від країни)."""
    result: dict[str, Store] = dict(link_only)
    for stores in registry.values():
        for k, s in stores.items():
            result.setdefault(k, s)
    return result


class Cache:
    """Кеш результатів категорій + короткі id для посилань (callback_data ≤ 64 байт)."""

    def __init__(self) -> None:
        self.results: dict[tuple, tuple[float, list[Product]]] = {}
        self.urls: dict[str, tuple[str, str]] = {}  # short -> (store, url)
        self._sem: asyncio.Semaphore | None = None

    @property
    def sem(self) -> asyncio.Semaphore:
        """Обмежує, скільки сторінок магазинів одночасно в пам'яті (важливо на дешевих хостингах)."""
        if self._sem is None:
            self._sem = asyncio.Semaphore(config.MAX_PARALLEL)
        return self._sem

    async def discounted(self, store: Store, cat_id: str) -> list[Product]:
        key = (id(store), cat_id)  # окремо для кожної країни
        hit = self.results.get(key)
        if hit and time.time() - hit[0] < RESULTS_TTL:
            return hit[1]
        async with self.sem:
            hit = self.results.get(key)  # поки чекали черги, інший запит міг уже завантажити
            if hit and time.time() - hit[0] < RESULTS_TTL:
                return hit[1]
            products = await store.discounted(cat_id)
        self._store(key, products)
        return products

    async def discounted_all(self, stores: dict[str, Store], section: str,
                             type_idx: int) -> tuple[list[Product], list[str]]:
        """Знижки на тип одягу з обраних магазинів. Повертає (товари, магазини з помилкою)."""
        key = ("*", tuple(sorted(id(s) for s in stores.values())), section, type_idx)
        hit = self.results.get(key)
        if hit and time.time() - hit[0] < RESULTS_TTL:
            return hit[1], []
        words = ALL_TYPES[type_idx][1]

        async def one(store: Store) -> list[Product]:
            async with self.sem:
                all_cats = await store.categories()
            cats = [c for c in all_cats if c.section == section and name_matches(c.name, words)]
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
            self._store(key, products)
        return products, failed

    async def discounted_world(self, section: str, type_idx: int) -> tuple[list[Product], list[str]]:
        """Знижки на тип одягу з усіх магазинів усіх країн, з позначкою країни."""
        countries = list(registry)
        results = await asyncio.gather(*(self.discounted_all(registry[c], section, type_idx) for c in countries))
        rates = await eur_rates()
        groups: dict[tuple, list[Product]] = {}
        failed: list[str] = []
        for country, (products, bad) in zip(countries, results):
            failed += [f"{flag(country)} {t}" for t in bad]
            for p in products:
                groups.setdefault((p.store, p.id), []).append(dataclasses.replace(p, country=country))
        best: list[Product] = []
        for variants in groups.values():
            # та сама річ у кількох країнах: беремо найдешевшу (у перерахунку на євро), решту показуємо в картці
            variants.sort(key=lambda p: p.price * rates.get(p.currency, 1.0))
            top = variants[0]
            top.others = [f"{flag(v.country)} {format_price(v.price, v.currency)}" for v in variants[1:]]
            best.append(top)
        return sorted(best, key=lambda p: p.discount, reverse=True), failed

    def _store(self, key: tuple, products: list[Product]) -> None:
        """Зберегти результат і викинути застарілі (щоб пам'ять не росла з часом)."""
        now = time.time()
        for k in [k for k, (t, _) in self.results.items() if now - t > RESULTS_TTL]:
            del self.results[k]
        self.results[key] = (now, products)

    def short(self, store: str, url: str) -> str:
        s = hashlib.sha1(url.encode()).hexdigest()[:12]
        if len(self.urls) > 20000:  # старі кнопки «Стежити» перестануть працювати — це нормально
            self.urls.clear()
        self.urls[s] = (store, url)
        return s


cache = Cache()


# ---------- допоміжне ----------
_rates: tuple[float, dict[str, float]] = (0.0, {"EUR": 1.0, "UAH": 1 / 48})


async def eur_rates() -> dict[str, float]:
    """Скільки євро в одиниці валюти. Курс гривні — з НБУ раз на 12 год (якщо недоступний — приблизний)."""
    global _rates
    if time.time() - _rates[0] < 12 * 3600:
        return _rates[1]
    rates = dict(_rates[1])
    try:
        import httpx

        async with httpx.AsyncClient(timeout=10) as c:
            r = await c.get("https://bank.gov.ua/NBUStatService/v1/statdirectory/exchange",
                            params={"valcode": "EUR", "json": ""})
            rates["UAH"] = 1 / float(r.json()[0]["rate"])
    except Exception as e:  # noqa: BLE001
        log.info("NBU rate unavailable: %s", e)
    _rates = (time.time(), rates)
    return rates


def flag(country: str) -> str:
    return COUNTRIES[country]["title"].split()[0]


def product_caption(p: Product) -> str:
    title = titles.get(p.store)
    prefix = f"{title} · " if title else ""
    if p.country:
        prefix = f"{flag(p.country)} {prefix}"
    lines = [f'<b>{html.escape(prefix + p.name)}</b>']
    if p.on_sale:
        lines.append(f"<s>{format_price(p.old_price, p.currency)}</s> → <b>{format_price(p.price, p.currency)}</b>  (−{p.discount}%)")
    else:
        lines.append(f"<b>{format_price(p.price, p.currency)}</b>")
    if p.colors:
        lines.append("Колір: " + ", ".join(html.escape(c) for c in p.colors[:4]))
    if p.others:
        lines.append("Тут найдешевше. В інших країнах: " + ", ".join(p.others))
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


SALES_TEXT = "Обери бренд або шукай одразу по всіх:"
NO_STORES_TEXT = f"У тебе вимкнені всі магазини 🙈 Увімкни хоча б один у {BTN_SETTINGS}."


def stores_keyboard(stores: dict[str, Store]) -> InlineKeyboardMarkup:
    btns = [InlineKeyboardButton(text=s.title, callback_data=f"st:{s.key}") for s in stores.values()]
    rows = [[InlineKeyboardButton(text="🛍 Усі бренди разом", callback_data="all")]] if len(stores) > 1 else []
    rows.append([InlineKeyboardButton(text="🌍 Найвигідніше з усіх країн", callback_data="w")])
    rows += [btns[i:i + 2] for i in range(0, len(btns), 2)]
    rows.append([InlineKeyboardButton(text="⚙️ Магазини / країна", callback_data="settings")])
    return InlineKeyboardMarkup(inline_keyboard=rows)


async def settings_view(user_id: int) -> tuple[str, InlineKeyboardMarkup]:
    country, disabled = await user_settings(user_id)
    rows = []
    for key, s in registry[country].items():
        mark = "⬜" if key in disabled else "✅"
        rows.append([InlineKeyboardButton(text=f"{mark} {s.title}", callback_data=f"tg:{key}")])
    rows.append([InlineKeyboardButton(text="🌍 Змінити країну", callback_data="cty")])
    rows.append([InlineKeyboardButton(text="🔥 До знижок", callback_data="stores")])
    text = (f"⚙️ <b>Налаштування</b>\n\nКраїна: <b>{COUNTRIES[country]['title']}</b>\n\n"
            "Магазини — натисни, щоб увімкнути ✅ або вимкнути ⬜:")
    return text, InlineKeyboardMarkup(inline_keyboard=rows)


def country_keyboard() -> InlineKeyboardMarkup:
    return InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=c["title"], callback_data=f"setc:{code}")] for code, c in COUNTRIES.items()
    ])


async def track_url(msg: Message, user_id: int, url: str) -> None:
    country, _ = await user_settings(user_id)
    store = store_for_url(registry[country], url) or store_for_url(any_stores(), url)
    if not store:
        names = ", ".join(dict.fromkeys(titles.values()))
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
@router.message(command("start"))
async def cmd_start(msg: Message) -> None:
    await msg.answer(
        "Привіт! 👋 Я шукаю знижки на одяг.\n\n"
        f"Натисни <b>{BTN_SALES}</b>, щоб побачити речі зі знижкою за категорією, "
        "або просто надішли посилання на річ — і я повідомлю, коли вона подешевшає.",
        reply_markup=MAIN_KB,
    )
    if not await db.get_user(msg.from_user.id):
        await msg.answer("🌍 Спершу скажи, в якій ти країні — від цього залежать магазини, ціни й доставка:",
                         reply_markup=country_keyboard())


@router.message(command("settings"))
@router.message(text_is(BTN_SETTINGS))
async def cmd_settings(msg: Message) -> None:
    text, kb = await settings_view(msg.from_user.id)
    await msg.answer(text, reply_markup=kb)


@router.message(command("help"))
@router.message(text_is(BTN_HELP))
async def cmd_help(msg: Message) -> None:
    country, _ = await user_settings(msg.from_user.id)
    stores = await user_stores(msg.from_user.id)
    await msg.answer(HELP_TEXT.format(country=COUNTRIES[country]["title"],
                                      stores=", ".join(s.title for s in stores.values()) or "жодного"),
                     reply_markup=MAIN_KB)


@router.message(command("sales"))
@router.message(text_is(BTN_SALES))
async def cmd_sales(msg: Message) -> None:
    stores = await user_stores(msg.from_user.id)
    if not stores:
        await msg.answer(NO_STORES_TEXT)
        return
    await msg.answer(SALES_TEXT, reply_markup=stores_keyboard(stores))


@router.message(command("list"))
@router.message(text_is(BTN_TRACKED))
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


@router.message(command("best"))
async def cmd_best(msg: Message) -> None:
    await msg.answer(WORLD_TEXT, reply_markup=world_sections_kb())


@router.message(lambda m: bool(m.text and URL_RE.search(m.text)))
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


@router.callback_query(data_is("stores"))
async def cb_stores(cq: CallbackQuery) -> None:
    stores = await user_stores(cq.from_user.id)
    if not stores:
        await cq.answer(NO_STORES_TEXT, show_alert=True)
        return
    await cq.message.edit_text(SALES_TEXT, reply_markup=stores_keyboard(stores))
    await cq.answer()


@router.callback_query(data_is("settings"))
async def cb_settings(cq: CallbackQuery) -> None:
    text, kb = await settings_view(cq.from_user.id)
    await cq.message.edit_text(text, reply_markup=kb)
    await cq.answer()


@router.callback_query(data_is("cty"))
async def cb_country_menu(cq: CallbackQuery) -> None:
    await cq.message.edit_text("🌍 Обери країну:", reply_markup=country_keyboard())
    await cq.answer()


@router.callback_query(data_prefix("setc:"))
async def cb_set_country(cq: CallbackQuery) -> None:
    country = cq.data.split(":", 1)[1]
    if country not in registry:
        await cq.answer("Невідома країна", show_alert=True)
        return
    await db.set_country(cq.from_user.id, country)
    await cq.answer(f"Країна: {COUNTRIES[country]['title']}")
    text, kb = await settings_view(cq.from_user.id)
    await cq.message.edit_text(text, reply_markup=kb)


@router.callback_query(data_prefix("tg:"))
async def cb_toggle_store(cq: CallbackQuery) -> None:
    key = cq.data.split(":", 1)[1]
    country, disabled = await user_settings(cq.from_user.id)
    if key not in registry[country]:
        await cq.answer("Цього магазину немає в твоїй країні", show_alert=True)
        return
    disabled ^= {key}
    await db.set_disabled(cq.from_user.id, country, disabled)
    text, kb = await settings_view(cq.from_user.id)
    await cq.message.edit_text(text, reply_markup=kb)
    await cq.answer(f"{titles[key]}: {'вимкнено ⬜' if key in disabled else 'увімкнено ✅'}")


@router.callback_query(data_is("all"))
async def cb_all(cq: CallbackQuery) -> None:
    kb = InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=s, callback_data=f"alls:{i}") for i, s in enumerate(ALL_SECTIONS)],
        [InlineKeyboardButton(text="⬅️ Назад", callback_data="stores")],
    ])
    await cq.message.edit_text("🛍 <b>Усі бренди</b> — для кого шукаємо?", reply_markup=kb)
    await cq.answer()


@router.callback_query(data_prefix("alls:"))
async def cb_all_section(cq: CallbackQuery) -> None:
    sec = int(cq.data.split(":")[1])
    btns = [InlineKeyboardButton(text=name, callback_data=f"allc:{sec}:{i}:0") for i, (name, _) in enumerate(ALL_TYPES)]
    rows = [btns[i:i + 2] for i in range(0, len(btns), 2)]
    rows.append([InlineKeyboardButton(text="⬅️ Назад", callback_data="all")])
    await cq.message.edit_text(f"🛍 <b>Усі бренди · {ALL_SECTIONS[sec]}</b>\nЩо шукаємо?",
                               reply_markup=InlineKeyboardMarkup(inline_keyboard=rows))
    await cq.answer()


@router.callback_query(data_prefix("allc:"))
async def cb_all_category(cq: CallbackQuery) -> None:
    _, sec, type_idx, offset = cq.data.split(":")
    sec, type_idx, offset = int(sec), int(type_idx), int(offset)
    section, type_name = ALL_SECTIONS[sec], ALL_TYPES[type_idx][0]
    await cq.answer("Шукаю по всіх брендах…")
    if offset == 0:
        wait = await cq.message.answer(f"🔎 Збираю знижки: {type_name.lower()} ({section.lower()}) з усіх брендів…")
    stores = await user_stores(cq.from_user.id)
    if not stores:
        await cq.message.answer(NO_STORES_TEXT)
        return
    products, failed = await cache.discounted_all(stores, section, type_idx)
    if offset == 0:
        await wait.delete()
        note = f"\n⚠️ Не відповіли: {', '.join(failed)}" if failed else ""
        if not products:
            await cq.message.answer(f"Зараз немає знижок у категорії «{type_name}» 😔{note}")
            return
        by_store: dict[str, int] = {}
        for p in products:
            by_store[titles[p.store]] = by_store.get(titles[p.store], 0) + 1
        summary = ", ".join(f"{k}: {v}" for k, v in sorted(by_store.items(), key=lambda x: -x[1]))
        await cq.message.answer(f"🔥 <b>{type_name} · {section}</b>: {len(products)} речей зі знижкою\n"
                                f"{summary}\nСпочатку найбільші знижки 👇{note}")
    await send_page(cq.message, products, offset, f"allc:{sec}:{type_idx}")


WORLD_TEXT = ("🌍 <b>Найвигідніше з усіх країн</b>\n"
              "Шукаю по всіх магазинах в Україні, Австрії, Іспанії та Португалії і показую найбільші знижки.\n"
              "Для кого шукаємо?")


def world_sections_kb() -> InlineKeyboardMarkup:
    return InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=s, callback_data=f"ws:{i}") for i, s in enumerate(ALL_SECTIONS)],
        [InlineKeyboardButton(text="⬅️ Назад", callback_data="stores")],
    ])


@router.callback_query(data_is("w"))
async def cb_world(cq: CallbackQuery) -> None:
    await cq.message.edit_text(WORLD_TEXT, reply_markup=world_sections_kb())
    await cq.answer()


@router.callback_query(data_prefix("ws:"))
async def cb_world_section(cq: CallbackQuery) -> None:
    sec = int(cq.data.split(":")[1])
    btns = [InlineKeyboardButton(text=name, callback_data=f"wc:{sec}:{i}:0") for i, (name, _) in enumerate(ALL_TYPES)]
    rows = [btns[i:i + 2] for i in range(0, len(btns), 2)]
    rows.append([InlineKeyboardButton(text="⬅️ Назад", callback_data="w")])
    await cq.message.edit_text(f"🌍 <b>Усі країни · {ALL_SECTIONS[sec]}</b>\nЩо шукаємо?",
                               reply_markup=InlineKeyboardMarkup(inline_keyboard=rows))
    await cq.answer()


@router.callback_query(data_prefix("wc:"))
async def cb_world_category(cq: CallbackQuery) -> None:
    _, sec, type_idx, offset = cq.data.split(":")
    sec, type_idx, offset = int(sec), int(type_idx), int(offset)
    section, type_name = ALL_SECTIONS[sec], ALL_TYPES[type_idx][0]
    await cq.answer("Шукаю по всіх країнах…")
    if offset == 0:
        wait = await cq.message.answer(f"🔎 Збираю знижки: {type_name.lower()} ({section.lower()}) "
                                       "з усіх країн… це може зайняти до хвилини")
    products, failed = await cache.discounted_world(section, type_idx)
    if offset == 0:
        await wait.delete()
        note = f"\n⚠️ Не відповіли: {', '.join(failed)}" if failed else ""
        if not products:
            await cq.message.answer(f"Зараз немає знижок у категорії «{type_name}» 😔{note}")
            return
        by_country: dict[str, int] = {}
        for p in products:
            by_country[p.country] = by_country.get(p.country, 0) + 1
        summary = ", ".join(f"{COUNTRIES[c]['title']}: {n}" for c, n in by_country.items())
        await cq.message.answer(f"🌍 <b>{type_name} · {section}</b>: {len(products)} речей зі знижкою\n"
                                f"{summary}\nСпочатку найбільші знижки 👇\n"
                                f"<i>Зверни увагу: магазини зазвичай доставляють лише по своїй країні.</i>{note}")
    await send_page(cq.message, products, offset, f"wc:{sec}:{type_idx}")


@router.callback_query(data_prefix("st:"))
async def cb_store(cq: CallbackQuery) -> None:
    store = (await user_stores(cq.from_user.id)).get(cq.data.split(":", 1)[1])
    if not store:
        await cq.answer("Цей магазин вимкнений або недоступний у твоїй країні", show_alert=True)
        return
    try:
        cats = await store.categories()
    except Exception as e:
        log.exception("categories")
        await cq.answer(f"Не вдалося завантажити категорії: {e}", show_alert=True)
        return
    if not cats:
        await cq.answer(f"У {store.title} зараз немає розпродажу в цій країні", show_alert=True)
        return
    sections = list(dict.fromkeys(c.section for c in cats))
    kb = InlineKeyboardMarkup(inline_keyboard=[
        [InlineKeyboardButton(text=s, callback_data=f"sec:{store.key}:{i}") for i, s in enumerate(sections)],
        [InlineKeyboardButton(text="⬅️ Назад", callback_data="stores")],
    ])
    await cq.message.edit_text(f"<b>{store.title}</b> — для кого шукаємо?", reply_markup=kb)
    await cq.answer()


@router.callback_query(data_prefix("sec:"))
async def cb_section(cq: CallbackQuery) -> None:
    _, key, idx = cq.data.split(":")
    store = (await user_stores(cq.from_user.id)).get(key)
    if not store:
        await cq.answer("Цей магазин вимкнений або недоступний у твоїй країні", show_alert=True)
        return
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


@router.callback_query(data_prefix("cat:"))
async def cb_category(cq: CallbackQuery) -> None:
    _, key, cat_id, offset = cq.data.split(":")
    offset = int(offset)
    store = (await user_stores(cq.from_user.id)).get(key)
    if not store:
        await cq.answer("Цей магазин вимкнений або недоступний у твоїй країні", show_alert=True)
        return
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


@router.callback_query(data_prefix("trk:"))
async def cb_track(cq: CallbackQuery) -> None:
    hit = cache.urls.get(cq.data.split(":", 1)[1])
    if not hit:
        await cq.answer("Кнопка застаріла — надішли посилання на річ вручну", show_alert=True)
        return
    await cq.answer()
    await track_url(cq.message, cq.from_user.id, hit[1])


@router.callback_query(data_prefix("del:"))
async def cb_delete(cq: CallbackQuery) -> None:
    ok = await db.delete(cq.from_user.id, int(cq.data.split(":", 1)[1]))
    await cq.answer("Прибрав ✅" if ok else "Вже прибрано")
    if ok:
        await cq.message.delete()
        await show_list(cq.message, cq.from_user.id)


# ---------- запуск ----------
async def health(_request):
    from aiohttp import web

    return web.Response(text="ok")


async def main() -> None:
    global db
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    # httpx логує повні адреси, а в адресах Telegram API є токен бота — не пишемо їх у лог
    logging.getLogger("httpx").setLevel(logging.WARNING)
    if not config.BOT_TOKEN:
        raise SystemExit("Не задано BOT_TOKEN (дивись .env.example)")

    db = open_db(config.DATABASE_URL, config.DB_PATH)
    await db.connect()
    client = make_client()
    link_only.update({k: st for k, st in build_link_only(client).items() if k not in config.SKIP_STORES})
    for k, st in link_only.items():
        titles[k] = st.title
    for country in COUNTRIES:
        registry[country] = {k: st for k, st in build_stores(client, country).items() if k not in config.SKIP_STORES}
        for key, st in registry[country].items():
            titles.setdefault(key, st.title)

    bot = Bot(config.BOT_TOKEN)
    dp = Dispatcher(bot, router)

    watcher = asyncio.create_task(watch_loop(bot, db, any_stores(), config.CHECK_INTERVAL_MIN))
    try:
        if config.WEBHOOK_BASE:
            await run_webhook(bot, dp)
        else:
            await dp.start_polling()
    finally:
        watcher.cancel()
        await client.aclose()
        await db.close()
        await bot.close()


async def run_webhook(bot: Bot, dp: Dispatcher) -> None:
    """Режим вебхука: Telegram сам надсилає оновлення на сервер (потрібно для хостингів, що «засинають»)."""
    from aiohttp import web

    secret = hashlib.sha256(config.BOT_TOKEN.encode()).hexdigest()[:32]

    async def on_update(request):
        if request.headers.get("X-Telegram-Bot-Api-Secret-Token") != secret:
            return web.Response(status=401)
        dp.feed_background(await request.json())
        return web.Response(text="ok")

    app = web.Application()
    app.router.add_get("/", health)
    app.router.add_get("/health", health)
    app.router.add_post("/tg", on_update)
    runner = web.AppRunner(app)
    await runner.setup()
    await web.TCPSite(runner, "0.0.0.0", config.PORT).start()
    await bot.set_webhook(f"{config.WEBHOOK_BASE}/tg", secret_token=secret,
                          allowed_updates=["message", "callback_query"])
    log.info("Webhook mode: %s/tg, port %s", config.WEBHOOK_BASE, config.PORT)
    pinger = asyncio.create_task(keep_awake(f"{config.WEBHOOK_BASE}/health"))
    try:
        await asyncio.Event().wait()
    finally:
        pinger.cancel()
        await runner.cleanup()


async def keep_awake(url: str, every: int = 600) -> None:
    """Безкоштовний Render засинає після 15 хв без запитів — пінгуємо себе через публічну адресу."""
    import httpx

    async with httpx.AsyncClient(timeout=30) as client:
        while True:
            await asyncio.sleep(every)
            try:
                await client.get(url)
            except Exception as e:  # noqa: BLE001
                log.warning("keep_awake: %s", e)


if __name__ == "__main__":
    asyncio.run(main())
