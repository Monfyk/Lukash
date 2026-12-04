import os


def _load_dotenv(path: str = ".env") -> None:
    """Мінімальний завантажувач .env без зайвих залежностей."""
    if not os.path.exists(path):
        return
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            key, value = line.split("=", 1)
            os.environ.setdefault(key.strip(), value.strip().strip('"').strip("'"))


_load_dotenv()

BOT_TOKEN = os.environ.get("BOT_TOKEN", "")
CHECK_INTERVAL_MIN = int(os.environ.get("CHECK_INTERVAL_MIN", "30"))
# Країна за замовчуванням для нових користувачів (ua / at)
DEFAULT_COUNTRY = os.environ.get("DEFAULT_COUNTRY", "ua").strip().lower()
DB_PATH = os.environ.get("DB_PATH", "data/bot.db")

# Postgres (напр. Neon). Якщо задано — використовується замість SQLite-файлу
DATABASE_URL = os.environ.get("DATABASE_URL", "")
# Режим вебхука: публічна адреса сервісу. На Render підставляється автоматично (RENDER_EXTERNAL_URL)
WEBHOOK_BASE = (os.environ.get("WEBHOOK_BASE") or os.environ.get("RENDER_EXTERNAL_URL") or "").rstrip("/")
PORT = int(os.environ.get("PORT", "8080"))
