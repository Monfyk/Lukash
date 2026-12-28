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
subprocess.check_call([sys.executable, "-m", "pip", "install", "-q", "--disable-pip-version-check",
                       "--upgrade", "--target", DEPS, "-r", os.path.join(SRC, "requirements.txt")])

os.makedirs(os.path.join(HERE, "data"), exist_ok=True)
os.environ.setdefault("DB_PATH", os.path.join(HERE, "data", "bot.db"))  # база лежить поза кодом і не губиться
os.environ.setdefault("DEFAULT_COUNTRY", "at")
sys.path[:0] = [DEPS, SRC]
os.chdir(SRC)

print("==> Запускаю бота", flush=True)
import asyncio  # noqa: E402

from bot.main import main  # noqa: E402

asyncio.run(main())
