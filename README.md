# Telegram-бот знижок на одяг

Бот збирає знижки з сайтів одягу і стежить за цінами на речі, які ти йому надіслав.

**Магазини:** 🇺🇦 Україна — Zara, New Yorker, Reserved, Cropp, House, Mohito, Sinsay; 🇦🇹 Австрія — Zara, New Yorker, Reserved, C&A, Mango; 🇪🇸 Іспанія — Zara, New Yorker, Reserved, Cropp, House, Mohito, C&A, Mango; 🇵🇹 Португалія — Zara, New Yorker, Reserved, Mango. Країну й галочки магазинів кожен обирає в ⚙️ Налаштуваннях.

Mango: у кожній категорії розпродажу показуються перші 36 речей (API сайту віддає ціни лише по одному товару).

## Що вміє

- **🔥 Знижки** → обираєш бренд → «Жінки / Чоловіки» → категорію (джинси, куртки, футболки…) → бот показує речі
  зі знижкою (фото, стара й нова ціна, % знижки, посилання), від найбільшої знижки.
- **🛍 Усі бренди разом** → обираєш тип (напр. «Джинси») → знижки з **усіх** магазинів в одному списку.
- **🌍 Найвигідніше з усіх країн** (або `/best`) → обираєш тип → найбільші знижки з усіх магазинів України, Австрії, Іспанії й Португалії.
  Якщо та сама річ є в кількох країнах, бот показує найдешевшу (у перерахунку на євро за курсом НБУ) і ціни в інших країнах.
- **Відстеження за посиланням**: кидаєш боту посилання на річ → він запам'ятовує ціну і кожні 30 хв перевіряє.
  Щойно ціна знизиться — надсилає повідомлення «🔥 Ціна знизилась!». Під кожною карткою також є кнопка «🔔 Стежити за ціною».
- **📌 Мої відстеження**: список речей, за якими стежить бот, з кнопками видалення.

## Чому немає H&M, Bershka, Pull&Bear, Stradivarius, Massimo Dutti, Mango, Zalando, Peek & Cloppenburg, About You

Їхні сайти блокують автоматичні запити (антибот-захист Akamai / Cloudflare / Vercel), а About You віддає товари лише через закритий API. Обходити захист бот не буде.
Якщо в якогось із них з'явиться відкритий API, магазин додається одним файлом (див. «Як додати магазин»).

## Запуск локально

```bash
pip install -r requirements.txt
cp .env.example .env        # і впиши BOT_TOKEN від @BotFather
python -m bot.main
```

## Хостинг 24/7

Боту потрібен сервер, що працює постійно (він сам опитує Telegram, вебхук не потрібен).
База — один файл SQLite, тому потрібен **постійний диск** (volume), інакше відстеження зникнуть після перезапуску.

### Безкоштовно без сервера — Render + Neon + cron-job.org

Картка не потрібна. Бот працює в режимі вебхука, а дані зберігає в безкоштовній базі Postgres.

1. **База (Neon).** Зареєструйся на <https://neon.tech> → Create project (регіон *Frankfurt*) →
   скопіюй *Connection string* (`postgresql://...`).
2. **Бот (Render).** Зареєструйся на <https://render.com> через GitHub → **New → Blueprint** →
   обери репозиторій `monfyk/lukash` (Render сам знайде `render.yaml`) → впиши:
   - `BOT_TOKEN` — токен від @BotFather,
   - `DATABASE_URL` — рядок з Neon.

   Натисни **Apply**. Через 2–3 хвилини бот запрацює. Адресу вебхука бот бере з `RENDER_EXTERNAL_URL`
   і реєструє в Telegram сам.
3. **Щоб не засинав (cron-job.org).** Безкоштовний Render засинає після 15 хв без запитів.
   Зареєструйся на <https://cron-job.org> → Create cronjob → URL `https://<твій-сервіс>.onrender.com/health`
   → кожні **10 хвилин**. Безкоштовних 750 годин на місяць вистачає, щоб сервіс працював цілодобово.

