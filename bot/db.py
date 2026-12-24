from __future__ import annotations

import os
from dataclasses import dataclass

import aiosqlite

SCHEMA = """
CREATE TABLE IF NOT EXISTS tracked (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id     INTEGER NOT NULL,
    store       TEXT    NOT NULL,
    url         TEXT    NOT NULL,
    name        TEXT    NOT NULL,
    price       INTEGER NOT NULL,      -- остання побачена ціна
    start_price INTEGER NOT NULL,      -- ціна на момент додавання
    currency    TEXT    NOT NULL,
    fails       INTEGER NOT NULL DEFAULT 0,
    created_at  TEXT    NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, url)
);
CREATE TABLE IF NOT EXISTS users (
    user_id  INTEGER PRIMARY KEY,
    country  TEXT NOT NULL,
    disabled TEXT NOT NULL DEFAULT ''   -- вимкнені магазини через кому
);
"""


@dataclass
class Tracked:
    id: int
    user_id: int
    store: str
    url: str
    name: str
    price: int
    start_price: int
    currency: str
    fails: int


class DB:
    def __init__(self, path: str):
        self.path = path
        self.conn: aiosqlite.Connection | None = None

    async def connect(self) -> None:
        os.makedirs(os.path.dirname(self.path) or ".", exist_ok=True)
        self.conn = await aiosqlite.connect(self.path)
        self.conn.row_factory = aiosqlite.Row
        await self.conn.executescript(SCHEMA)
        await self.conn.commit()

    async def close(self) -> None:
        if self.conn:
            await self.conn.close()

    @staticmethod
    def _row(r) -> Tracked:
        return Tracked(**{k: r[k] for k in Tracked.__dataclass_fields__})

    async def add(self, user_id: int, store: str, url: str, name: str, price: int, currency: str) -> bool:
        """Повертає False, якщо вже відстежується."""
        cur = await self.conn.execute(
            "INSERT OR IGNORE INTO tracked (user_id, store, url, name, price, start_price, currency) "
            "VALUES (?, ?, ?, ?, ?, ?, ?)",
            (user_id, store, url, name, price, price, currency),
        )
        await self.conn.commit()
        return cur.rowcount > 0

    async def list_for(self, user_id: int) -> list[Tracked]:
        async with self.conn.execute("SELECT * FROM tracked WHERE user_id=? ORDER BY id", (user_id,)) as cur:
            return [self._row(r) for r in await cur.fetchall()]

    async def all(self) -> list[Tracked]:
        async with self.conn.execute("SELECT * FROM tracked ORDER BY url") as cur:
            return [self._row(r) for r in await cur.fetchall()]

    async def delete(self, user_id: int, item_id: int) -> bool:
        cur = await self.conn.execute("DELETE FROM tracked WHERE id=? AND user_id=?", (item_id, user_id))
        await self.conn.commit()
        return cur.rowcount > 0

    # ---------- налаштування користувача ----------
    async def get_user(self, user_id: int) -> tuple[str, set[str]] | None:
        async with self.conn.execute("SELECT country, disabled FROM users WHERE user_id=?", (user_id,)) as cur:
            row = await cur.fetchone()
        if not row:
            return None
        return row["country"], {k for k in row["disabled"].split(",") if k}

    async def set_country(self, user_id: int, country: str) -> None:
        await self.conn.execute(
            "INSERT INTO users (user_id, country) VALUES (?, ?) "
            "ON CONFLICT(user_id) DO UPDATE SET country=excluded.country",
            (user_id, country),
        )
        await self.conn.commit()

    async def set_disabled(self, user_id: int, country: str, disabled: set[str]) -> None:
        await self.conn.execute(
            "INSERT INTO users (user_id, country, disabled) VALUES (?, ?, ?) "
            "ON CONFLICT(user_id) DO UPDATE SET disabled=excluded.disabled",
            (user_id, country, ",".join(sorted(disabled))),
        )
        await self.conn.commit()

    async def delete_by_id(self, item_id: int) -> None:
        await self.conn.execute("DELETE FROM tracked WHERE id=?", (item_id,))
        await self.conn.commit()

    async def update_price(self, item_id: int, price: int) -> None:
        await self.conn.execute("UPDATE tracked SET price=?, fails=0 WHERE id=?", (price, item_id))
        await self.conn.commit()

    async def mark_fail(self, item_id: int) -> int:
        await self.conn.execute("UPDATE tracked SET fails=fails+1 WHERE id=?", (item_id,))
        await self.conn.commit()
        async with self.conn.execute("SELECT fails FROM tracked WHERE id=?", (item_id,)) as cur:
            row = await cur.fetchone()
        return row["fails"] if row else 0


