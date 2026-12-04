# KairoBoost — автоматичне встановлення Telegram-бота на Cloudflare Workers.
# Запуск: двічі клацни START.bat у цій папці.
$ErrorActionPreference = "Continue"  # попередження wrangler у stderr не мають зупиняти скрипт
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
# Windows PowerShell 5 за замовчуванням використовує старий TLS, який Cloudflare не приймає
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Set-Location -Path $PSScriptRoot

function Step($t) { Write-Host ""; Write-Host "==> $t" -ForegroundColor Cyan }
function Fail($t) { Write-Host ""; Write-Host "ПОМИЛКА: $t" -ForegroundColor Red; Read-Host "Натисни Enter, щоб закрити"; exit 1 }

Write-Host "KairoBoost — встановлення бота" -ForegroundColor Green
Write-Host "Скрипт: встановить Node.js (якщо треба), підключиться до твого Cloudflare, завантажить бота і підключить його до Telegram."

# --- 1. Node.js ---------------------------------------------------------------
Step "Перевіряю Node.js"
if (-not (Get-Command node -ErrorAction SilentlyContinue)) {
    Write-Host "Node.js не знайдено — встановлюю (може попросити дозвіл)..."
    winget install -e --id OpenJS.NodeJS.LTS --accept-source-agreements --accept-package-agreements
    $env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
    if (-not (Get-Command node -ErrorAction SilentlyContinue)) { Fail "Не вдалося встановити Node.js. Встанови вручну з nodejs.org (кнопка LTS) і запусти скрипт ще раз." }
}
Write-Host ("Node.js " + (node --version))

# --- 2. Дані ------------------------------------------------------------------
Step "Дані для бота"
$adminId = Read-Host "Твій Telegram ID (число від @userinfobot)"
if ($adminId -notmatch '^\d+$') { Fail "ID має бути числом." }

$sec = Read-Host "Токен бота від @BotFather (вставка правою кнопкою миші; символи не показуються)" -AsSecureString
$botToken = [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec))
if ($botToken -notmatch '^\d+:[\w-]{30,}$') { Fail "Схоже, токен вставлено неповністю. Скопіюй його з @BotFather ще раз." }

# Секретний ключ підпису: шукаємо signing_key.pem поруч, у Завантаженнях і на Робочому столі
$pem = Get-ChildItem -Path @($PSScriptRoot, "$env:USERPROFILE\Downloads", "$env:USERPROFILE\Desktop") -Filter "signing_key.pem" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $pem) {
    $p = Read-Host "Не знайшов signing_key.pem. Розпакуй KairoBoost-keys-PRIVATE.zip і вкажи повний шлях до signing_key.pem"
    if (-not (Test-Path $p)) { Fail "Файл не знайдено: $p" }
    $pem = Get-Item $p
}
Write-Host ("Ключ підпису: " + $pem.FullName)
$signingKey = Get-Content $pem.FullName -Raw
if ($signingKey -notmatch 'BEGIN PRIVATE KEY') { Fail "Це не той файл — потрібен signing_key.pem з архіву ключів." }

$priceStd = Read-Host "Ціна Standard у зірках (Enter = 250)"; if (-not $priceStd) { $priceStd = "250" }
$pricePro = Read-Host "Ціна Pro у зірках (Enter = 500)"; if (-not $pricePro) { $pricePro = "500" }
$webhookSecret = -join ((48..57) + (65..90) + (97..122) | Get-Random -Count 40 | ForEach-Object { [char]$_ })

# --- 3. Вхід у Cloudflare -------------------------------------------------------
Step "Вхід у Cloudflare — відкриється браузер, натисни «Allow»"
npx --yes wrangler@3 login
if ($LASTEXITCODE -ne 0) { Fail "Не вдалося увійти в Cloudflare." }

