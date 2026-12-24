#!/usr/bin/env bash
# Безкоштовний сервер Oracle Cloud (Always Free) для бота. Запуск в Oracle Cloud Shell:
#   bash <(curl -fsSL https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy/oracle.sh)
# Спершу перевіряє, чи відкривається Zara з сервера; якщо ні — видаляє сервер і нічого не змінює.
set -uo pipefail
RAW="https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy"
NAME=salebot
C="${OCI_TENANCY:-}"
if [ -z "$C" ]; then echo "Запусти цей скрипт саме в Oracle Cloud Shell (значок >_ угорі праворуч у консолі)."; exit 1; fi

# json-помічник: j 'вираз над d'  (d — розібраний JSON зі stdin)
j() { python3 -c 'import sys,json
try: d=json.load(sys.stdin)
except Exception: d={}
try: r=eval(sys.argv[1])
except Exception: r=""
print("" if r is None else r)' "$1"; }

echo "==> Мережа"
VCN=$(oci network vcn list -c "$C" --display-name salebot-vcn 2>/dev/null | j 'd["data"][0]["id"]')
if [ -z "$VCN" ]; then
  VCN=$(oci network vcn create -c "$C" --cidr-blocks '["10.0.0.0/16"]' --display-name salebot-vcn \
        --dns-label salebot --wait-for-state AVAILABLE 2>/dev/null | j 'd["data"]["id"]')
  [ -z "$VCN" ] && { echo "Не вдалося створити мережу"; exit 1; }
fi
IGW=$(oci network internet-gateway list -c "$C" --vcn-id "$VCN" 2>/dev/null | j 'd["data"][0]["id"]')
if [ -z "$IGW" ]; then
  IGW=$(oci network internet-gateway create -c "$C" --vcn-id "$VCN" --is-enabled true \
        --display-name salebot-igw --wait-for-state AVAILABLE 2>/dev/null | j 'd["data"]["id"]')
fi
RT=$(oci network vcn get --vcn-id "$VCN" | j 'd["data"]["default-route-table-id"]')
oci network route-table update --rt-id "$RT" --force \
  --route-rules "[{\"destination\":\"0.0.0.0/0\",\"destinationType\":\"CIDR_BLOCK\",\"networkEntityId\":\"$IGW\"}]" >/dev/null
SUBNET=$(oci network subnet list -c "$C" --vcn-id "$VCN" 2>/dev/null | j 'd["data"][0]["id"]')
if [ -z "$SUBNET" ]; then
  SUBNET=$(oci network subnet create -c "$C" --vcn-id "$VCN" --cidr-block 10.0.0.0/24 \
           --display-name salebot-subnet --dns-label sub --wait-for-state AVAILABLE 2>/dev/null | j 'd["data"]["id"]')
fi
[ -z "$SUBNET" ] && { echo "Не вдалося створити підмережу"; exit 1; }

[ -f ~/.ssh/id_rsa ] || ssh-keygen -q -t rsa -b 4096 -N "" -f ~/.ssh/id_rsa

INST=$(oci compute instance list -c "$C" --display-name "$NAME" --lifecycle-state RUNNING 2>/dev/null | j 'd["data"][0]["id"]')
if [ -z "$INST" ]; then
  echo "==> Створюю безкоштовний сервер (може зайняти кілька хвилин)"
  ADS=$(oci iam availability-domain list -c "$C" | j '" ".join(a["name"] for a in d["data"])')
  for SHAPE in VM.Standard.E2.1.Micro VM.Standard.A1.Flex; do
    IMG=$(oci compute image list -c "$C" --operating-system "Canonical Ubuntu" --operating-system-version "24.04" \
          --shape "$SHAPE" --sort-by TIMECREATED --sort-order DESC --limit 1 2>/dev/null | j 'd["data"][0]["id"]')
    [ -z "$IMG" ] && continue
    EXTRA=()
    [ "$SHAPE" = "VM.Standard.A1.Flex" ] && EXTRA=(--shape-config '{"ocpus":1,"memoryInGBs":6}')
    for AD in $ADS; do
      echo "    пробую $SHAPE у $AD"
      OUT=$(oci compute instance launch -c "$C" --availability-domain "$AD" --shape "$SHAPE" "${EXTRA[@]}" \
            --subnet-id "$SUBNET" --image-id "$IMG" --assign-public-ip true --display-name "$NAME" \
            --ssh-authorized-keys-file ~/.ssh/id_rsa.pub --wait-for-state RUNNING 2>&1)
      INST=$(echo "$OUT" | j 'd["data"]["id"]')
      [ -n "$INST" ] && break 2
      echo "$OUT" | grep -qi "capacity" && echo "      немає вільних серверів, пробую далі" || echo "$OUT" | tail -5
    done
  done
fi
if [ -z "$INST" ]; then
  echo "Oracle зараз не має вільних безкоштовних серверів у твоєму регіоні. Спробуй цю саму команду пізніше"
  echo "(часто звільняються вночі). Бот поки лишається на Render."
  exit 1
fi

IP=$(oci compute instance list-vnics --instance-id "$INST" | j 'd["data"][0]["public-ip"]')
echo "==> Сервер: $IP. Чекаю, поки він завантажиться"
SSH=(ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10 -o LogLevel=ERROR "ubuntu@$IP")
for i in $(seq 1 30); do "${SSH[@]}" true 2>/dev/null && break; sleep 10; done

echo "==> Перевіряю, чи відкривається Zara з сервера"
CODE=$("${SSH[@]}" "curl -s -o /dev/null -w '%{http_code}' -A 'Mozilla/5.0' 'https://www.zara.com/at/en/categories?ajax=true'" 2>/dev/null | tail -c 3)
echo "Zara відповіла: $CODE"
if [ "$CODE" != "200" ]; then
  echo "На жаль, Zara блокує і цей сервер. Видаляю його — бот лишається на Render, нічого не змінилось."
  oci compute instance terminate --instance-id "$INST" --force >/dev/null
  exit 0
fi

echo
read -r -s -p "✅ Zara працює! Встав токен бота від @BotFather (символів не видно) і натисни Enter: " TOKEN </dev/tty
echo
printf '%s' "$TOKEN" | "${SSH[@]}" \
  'T="$(cat)"; curl -fsSL '"$RAW"'/install.sh -o /tmp/install.sh && sudo BOT_TOKEN="$T" DEFAULT_COUNTRY=at bash /tmp/install.sh </dev/null'
echo
echo "🎉 ГОТОВО: бот працює на сервері Oracle. Напиши Claude «готово»."