# ---------- Postgres (для хостингів без постійного диска: Render + Neon / Supabase) ----------
PG_SCHEMA = """
CREATE TABLE IF NOT EXISTS tracked (
    id          BIGSERIAL PRIMARY KEY,
    user_id     BIGINT  NOT NULL,
    store       TEXT    NOT NULL,
    url         TEXT    NOT NULL,
    name        TEXT    NOT NULL,
    price       BIGINT  NOT NULL,
    start_price BIGINT  NOT NULL,
    currency    TEXT    NOT NULL,
    fails       INTEGER NOT NULL DEFAULT 0,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    UNIQUE(user_id, url)
);
CREATE TABLE IF NOT EXISTS users (
    user_id  BIGINT PRIMARY KEY,
    country  TEXT NOT NULL,
    disabled TEXT NOT NULL DEFAULT ''
);
"""


class PgDB:
    """Той самий інтерфейс, що й DB, але на Postgres (asyncpg)."""

    def __init__(self, dsn: str):
        # Neon/Supabase додають параметри, яких asyncpg не знає (channel_binding) — прибираємо їх
        from urllib.parse import parse_qsl, urlencode, urlsplit, urlunsplit

        parts = urlsplit(dsn)
        query = [(k, v) for k, v in parse_qsl(parts.query) if k not in ("channel_binding",)]
        self.dsn = urlunsplit(parts._replace(query=urlencode(query)))
        self.pool = None

    async def connect(self) -> None:
        import asyncpg

        self.pool = await asyncpg.create_pool(self.dsn, min_size=1, max_size=4, statement_cache_size=0)
        async with self.pool.acquire() as c:
            await c.execute(PG_SCHEMA)

    async def close(self) -> None:
        if self.pool:
            await self.pool.close()

    @staticmethod
    def _row(r) -> Tracked:
        return Tracked(**{k: r[k] for k in Tracked.__dataclass_fields__})

    async def add(self, user_id: int, store: str, url: str, name: str, price: int, currency: str) -> bool:
        res = await self.pool.execute(
            "INSERT INTO tracked (user_id, store, url, name, price, start_price, currency) "
            "VALUES ($1, $2, $3, $4, $5, $5, $6) ON CONFLICT (user_id, url) DO NOTHING",
            user_id, store, url, name, price, currency,
        )
        return res.endswith(" 1")

    async def list_for(self, user_id: int) -> list[Tracked]:
        return [self._row(r) for r in await self.pool.fetch("SELECT * FROM tracked WHERE user_id=$1 ORDER BY id", user_id)]

    async def all(self) -> list[Tracked]:
        return [self._row(r) for r in await self.pool.fetch("SELECT * FROM tracked ORDER BY url")]

    async def delete(self, user_id: int, item_id: int) -> bool:
        res = await self.pool.execute("DELETE FROM tracked WHERE id=$1 AND user_id=$2", item_id, user_id)
        return res.endswith(" 1")

    async def get_user(self, user_id: int) -> tuple[str, set[str]] | None:
        r = await self.pool.fetchrow("SELECT country, disabled FROM users WHERE user_id=$1", user_id)
        if not r:
            return None
        return r["country"], {k for k in r["disabled"].split(",") if k}

    async def set_country(self, user_id: int, country: str) -> None:
        await self.pool.execute(
            "INSERT INTO users (user_id, country) VALUES ($1, $2) "
            "ON CONFLICT (user_id) DO UPDATE SET country=excluded.country", user_id, country)

    async def set_disabled(self, user_id: int, country: str, disabled: set[str]) -> None:
        await self.pool.execute(
            "INSERT INTO users (user_id, country, disabled) VALUES ($1, $2, $3) "
            "ON CONFLICT (user_id) DO UPDATE SET disabled=excluded.disabled",
            user_id, country, ",".join(sorted(disabled)))

    async def delete_by_id(self, item_id: int) -> None:
        await self.pool.execute("DELETE FROM tracked WHERE id=$1", item_id)

    async def update_price(self, item_id: int, price: int) -> None:
        await self.pool.execute("UPDATE tracked SET price=$1, fails=0 WHERE id=$2", price, item_id)

    async def mark_fail(self, item_id: int) -> int:
        r = await self.pool.fetchrow("UPDATE tracked SET fails=fails+1 WHERE id=$1 RETURNING fails", item_id)
        return r["fails"] if r else 0


def open_db(database_url: str, sqlite_path: str):
    """Postgres, якщо задано DATABASE_URL, інакше SQLite-файл."""
    if database_url:
        return PgDB(database_url)
    return DB(sqlite_path)