# --- 4. Сховище покупок -----------------------------------------------------------
Step "Створюю сховище для покупок (KV)"
$kvOut = (npx --yes wrangler@3 kv namespace create kairoboost 2>&1 | Out-String)
$m = [regex]::Match($kvOut, 'id\s*=\s*"([0-9a-f]{32})"')
if (-not $m.Success) {
    # Можливо, вже існує після попереднього запуску — шукаємо в списку
    $list = (npx --yes wrangler@3 kv namespace list 2>&1 | Out-String)
    $m = [regex]::Match($list, '"id":\s*"([0-9a-f]{32})",\s*"title":\s*"[^"]*kairoboost"')
    if (-not $m.Success) { $m = [regex]::Match($list, '"title":\s*"[^"]*kairoboost"[^}]*"id":\s*"([0-9a-f]{32})"') }
    if (-not $m.Success) { Write-Host $kvOut; Fail "Не вдалося створити сховище KV." }
}
$kvId = $m.Groups[1].Value
Write-Host "Сховище: $kvId"

# --- 5. Завантаження бота ---------------------------------------------------------
Step "Завантажую бота на Cloudflare"
@"
name = "kairoboost-bot"
main = "worker.js"
compatibility_date = "2024-11-01"

[[kv_namespaces]]
binding = "DB"
id = "$kvId"

[vars]
ADMIN_ID = "$adminId"
PRICE_STANDARD = "$priceStd"
PRICE_PRO = "$pricePro"
"@ | Set-Content -Path "wrangler.toml" -Encoding UTF8

# Перший раз — інтерактивно: новий акаунт Cloudflare попросить вибрати адресу *.workers.dev
npx --yes wrangler@3 deploy
# Другий раз — щоб прочитати адресу бота
$depOut = (npx --yes wrangler@3 deploy 2>&1 | Out-String)
Write-Host $depOut
$u = [regex]::Match($depOut, 'https://[a-z0-9.-]+\.workers\.dev')
if (-not $u.Success) { Fail "Не вдалося завантажити бота (див. повідомлення вище). Якщо Cloudflare просить вибрати піддомен workers.dev — зроби це в dash.cloudflare.com → Workers & Pages і запусти скрипт ще раз." }
$workerUrl = $u.Value

# --- 6. Секрети -------------------------------------------------------------------------
Step "Зберігаю секрети в Cloudflare (не на ПК)"
$botToken | npx --yes wrangler@3 secret put BOT_TOKEN
$webhookSecret | npx --yes wrangler@3 secret put WEBHOOK_SECRET
$signingKey | npx --yes wrangler@3 secret put SIGNING_KEY
if ($LASTEXITCODE -ne 0) { Fail "Не вдалося зберегти секрети." }

# --- 7. Підключення до Telegram -----------------------------------------------------
Step "Підключаю бота до Telegram"
# Нова адреса *.workers.dev вмикається не миттєво — пробуємо кілька разів
$setupUrl = "$workerUrl/setup?key=$webhookSecret"
$done = $false
for ($i = 1; $i -le 12 -and -not $done; $i++) {
    try {
        $r = Invoke-WebRequest -UseBasicParsing -Uri $setupUrl -TimeoutSec 20
        Write-Host ([System.Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray()))
        $done = $true
    } catch {
        Write-Host "Адреса ще не готова, чекаю 15 с... ($i/12)"
        Start-Sleep -Seconds 15
    }
}
if (-not $done) {
    Write-Host ""
    Write-Host "Не вдалося підключити автоматично. Відкрий це посилання в браузері через кілька хвилин:" -ForegroundColor Yellow
    Write-Host $setupUrl -ForegroundColor Yellow
    Write-Host "Має з'явитися «Готово: бот підключено ✅»."
}