### Безкоштовно — Oracle Cloud Always Free

1. Зареєструйся на <https://www.oracle.com/cloud/free/>. Картку просять лише для перевірки, гроші не списуються,
   якщо не переходиш на платний план.
2. Create a VM instance → Image: **Ubuntu 24.04** → Shape: **VM.Standard.E2.1.Micro** (Always Free) або
   **Ampere A1** (теж безкоштовно) → завантаж або збережи SSH-ключ → Create.
3. Підключись до сервера (`ssh ubuntu@<IP>` або кнопка Cloud Shell → SSH) і виконай одну команду:

```bash
curl -fsSL https://raw.githubusercontent.com/monfyk/lukash/ccr-62b5db87-bci6e0/deploy/install.sh | sudo bash
```

Скрипт попросить токен бота, встановить усе потрібне і запустить бота як системний сервіс
(сам стартує після перезавантаження і перезапускається після збоїв). Логи: `sudo journalctl -u salebot -f`.
Оновлення коду: запусти ту саму команду ще раз.

### Варіант 1 — будь-який VPS (Hetzner, DigitalOcean, Contabo… від ~4 €/міс)

```bash
git clone <цей репозиторій> && cd Lukash
cp .env.example .env && nano .env      # BOT_TOKEN=...
docker compose up -d --build
docker compose logs -f                 # подивитись логи
```

База лежить у `./data/bot.db`, бот сам перезапускається після збоїв і перезавантаження сервера.

### Варіант 2 — Fly.io

```bash
fly launch --no-deploy --copy-config   # назву app у fly.toml зроби унікальною
fly volumes create bot_data --size 1 --region waw
fly secrets set BOT_TOKEN=123456:ABC...
fly deploy
```

### Варіант 3 — Railway

New Project → Deploy from GitHub repo → обрати цей репозиторій (Dockerfile підхопиться сам) →
Variables: `BOT_TOKEN` → Settings → додати Volume з mount path `/app/data`.

## Налаштування (`.env`)

| Змінна | За замовчуванням | Що це |
|---|---|---|
| `BOT_TOKEN` | — | токен від @BotFather (обов'язково) |
| `CHECK_INTERVAL_MIN` | `30` | як часто перевіряти відстежувані речі |
| `DEFAULT_COUNTRY` | `ua` | країна для нових користувачів (`ua`, `at`, `es` або `pt`); кожен може змінити її в ⚙️ Налаштуваннях |
| `DB_PATH` | `data/bot.db` | файл бази SQLite |
| `DATABASE_URL` | — | Postgres (Neon, Supabase…). Якщо задано — використовується замість SQLite |
| `WEBHOOK_BASE` | — | публічна адреса для режиму вебхука (на Render задається сама через `RENDER_EXTERNAL_URL`) |
| `PORT` | `8080` | порт для режиму вебхука |

## Як додати магазин

1. Створи `bot/stores/<магазин>.py` з класом, що успадковує `Store`, і реалізуй 4 методи:
   `categories()`, `discounted(category_id)`, `matches_url(url)`, `product_by_url(url)`.
2. Додай його в список у `bot/stores/__init__.py`.

Інші бренди групи LPP (той самий движок, що й Reserved) додаються одним рядком: `LPPStore(client, "key", "Назва", "domain.com")`.

## Структура

```
bot/
  main.py        — хендлери Telegram (меню, кнопки, посилання)
  watcher.py     — фонова перевірка цін і сповіщення
  db.py          — SQLite (відстежувані речі)
  config.py      — налаштування з .env
  stores/
    base.py      — Product, Category, базовий Store
    zara.py      — Zara (JSON-API сайту)
    newyorker.py — New Yorker (публічне API каталогу)
    lpp.py       — Reserved, Cropp, House, Mohito
```
