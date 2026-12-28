"""Запускач для FPS.ms (і будь-якого хостингу, що запускає один app.py).

Під час кожного старту завантажує свіжий код бота з GitHub, ставить залежності й запускає бота.
Потрібні змінні середовища: BOT_TOKEN (обов'язково), DEFAULT_COUNTRY (необов'язково, за замовчуванням at).
"""
import io
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request

BRANCH = "ccr-62b5db87-bci6e0"
URL = f"https://codeload.github.com/monfyk/lukash/tar.gz/refs/heads/{BRANCH}"
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "salebot")
DEPS = os.path.join(HERE, ".pydeps")


class _Tee:
    """Дублює вивід у boot.log, щоб його можна було прочитати через файловий менеджер / API панелі."""

    def __init__(self, stream, path):
        self.stream, self.file = stream, open(path, "a", encoding="utf-8", buffering=1)

    def write(self, data):
        self.stream.write(data)
        self.file.write(data)

    def flush(self):
        self.stream.flush()
        self.file.flush()


_log = os.path.join(HERE, "boot.log")
if os.path.exists(_log) and os.path.getsize(_log) > 200_000:
    os.remove(_log)
sys.stdout = _Tee(sys.stdout, _log)
sys.stderr = _Tee(sys.stderr, _log)
SKIP = {"asyncpg"}  # база тут — файл SQLite, Postgres-драйвер лише забирає пам'ять і диск

# Налаштування з /home/container/.env (токен тощо), якщо їх не задано в панелі
_env = os.path.join(HERE, ".env")
if os.path.exists(_env):
    for _line in open(_env, encoding="utf-8"):
        _line = _line.strip()
        if _line and not _line.startswith("#") and "=" in _line:
            _k, _v = _line.split("=", 1)
            os.environ.setdefault(_k.strip(), _v.strip().strip('"').strip("'"))

print("==> Завантажую код бота з GitHub", flush=True)
try:
    data = urllib.request.urlopen(URL, timeout=60).read()
    tmp = SRC + ".new"
    shutil.rmtree(tmp, ignore_errors=True)
    with tarfile.open(fileobj=io.BytesIO(data)) as t:
        if hasattr(tarfile, "data_filter"):
            t.extractall(tmp, filter="data")
        else:
            t.extractall(tmp)
    inner = os.path.join(tmp, os.listdir(tmp)[0])
    shutil.rmtree(SRC, ignore_errors=True)
    shutil.move(inner, SRC)
    shutil.rmtree(tmp, ignore_errors=True)
except Exception as e:  # GitHub недоступний — запускаємо попередню версію, якщо вона є
    print(f"!! Не вдалося завантажити код: {e}", flush=True)
    if not os.path.isdir(SRC):
        raise

print("==> Встановлюю бібліотеки", flush=True)
reqs = [r.strip() for r in open(os.path.join(SRC, "requirements.txt"), encoding="utf-8")
        if r.strip() and not r.startswith("#") and r.split("=")[0].split(">")[0].split("<")[0].strip().lower() not in SKIP]
marker = os.path.join(DEPS, ".installed")
if not os.path.exists(marker) or open(marker).read() != "\n".join(reqs):  # ставимо лише коли список змінився
    res = subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--disable-pip-version-check",
                          "--no-cache-dir", "--upgrade", "--target", DEPS, *reqs],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(res.stdout[-4000:], flush=True)
    if res.returncode != 0:
        raise SystemExit(f"pip завершився з кодом {res.returncode}")
    with open(marker, "w") as f:
        f.write("\n".join(reqs))

os.makedirs(os.path.join(HERE, "data"), exist_ok=True)
os.environ.setdefault("DB_PATH", os.path.join(HERE, "data", "bot.db"))  # база лежить поза кодом і не губиться
os.environ.setdefault("DEFAULT_COUNTRY", "at")
sys.path[:0] = [DEPS, SRC]
os.chdir(SRC)

print("==> Запускаю бота", flush=True)
import asyncio  # noqa: E402

from bot.main import main  # noqa: E402

asyncio.run(main())
