#!/usr/bin/env bash
# Безкоштовний сервер Google Cloud (e2-micro) для бота. Запуск у Google Cloud Shell:
#   bash <(curl -fsSL https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy/gcp.sh)
# Спершу перевіряє, чи відкривається Zara з сервера; якщо ні — видаляє сервер і нічого не змінює.
set -euo pipefail
NAME=salebot
ZONE="${ZONE:-us-central1-a}"   # безкоштовні регіони: us-central1, us-west1, us-east1
RAW="https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy"

PROJECT="$(gcloud config get-value project 2>/dev/null || true)"
if [ -z "$PROJECT" ] || [ "$PROJECT" = "(unset)" ]; then
  PROJECT="$(gcloud projects list --format='value(projectId)' --limit=1)"
  if [ -z "$PROJECT" ]; then
    PROJECT="salebot-$RANDOM$RANDOM"
    gcloud projects create "$PROJECT" --name=salebot
  fi
  gcloud config set project "$PROJECT" >/dev/null
fi
echo "==> Проєкт: $PROJECT"

if [ "$(gcloud billing projects describe "$PROJECT" --format='value(billingEnabled)' 2>/dev/null)" != "True" ]; then
  ACC="$(gcloud billing accounts list --filter=open=true --format='value(name)' --limit=1)"
  if [ -z "$ACC" ]; then
    echo "Немає платіжного акаунта. Відкрий https://console.cloud.google.com/billing , додай картку"
    echo "(для безкоштовного сервера гроші не списуються) і запусти цю команду ще раз."
    exit 1
  fi
  gcloud billing projects link "$PROJECT" --billing-account="$ACC" >/dev/null
fi

echo "==> Вмикаю Compute Engine (до хвилини)"
gcloud services enable compute.googleapis.com

if ! gcloud compute instances describe "$NAME" --zone "$ZONE" >/dev/null 2>&1; then
  echo "==> Створюю безкоштовний сервер e2-micro"
  gcloud compute instances create "$NAME" --zone "$ZONE" --machine-type e2-micro \
    --image-family ubuntu-2404-lts-amd64 --image-project ubuntu-os-cloud \
    --boot-disk-size 30GB --boot-disk-type pd-standard >/dev/null
  echo "==> Чекаю, поки сервер запуститься"
  sleep 45
fi

ssh_vm() { gcloud compute ssh "$NAME" --zone "$ZONE" --quiet --command "$1"; }

echo "==> Перевіряю, чи відкривається Zara з сервера"
CODE="$(ssh_vm "curl -s -o /dev/null -w '%{http_code}' -A 'Mozilla/5.0' 'https://www.zara.com/at/en/categories?ajax=true'" 2>/dev/null | tail -c 3)"
echo "Zara відповіла: $CODE"
if [ "$CODE" != "200" ]; then
  echo "На жаль, Zara блокує і цей сервер. Видаляю його — бот лишається на Render, нічого не змінилось."
  gcloud compute instances delete "$NAME" --zone "$ZONE" --quiet
  exit 0
fi

echo
read -r -s -p "✅ Zara працює! Встав токен бота від @BotFather (символів не видно) і натисни Enter: " TOKEN </dev/tty
echo
printf '%s' "$TOKEN" | gcloud compute ssh "$NAME" --zone "$ZONE" --quiet --command \
  'T="$(cat)"; curl -fsSL '"$RAW"'/install.sh -o /tmp/install.sh && sudo BOT_TOKEN="$T" DEFAULT_COUNTRY=at bash /tmp/install.sh </dev/null'
echo
echo "🎉 ГОТОВО: бот працює на сервері Google. Напиши Claude «готово»."