# --- 8. Файл програми для покупців ---------------------------------------------------
Step "Завантажую програму в бота"
$exe = Get-ChildItem -Path @($PSScriptRoot, "$env:USERPROFILE\Downloads", "$env:USERPROFILE\Desktop") -Filter "KairoBoostPro*.exe" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $exe) {
    Write-Host "KairoBoostPro.exe не знайдено — надішли його боту вручну з підписом /setfile." -ForegroundColor Yellow
} else {
    Write-Host ("Файл: " + $exe.FullName)
    # Вписуємо адресу бота в програму: через неї програма перевіряє, на скількох ПК активовано ключ
    # (Standard — 1 ПК, Pro — 2). Оригінальний exe не змінюємо — готуємо копію.
    $sendPath = $exe.FullName
    $bytes = [IO.File]::ReadAllBytes($exe.FullName)
    $text = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
    $pos = $text.IndexOf("@@KAIROBOOST-LICENSE-URL@@")
    if ($pos -ge 0) {
        $urlBytes = [Text.Encoding]::ASCII.GetBytes($workerUrl)
        if ($urlBytes.Length -gt 250) { Fail "Задовга адреса бота: $workerUrl" }
        for ($i = 0; $i -lt 255; $i++) { $bytes[$pos + $i] = 0 }
        [Array]::Copy($urlBytes, 0, $bytes, $pos, $urlBytes.Length)
        $sendDir = Join-Path $env:TEMP "kairoboost-upload"
        New-Item -ItemType Directory -Force -Path $sendDir | Out-Null
        $sendPath = Join-Path $sendDir "KairoBoostPro.exe"
        [IO.File]::WriteAllBytes($sendPath, $bytes)
        Write-Host "Адресу бота вписано в програму ✅"
    } elseif (-not $text.Contains($workerUrl)) {
        Write-Host "Увага: у цьому exe немає місця для адреси бота — ключі не матимуть обмеження на кількість ПК." -ForegroundColor Yellow
    }
    # Надсилаємо файл у твій чат з ботом — Telegram зберігає його і дає ідентифікатор для повторної видачі
    $resp = & curl.exe -s -F "chat_id=$adminId" -F "document=@$sendPath" -F "caption=KairoBoostPro.exe — цей файл бот видає покупцям" "https://api.telegram.org/bot$botToken/sendDocument"
    $j = $null
    try { $j = $resp | ConvertFrom-Json } catch {}
    if (-not $j -or -not $j.ok) {
        Write-Host "Не вдалося надіслати файл: $resp" -ForegroundColor Yellow
        Write-Host "Напиши своєму боту /start і запусти скрипт ще раз (або надішли exe боту з підписом /setfile)." -ForegroundColor Yellow
    } else {
        $value = @{ file_id = $j.result.document.file_id; name = $exe.Name; date = (Get-Date).ToString("o") } | ConvertTo-Json -Compress
        $tmp = Join-Path $env:TEMP "kairoboost_file.json"
        [IO.File]::WriteAllText($tmp, $value)
        npx --yes wrangler@3 kv key put file --namespace-id=$kvId --path=$tmp --remote
        $ok = $LASTEXITCODE -eq 0
        if (-not $ok) {  # старіші версії wrangler не знають --remote (і так пишуть у хмару)
            npx --yes wrangler@3 kv key put file --namespace-id=$kvId --path=$tmp
            $ok = $LASTEXITCODE -eq 0
        }
        Remove-Item $tmp -ErrorAction SilentlyContinue
        if ($ok) {
            Write-Host "Програму додано — бот видаватиме її покупцям ✅" -ForegroundColor Green
            # Бот читає версію з exe і підписує її — програми покупців запропонують оновитися
            try {
                $u = Invoke-RestMethod -Uri "$workerUrl/api/update" -TimeoutSec 60
                if ($u.ok) { Write-Host ("Версія програми: " + $u.version + " — у покупців з'явиться кнопка «Оновити» ✅") -ForegroundColor Green }
            } catch {}
        }
        else { Write-Host "Файл надіслано, але не вдалося зберегти в сховище — надішли exe боту з підписом /setfile." -ForegroundColor Yellow }
    }
}

Remove-Item "wrangler.toml" -ErrorAction SilentlyContinue
$botToken = $null; $signingKey = $null

Write-Host ""
Write-Host "ГОТОВО ✅" -ForegroundColor Green
Write-Host "1. Відкрий свого бота в Telegram і напиши /start"
Write-Host "2. Перевір: /give $adminId pro — має прийти ключ і файл програми"
Write-Host "Нова версія програми: поклади новий KairoBoostPro.exe поруч зі скриптом і запусти START.bat ще раз."
Write-Host "Адреса бота на Cloudflare: $workerUrl"
Read-Host "Натисни Enter, щоб закрити"
