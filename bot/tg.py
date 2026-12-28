"""Мінімальний клієнт Telegram Bot API на httpx — замість aiogram.

aiogram займає ~165 МБ пам'яті, а безкоштовні хостинги дають 128 МБ. Тут лише те, чим користується бот:
надсилання/редагування повідомлень, кнопки, отримання оновлень (polling або вебхук) і проста маршрутизація.
"""
from __future__ import annotations

import asyncio
import logging
from dataclasses import dataclass, field
from typing import Any, Awaitable, Callable

import httpx

log = logging.getLogger(__name__)
API = "https://api.telegram.org"


# ---------- помилки ----------
class TelegramError(Exception):
    def __init__(self, code: int, description: str):
        super().__init__(f"Telegram {code}: {description}")
        self.code, self.description = code, description


class TelegramForbiddenError(TelegramError):
    """Користувач заблокував бота (403)."""


# ---------- кнопки ----------
@dataclass
class InlineKeyboardButton:
    text: str
    callback_data: str | None = None
    url: str | None = None

    def to_dict(self) -> dict:
        return {k: v for k, v in (("text", self.text), ("callback_data", self.callback_data), ("url", self.url)) if v}


@dataclass
class InlineKeyboardMarkup:
    inline_keyboard: list[list[InlineKeyboardButton]] = field(default_factory=list)

    def to_dict(self) -> dict:
        return {"inline_keyboard": [[b.to_dict() for b in row] for row in self.inline_keyboard]}


@dataclass
class KeyboardButton:
    text: str

    def to_dict(self) -> dict:
        return {"text": self.text}


@dataclass
class ReplyKeyboardMarkup:
    keyboard: list[list[KeyboardButton]] = field(default_factory=list)
    resize_keyboard: bool = False

    def to_dict(self) -> dict:
        return {"keyboard": [[b.to_dict() for b in row] for row in self.keyboard],
                "resize_keyboard": self.resize_keyboard}


def _dump(value: Any) -> Any:
    return value.to_dict() if hasattr(value, "to_dict") else value


# ---------- бот ----------
class Bot:
    def __init__(self, token: str, parse_mode: str = "HTML", client: httpx.AsyncClient | None = None):
        self.token, self.parse_mode = token, parse_mode
        # trust_env: поважає HTTPS_PROXY і SSL_CERT_FILE (корпоративні мережі, проксі)
        self.client = client or httpx.AsyncClient(timeout=httpx.Timeout(30, read=70), trust_env=True)

    async def call(self, method: str, **params: Any) -> Any:
        payload = {k: _dump(v) for k, v in params.items() if v is not None}
        resp = await self.client.post(f"{API}/bot{self.token}/{method}", json=payload)
        try:
            data = resp.json()
        except ValueError:
            raise TelegramError(resp.status_code, resp.text[:200]) from None
        if not data.get("ok"):
            code, desc = data.get("error_code", resp.status_code), data.get("description", "")
            raise (TelegramForbiddenError if code == 403 else TelegramError)(code, desc)
        return data["result"]

    async def close(self) -> None:
        await self.client.aclose()

    # --- зручні методи ---
    @staticmethod
    def _preview(disable: bool | None) -> dict | None:
        return {"is_disabled": True} if disable else None

    async def send_message(self, chat_id: int, text: str, reply_markup: Any = None,
                           disable_web_page_preview: bool | None = None, parse_mode: str | None = None) -> "Message":
        r = await self.call("sendMessage", chat_id=chat_id, text=text, reply_markup=reply_markup,
                            parse_mode=parse_mode or self.parse_mode,
                            link_preview_options=self._preview(disable_web_page_preview))
        return Message(self, r)

    async def send_photo(self, chat_id: int, photo: str, caption: str | None = None,
                         reply_markup: Any = None) -> "Message":
        r = await self.call("sendPhoto", chat_id=chat_id, photo=photo, caption=caption,
                            parse_mode=self.parse_mode, reply_markup=reply_markup)
        return Message(self, r)

    async def edit_message_text(self, chat_id: int, message_id: int, text: str, reply_markup: Any = None,
                                disable_web_page_preview: bool | None = None) -> Any:
        return await self.call("editMessageText", chat_id=chat_id, message_id=message_id, text=text,
                               parse_mode=self.parse_mode, reply_markup=reply_markup,
                               link_preview_options=self._preview(disable_web_page_preview))

    async def delete_message(self, chat_id: int, message_id: int) -> Any:
        return await self.call("deleteMessage", chat_id=chat_id, message_id=message_id)

    async def answer_callback_query(self, callback_query_id: str, text: str | None = None,
                                    show_alert: bool = False) -> Any:
        return await self.call("answerCallbackQuery", callback_query_id=callback_query_id, text=text,
                               show_alert=show_alert or None)

    async def set_webhook(self, url: str, secret_token: str | None = None, drop_pending_updates: bool = False,
                          allowed_updates: list[str] | None = None) -> Any:
        return await self.call("setWebhook", url=url, secret_token=secret_token,
                               drop_pending_updates=drop_pending_updates or None, allowed_updates=allowed_updates)

    async def delete_webhook(self, drop_pending_updates: bool = False) -> Any:
        return await self.call("deleteWebhook", drop_pending_updates=drop_pending_updates or None)


