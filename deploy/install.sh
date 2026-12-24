#!/usr/bin/env bash
# Встановлення бота на чистий Ubuntu/Debian сервер (напр. Oracle Cloud Always Free).
# Запуск:  curl -fsSL https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy/install.sh | sudo bash
set -euo pipefail

REPO="https://github.com/monfyk/lukash.git"
BRANCH="${BRANCH:-ccr-62b5db87-bci6e0}"
DIR="/opt/salebot"
SERVICE="salebot"

if [ "$(id -u)" -ne 0 ]; then echo "Запусти через sudo"; exit 1; fi

echo "==> Встановлюю Python і git"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq git python3 python3-venv python3-pip >/dev/null

echo "==> Завантажую код"
if [ -d "$DIR/.git" ]; then
  git -C "$DIR" fetch -q origin "$BRANCH" && git -C "$DIR" checkout -q -B "$BRANCH" FETCH_HEAD
else
  git clone -q -b "$BRANCH" "$REPO" "$DIR"
fi

id -u salebot >/dev/null 2>&1 || useradd --system --home "$DIR" --shell /usr/sbin/nologin salebot

echo "==> Встановлюю залежності"
python3 -m venv "$DIR/.venv"
"$DIR/.venv/bin/pip" install -q --upgrade pip
"$DIR/.venv/bin/pip" install -q -r "$DIR/requirements.txt"

if [ ! -f "$DIR/.env" ]; then
  TOKEN="${BOT_TOKEN:-}"
  if [ -z "$TOKEN" ]; then
    read -r -p "Встав токен бота від @BotFather: " TOKEN </dev/tty
  fi
  cat > "$DIR/.env" <<ENV
BOT_TOKEN=$TOKEN
CHECK_INTERVAL_MIN=30
DEFAULT_COUNTRY=${DEFAULT_COUNTRY:-at}
DB_PATH=$DIR/data/bot.db
ENV
  chmod 600 "$DIR/.env"
fi
mkdir -p "$DIR/data"
chown -R salebot:salebot "$DIR"

echo "==> Створюю системний сервіс (автозапуск і перезапуск після збоїв)"
cat > /etc/systemd/system/$SERVICE.service <<UNIT
[Unit]
Description=Telegram sale bot
After=network-online.target
Wants=network-online.target

[Service]
User=salebot
WorkingDirectory=$DIR
ExecStart=$DIR/.venv/bin/python -m bot.main
Restart=always
RestartSec=10

[Install]
WantedBy=multi-user.target
UNIT
systemctl daemon-reload
systemctl enable -q --now $SERVICE
systemctl restart $SERVICE
sleep 5
systemctl --no-pager --lines=5 status $SERVICE || true
echo
echo "Готово! Логи:      sudo journalctl -u $SERVICE -f"
echo "Оновити код:       запусти цей самий скрипт ще раз"