# ---------- об'єкти оновлень ----------
@dataclass
class User:
    id: int


@dataclass
class Chat:
    id: int


class Message:
    def __init__(self, bot: Bot, data: dict):
        self.bot, self.data = bot, data
        self.message_id: int = data.get("message_id", 0)
        self.chat = Chat(data.get("chat", {}).get("id", 0))
        frm = data.get("from")
        self.from_user = User(frm["id"]) if frm else None
        self.text: str | None = data.get("text")

    async def answer(self, text: str, reply_markup: Any = None,
                     disable_web_page_preview: bool | None = None) -> "Message":
        return await self.bot.send_message(self.chat.id, text, reply_markup=reply_markup,
                                           disable_web_page_preview=disable_web_page_preview)

    async def answer_photo(self, photo: str, caption: str | None = None, reply_markup: Any = None) -> "Message":
        return await self.bot.send_photo(self.chat.id, photo, caption=caption, reply_markup=reply_markup)

    async def edit_text(self, text: str, reply_markup: Any = None,
                        disable_web_page_preview: bool | None = None) -> Any:
        return await self.bot.edit_message_text(self.chat.id, self.message_id, text, reply_markup=reply_markup,
                                                disable_web_page_preview=disable_web_page_preview)

    async def delete(self) -> Any:
        return await self.bot.delete_message(self.chat.id, self.message_id)


class CallbackQuery:
    def __init__(self, bot: Bot, data: dict):
        self.bot = bot
        self.id: str = data["id"]
        self.data: str = data.get("data") or ""
        self.from_user = User(data["from"]["id"])
        msg = data.get("message")
        self.message = Message(bot, msg) if msg else None

    async def answer(self, text: str | None = None, show_alert: bool = False) -> Any:
        return await self.bot.answer_callback_query(self.id, text=text, show_alert=show_alert)


# ---------- фільтри ----------
Filter = Callable[[Any], bool]


def command(name: str) -> Filter:
    def f(m: Message) -> bool:
        if not m.text or not m.text.startswith("/"):
            return False
        return m.text.split()[0].split("@")[0][1:].lower() == name
    return f


def text_is(value: str) -> Filter:
    return lambda m: m.text == value


def data_is(value: str) -> Filter:
    return lambda c: c.data == value


def data_prefix(prefix: str) -> Filter:
    return lambda c: c.data.startswith(prefix)


# ---------- маршрутизація ----------
Handler = Callable[[Any], Awaitable[Any]]


class Router:
    """Обробники перевіряються в порядку реєстрації; спрацьовує перший, у якого пройшли всі фільтри."""

    def __init__(self) -> None:
        self.message_handlers: list[tuple[tuple[Filter, ...], Handler]] = []
        self.callback_handlers: list[tuple[tuple[Filter, ...], Handler]] = []

    def message(self, *filters: Filter):
        def deco(fn: Handler) -> Handler:
            self.message_handlers.append((filters, fn))
            return fn
        return deco

    def callback_query(self, *filters: Filter):
        def deco(fn: Handler) -> Handler:
            self.callback_handlers.append((filters, fn))
            return fn
        return deco


class Dispatcher:
    def __init__(self, bot: Bot, router: Router):
        self.bot, self.router = bot, router
        self._tasks: set[asyncio.Task] = set()

    async def feed_update(self, update: dict) -> None:
        try:
            if "message" in update:
                obj, handlers = Message(self.bot, update["message"]), self.router.message_handlers
            elif "callback_query" in update:
                obj, handlers = CallbackQuery(self.bot, update["callback_query"]), self.router.callback_handlers
            else:
                return
            for filters, fn in handlers:
                if all(f(obj) for f in filters):
                    await fn(obj)
                    return
        except Exception:
            log.exception("Помилка в обробнику оновлення %s", update.get("update_id"))

    def feed_background(self, update: dict) -> None:
        """Обробити оновлення у фоні (щоб повільний пошук не блокував інших користувачів)."""
        task = asyncio.create_task(self.feed_update(update))
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)

    async def start_polling(self) -> None:
        await self.bot.delete_webhook()
        log.info("Start polling")
        offset = 0
        while True:
            try:
                updates = await self.bot.call("getUpdates", offset=offset, timeout=50,
                                              allowed_updates=["message", "callback_query"])
            except (httpx.HTTPError, TelegramError) as e:
                log.warning("getUpdates: %s", e)
                await asyncio.sleep(5)
                continue
            for u in updates:
                offset = u["update_id"] + 1
                self.feed_background(u)
