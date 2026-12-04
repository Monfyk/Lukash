// KairoBoost — Telegram-бот для продажу (Cloudflare Worker).
//
// Оплата — Telegram Stars (XTR): Telegram вимагає зірки для цифрових товарів у ботах.
// Після оплати бот сам створює ключ ліцензії (той самий підпис ECDSA P-256, що перевіряє програма),
// надсилає його покупцю разом з файлом програми і зберігає покупку в KV.
//
// Налаштування (Cloudflare → Worker → Settings → Variables and Secrets):
//   BOT_TOKEN       (секрет) токен від @BotFather
//   WEBHOOK_SECRET  (секрет) будь-який випадковий рядок, напр. 40 літер і цифр
//   SIGNING_KEY     (секрет) вміст keys-private/signing_key.pem (разом з рядками BEGIN/END)
//   ADMIN_ID        твій числовий Telegram ID (дізнатися: @userinfobot)
//   PRICE_STANDARD  ціна Standard у зірках, напр. 250
//   PRICE_PRO       ціна Pro у зірках, напр. 500
// Прив'язка KV-сховища: назва змінної DB.

const MSG_PREFIX = "KairoBoost-License-v1";
const ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
const TIER = { std: 1, pro: 2 };
const TIER_NAME = { 1: "Standard", 2: "Pro" };

// ---------------------------------------------------------------------------
// Ключі ліцензій (сумісні з src/license.cpp і tools/keygen.py)
// ---------------------------------------------------------------------------

function b32(bytes) {
  let bits = 0n;
  for (const b of bytes) bits = (bits << 8n) | BigInt(b);
  const n = Math.ceil((bytes.length * 8) / 5);
  bits <<= BigInt(n * 5 - bytes.length * 8);
  let out = "";
  for (let i = n - 1; i >= 0; i--) out += ALPHABET[Number((bits >> BigInt(5 * i)) & 31n)];
  return out;
}

let cachedKey = null;
async function signingKey(env) {
  if (cachedKey) return cachedKey;
  const b64 = env.SIGNING_KEY.replace(/-----[^-]+-----/g, "").replace(/\s+/g, "");
  const der = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
  cachedKey = await crypto.subtle.importKey("pkcs8", der, { name: "ECDSA", namedCurve: "P-256" }, false, ["sign"]);
  return cachedKey;
}

export async function makeLicenseKey(env, tier) {
  const payload = new Uint8Array(6);
  const serial = crypto.getRandomValues(new Uint32Array(1))[0];
  payload[0] = 1;
  payload[1] = tier;
  new DataView(payload.buffer).setUint32(2, serial, true);
  const prefix = new TextEncoder().encode(MSG_PREFIX);
  const msg = new Uint8Array(prefix.length + payload.length);
  msg.set(prefix);
  msg.set(payload, prefix.length);
  // WebCrypto повертає підпис у форматі r||s (64 байти) — саме так його чекає програма
  const sig = new Uint8Array(await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, await signingKey(env), msg));
  const raw = new Uint8Array(70);
  raw.set(payload);
  raw.set(sig, 6);
  const t = b32(raw);
  return { key: t.match(/.{1,8}/g).join("-"), serial };
}

// ---------------------------------------------------------------------------
// Telegram API
// ---------------------------------------------------------------------------

async function tg(env, method, body) {
  const r = await fetch(`https://api.telegram.org/bot${(env.BOT_TOKEN || "").trim()}/${method}`, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  const j = await r.json().catch(() => ({ ok: false }));
  if (!j.ok) console.log("Telegram", method, JSON.stringify(j));
  return j;
}

const send = (env, chatId, text, extra = {}) =>
  tg(env, "sendMessage", { chat_id: chatId, text, parse_mode: "HTML", disable_web_page_preview: true, ...extra });

function prices(env) {
  const std = parseInt(env.PRICE_STANDARD || "250", 10);
  const pro = parseInt(env.PRICE_PRO || "500", 10);
  return { std, pro, up: Math.max(1, pro - std) };
}

// ---------------------------------------------------------------------------
// Сховище (KV)
// ---------------------------------------------------------------------------

async function getJson(env, key, def) {
  const v = await env.DB.get(key);
  return v ? JSON.parse(v) : def;
}
const putJson = (env, key, v) => env.DB.put(key, JSON.stringify(v));

async function userPurchases(env, uid) {
  return getJson(env, `user:${uid}`, []);
}

async function bestTier(env, uid) {
  const list = await userPurchases(env, uid);
  return list.filter((p) => !p.refunded).reduce((m, p) => Math.max(m, p.tier), 0);
}

async function addPurchase(env, uid, rec) {
  const list = await userPurchases(env, uid);
  list.push(rec);
  await putJson(env, `user:${uid}`, list);
  if (rec.charge) await putJson(env, `charge:${rec.charge}`, { uid, ...rec });
  const st = await getJson(env, "stats", { std: 0, pro: 0, up: 0, gift: 0, stars: 0, refunds: 0 });
  st[rec.kind] = (st[rec.kind] || 0) + 1;
  st.stars += rec.stars || 0;
  await putJson(env, "stats", st);
  // Звідки прийшов покупець (посилання t.me/бот?start=джерело)
  const src = await env.DB.get(`src:${uid}`);
  if (src && rec.kind !== "gift") {
    const ss = await getJson(env, "sources", {});
    const e = (ss[src] = ss[src] || { users: 0, sales: 0, stars: 0 });
    e.sales += 1;
    e.stars += rec.stars || 0;
    await putJson(env, "sources", ss);
  }
}

// Перший /start з міткою джерела: запам'ятовуємо, звідки прийшла людина
async function trackSource(env, uid, text) {
  const m = text.match(/^\/start\s+([A-Za-z0-9_-]{1,32})$/);
  if (!m || (await env.DB.get(`src:${uid}`))) return;
  await env.DB.put(`src:${uid}`, m[1]);
  const ss = await getJson(env, "sources", {});
  const e = (ss[m[1]] = ss[m[1]] || { users: 0, sales: 0, stars: 0 });
  e.users += 1;
  await putJson(env, "sources", ss);
}

// ---------------------------------------------------------------------------
// Тексти (українська, англійська, німецька, російська)
// ---------------------------------------------------------------------------

const LANGS = { uk: "🇺🇦 Українська", en: "🇬🇧 English", de: "🇩🇪 Deutsch", ru: "🇷🇺 Русский" };

export const T = {
  uk: {
    about: `<b>KairoBoost</b> — вичавлює з твого ПК максимум для ігор 🎮

🖥 <b>Монітор на повну.</b> Windows часто тримає 144/240 Гц монітор на 60 Гц — KairoBoost це помічає і вмикає максимальну частоту.
⚡ <b>Менша затримка вводу.</b> Точний таймер 0.5 мс, високий пріоритет гри, ядра процесора без «сну» — клік швидше доходить до гри.
📈 <b>Стабільніший FPS.</b> Менше фризів і просідань: фонові програми й Windows не забирають ресурси під час гри.
📶 <b>Пінг без стрибків.</b> Пакети гри йдуть першими (QoS), мережева карта не засинає, Windows не гальмує мережу.
🎯 <b>БУСТ в один клік.</b> Натиснув — програма дочекається гри й увімкне все сама.
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — або будь-яка своя гра.

<b>Pro</b> — ще й:
🧠 <b>Порадник під твій ПК.</b> Знаходить, що реально ріже FPS: вимкнений XMP (до +15% FPS), гра на вбудованій відеокарті, одна планка пам'яті, Wi-Fi замість кабелю — і пояснює, що зробити.
🧹 Очистка ОЗУ на старті гри
🌐 Найшвидший DNS і тест пінгу до серверів
🎮 Налаштування Fortnite для макс. FPS і пінг до регіонів

🔒 Безпечно для акаунта: не чіпає файли й пам'ять гри — лише налаштування Windows.
🪶 Під час гри сама майже не бере ресурсів.
🎁 7 днів Pro безкоштовно · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Умови покупки</b>

• Ти купуєш ліцензію KairoBoost для особистого використання. Ключ — для одного користувача.
• Програма змінює лише налаштування Windows; усі зміни можна відкотити кнопкою «Відкотити все».
• Результат залежить від твого ПК і мережі; конкретний приріст FPS чи пінгу не гарантується.
• Повернення: протягом 14 днів, якщо програма не працює на твоєму ПК — напиши в /paysupport.
• KairoBoost не пов'язаний з Epic Games, Valve, Riot Games та іншими видавцями ігор.`,
    footer: "Умови: /terms · Підтримка: /paysupport · Мова: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Оновити до Pro — {p} ⭐",
    btnAbout: "ℹ️ Що вміє", btnKeys: "🔑 Мої ключі", btnDownload: "📥 Завантажити програму", btnSupport: "💬 Підтримка",
    btnLang: "🌐 Мова",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Оновлення до KairoBoost Pro",
    descStd: "Standard: БУСТ в один клік, повна частота монітора, менша затримка вводу, твіки Windows для будь-якої гри.",
    descPro: "Pro: усе зі Standard + порадник під твій ПК, очистка ОЗУ, найшвидший DNS, тест пінгу, налаштування Fortnite.",
    alreadyPro: "У тебе вже є Pro 💎", upOnlyStd: "Оновлення до Pro — для власників Standard.",
    alreadyHave: "У тебе вже є ця ліцензія — /mykeys",
    priceChanged: "Ціна змінилась — відкрий меню /start і спробуй ще раз.",
    noFile: "Програма ось-ось з'явиться тут — спробуй трохи пізніше 🙏",
    fileCaption: "Запусти KairoBoostPro.exe і дозволь права адміністратора. Якщо Windows покаже «Windows захистила ваш ПК» — «Докладніше» → «Однаково запустити».\nКлюч вводиться в Налаштування ⚙ → «Ліцензія».",
    thanks: "✅ Дякую за покупку! Твій ключ <b>KairoBoost {tier}</b>:\n\n<code>{key}</code>\n\nСкопіюй його (натисни на ключ) і встав у програмі: Налаштування ⚙ → «Ліцензія» → «Активувати».",
    gift: "🎁 Тобі подарували ключ <b>KairoBoost {tier}</b>:\n\n<code>{key}</code>",
    noPurchases: "У тебе ще немає покупок.", yourKeys: "🔑 Твої ключі:",
    supportHint: "Напиши питання після команди, наприклад:\n<code>/paysupport не активується ключ</code>",
    supportSent: "Дякую! Повідомлення передано, відповідь прийде сюди в бот або в особисті.",
    chooseLicense: "Обери ліцензію:", chooseLang: "Обери мову:", langSet: "Мову змінено ✅",
    payFailed: "Оплату отримано, але ключ не вдалося створити автоматично. Уже передав адміністратору — він надішле ключ вручну.",
    refunded: "Зірки повернено. Шкода, що не підійшло 🙏",
    cmdStart: "Головне меню", cmdBuy: "Купити ліцензію", cmdKeys: "Мої ключі", cmdTerms: "Умови покупки",
    cmdSupport: "Підтримка", cmdLang: "Мова",
    shortDesc: "Більше FPS, менша затримка, стабільніший пінг — Windows під ігри в один клік. Ключ одразу після оплати ⭐",
    desc: "KairoBoost налаштовує Windows під ігри в один клік.\n\n🖥 Повна частота монітора (144/240 Гц замість 60)\n⚡ Менша затримка вводу: таймер 0.5 мс, пріоритет гри\n📈 Стабільніший FPS без фризів від фонових програм\n📶 Пінг без стрибків: пакети гри — першими\n🧠 Pro: порадник знаходить, що ріже FPS саме на твоєму ПК\n🎮 Fortnite, CS2, VALORANT, Apex, CoD та будь-яка гра\n\nОплата зірками Telegram — ключ і програма одразу тут. 7 днів Pro безкоштовно.",
  },
  en: {
    about: `<b>KairoBoost</b> — squeezes the most out of your PC for gaming 🎮

🖥 <b>Your monitor at full speed.</b> Windows often leaves a 144/240 Hz monitor running at 60 Hz — KairoBoost spots it and switches to the maximum refresh rate.
⚡ <b>Lower input lag.</b> A precise 0.5 ms timer, high game priority, CPU cores that never "sleep" — your click reaches the game faster.
📈 <b>Smoother FPS.</b> Fewer stutters and drops: background apps and Windows don't steal resources while you play.
📶 <b>Steadier ping.</b> Game packets go first (QoS), the network card never dozes off, Windows doesn't throttle the network.
🎯 <b>One-click BOOST.</b> Press it — the app waits for your game and turns everything on by itself.
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — or any other game.

<b>Pro</b> adds:
🧠 <b>An advisor for your PC.</b> Finds what really costs you FPS: XMP turned off (up to +15% FPS), the game running on the integrated GPU, a single RAM stick, Wi-Fi instead of a cable — and tells you what to do.
🧹 RAM cleanup when the game starts
🌐 Fastest DNS and ping test to game servers
🎮 Fortnite settings for max FPS and region ping

🔒 Safe for your account: never touches game files or memory — only Windows settings.
🪶 Uses almost no resources itself while you play.
🎁 7-day free Pro trial · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Terms of purchase</b>

• You buy a KairoBoost license for personal use. One key per user.
• The app only changes Windows settings; every change can be undone with "Revert all".
• Results depend on your PC and network; no specific FPS or ping gain is guaranteed.
• Refunds: within 14 days if the app doesn't work on your PC — write to /paysupport.
• KairoBoost is not affiliated with Epic Games, Valve, Riot Games or other game publishers.`,
    footer: "Terms: /terms · Support: /paysupport · Language: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Upgrade to Pro — {p} ⭐",
    btnAbout: "ℹ️ Features", btnKeys: "🔑 My keys", btnDownload: "📥 Download the app", btnSupport: "💬 Support",
    btnLang: "🌐 Language",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Upgrade to KairoBoost Pro",
    descStd: "Standard: one-click BOOST, full monitor refresh rate, lower input lag, Windows tweaks for any game.",
    descPro: "Pro: everything in Standard + PC advisor, RAM cleanup, fastest DNS, ping test, Fortnite settings.",
    alreadyPro: "You already have Pro 💎", upOnlyStd: "The Pro upgrade is for Standard owners.",
    alreadyHave: "You already own this license — /mykeys",
    priceChanged: "The price has changed — open /start and try again.",
    noFile: "The app will be available here very soon — please try a bit later 🙏",
    fileCaption: "Run KairoBoostPro.exe and allow administrator rights. If Windows shows \"Windows protected your PC\", click \"More info\" → \"Run anyway\".\nEnter your key in Settings ⚙ → \"License\".",
    thanks: "✅ Thanks for your purchase! Your <b>KairoBoost {tier}</b> key:\n\n<code>{key}</code>\n\nTap the key to copy it, then paste it in the app: Settings ⚙ → \"License\" → \"Activate\".",
    gift: "🎁 You've been gifted a <b>KairoBoost {tier}</b> key:\n\n<code>{key}</code>",
    noPurchases: "You don't have any purchases yet.", yourKeys: "🔑 Your keys:",
    supportHint: "Write your question after the command, for example:\n<code>/paysupport my key doesn't activate</code>",
    supportSent: "Thanks! Your message has been sent — the reply will come here or in private messages.",
    chooseLicense: "Choose a license:", chooseLang: "Choose a language:", langSet: "Language changed ✅",
    payFailed: "Payment received, but the key couldn't be created automatically. The admin has been notified and will send it manually.",
    refunded: "Your Stars have been refunded. Sorry it didn't work out 🙏",
    cmdStart: "Main menu", cmdBuy: "Buy a license", cmdKeys: "My keys", cmdTerms: "Terms of purchase",
    cmdSupport: "Support", cmdLang: "Language",
    shortDesc: "More FPS, lower input lag, steadier ping — Windows tuned for gaming in one click. Key right after payment ⭐",
    desc: "KairoBoost tunes Windows for gaming in one click.\n\n🖥 Full monitor refresh rate (144/240 Hz instead of 60)\n⚡ Lower input lag: 0.5 ms timer, game priority\n📈 Smoother FPS, no stutters from background apps\n📶 Steadier ping: game packets go first\n🧠 Pro: an advisor finds what costs you FPS on your PC\n🎮 Fortnite, CS2, VALORANT, Apex, CoD and any other game\n\nPay with Telegram Stars — your key and the app arrive right here. 7-day free Pro trial.",
  },
  de: {
    about: `<b>KairoBoost</b> — holt das Maximum aus deinem PC fürs Gaming 🎮

🖥 <b>Monitor mit voller Hz-Zahl.</b> Windows lässt einen 144/240-Hz-Monitor oft auf 60 Hz laufen — KairoBoost erkennt das und stellt die maximale Bildwiederholrate ein.
⚡ <b>Weniger Input-Lag.</b> Präziser 0,5-ms-Timer, hohe Spielpriorität, CPU-Kerne ohne „Schlafmodus“ — dein Klick kommt schneller im Spiel an.
📈 <b>Gleichmäßigere FPS.</b> Weniger Ruckler und Einbrüche: Hintergrund-Apps und Windows klauen beim Spielen keine Ressourcen.
📶 <b>Stabilerer Ping.</b> Spielpakete haben Vorrang (QoS), die Netzwerkkarte schläft nicht ein, Windows drosselt das Netzwerk nicht.
🎯 <b>BOOST mit einem Klick.</b> Drücken — die App wartet auf dein Spiel und schaltet alles selbst ein.
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — oder jedes andere Spiel.

<b>Pro</b> zusätzlich:
🧠 <b>Ein Berater für deinen PC.</b> Findet, was dich wirklich FPS kostet: XMP aus (bis zu +15% FPS), Spiel auf der integrierten Grafik, nur ein RAM-Modul, WLAN statt Kabel — und sagt dir, was zu tun ist.
🧹 RAM-Bereinigung beim Spielstart
🌐 Schnellster DNS und Ping-Test zu Spielservern
🎮 Fortnite-Einstellungen für max. FPS und Region-Ping

🔒 Sicher für deinen Account: verändert keine Spieldateien und keinen Spielspeicher — nur Windows-Einstellungen.
🪶 Braucht beim Spielen selbst fast keine Ressourcen.
🎁 7 Tage Pro gratis · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Kaufbedingungen</b>

• Du kaufst eine KairoBoost-Lizenz zur persönlichen Nutzung. Ein Schlüssel pro Nutzer.
• Die App ändert nur Windows-Einstellungen; jede Änderung lässt sich mit „Alles zurücksetzen“ rückgängig machen.
• Das Ergebnis hängt von deinem PC und Netzwerk ab; ein bestimmter FPS- oder Ping-Gewinn wird nicht garantiert.
• Rückerstattung: innerhalb von 14 Tagen, wenn die App auf deinem PC nicht funktioniert — schreib an /paysupport.
• KairoBoost ist nicht mit Epic Games, Valve, Riot Games oder anderen Spielepublishern verbunden.`,
    footer: "Bedingungen: /terms · Support: /paysupport · Sprache: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Upgrade auf Pro — {p} ⭐",
    btnAbout: "ℹ️ Funktionen", btnKeys: "🔑 Meine Schlüssel", btnDownload: "📥 App herunterladen", btnSupport: "💬 Support",
    btnLang: "🌐 Sprache",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Upgrade auf KairoBoost Pro",
    descStd: "Standard: BOOST mit einem Klick, volle Monitor-Hz, weniger Input-Lag, Windows-Tweaks für jedes Spiel.",
    descPro: "Pro: alles aus Standard + PC-Berater, RAM-Bereinigung, schnellster DNS, Ping-Test, Fortnite-Einstellungen.",
    alreadyPro: "Du hast bereits Pro 💎", upOnlyStd: "Das Pro-Upgrade ist für Standard-Besitzer.",
    alreadyHave: "Du besitzt diese Lizenz bereits — /mykeys",
    priceChanged: "Der Preis hat sich geändert — öffne /start und versuche es erneut.",
    noFile: "Die App ist hier in Kürze verfügbar — bitte versuche es etwas später 🙏",
    fileCaption: "Starte KairoBoostPro.exe und erlaube Administratorrechte. Wenn Windows „Der Computer wurde durch Windows geschützt“ anzeigt: „Weitere Informationen“ → „Trotzdem ausführen“.\nDen Schlüssel gibst du unter Einstellungen ⚙ → „Lizenz“ ein.",
    thanks: "✅ Danke für deinen Kauf! Dein <b>KairoBoost {tier}</b>-Schlüssel:\n\n<code>{key}</code>\n\nTippe auf den Schlüssel, um ihn zu kopieren, und füge ihn in der App ein: Einstellungen ⚙ → „Lizenz“ → „Aktivieren“.",
    gift: "🎁 Dir wurde ein <b>KairoBoost {tier}</b>-Schlüssel geschenkt:\n\n<code>{key}</code>",
    noPurchases: "Du hast noch keine Käufe.", yourKeys: "🔑 Deine Schlüssel:",
    supportHint: "Schreib deine Frage nach dem Befehl, zum Beispiel:\n<code>/paysupport Schlüssel lässt sich nicht aktivieren</code>",
    supportSent: "Danke! Deine Nachricht wurde weitergeleitet — die Antwort kommt hier oder per Privatnachricht.",
    chooseLicense: "Wähle eine Lizenz:", chooseLang: "Wähle eine Sprache:", langSet: "Sprache geändert ✅",
    payFailed: "Zahlung erhalten, aber der Schlüssel konnte nicht automatisch erstellt werden. Der Admin wurde informiert und schickt ihn manuell.",
    refunded: "Deine Stars wurden erstattet. Schade, dass es nicht gepasst hat 🙏",
    cmdStart: "Hauptmenü", cmdBuy: "Lizenz kaufen", cmdKeys: "Meine Schlüssel", cmdTerms: "Kaufbedingungen",
    cmdSupport: "Support", cmdLang: "Sprache",
    shortDesc: "Mehr FPS, weniger Input-Lag, stabilerer Ping — Windows fürs Gaming mit einem Klick. Schlüssel sofort ⭐",
    desc: "KairoBoost stimmt Windows mit einem Klick aufs Gaming ab.\n\n🖥 Volle Bildwiederholrate (144/240 Hz statt 60)\n⚡ Weniger Input-Lag: 0,5-ms-Timer, Spielpriorität\n📈 Gleichmäßigere FPS ohne Ruckler durch Hintergrund-Apps\n📶 Stabilerer Ping: Spielpakete zuerst\n🧠 Pro: ein Berater findet, was dich auf deinem PC FPS kostet\n🎮 Fortnite, CS2, VALORANT, Apex, CoD und jedes andere Spiel\n\nBezahlung mit Telegram Stars — Schlüssel und App kommen sofort hierher. 7 Tage Pro gratis.",
  },
  ru: {
    about: `<b>KairoBoost</b> — выжимает из твоего ПК максимум для игр 🎮

🖥 <b>Монитор на полную.</b> Windows часто держит 144/240 Гц монитор на 60 Гц — KairoBoost это замечает и включает максимальную частоту.
⚡ <b>Меньше задержка ввода.</b> Точный таймер 0.5 мс, высокий приоритет игры, ядра процессора без «сна» — клик быстрее доходит до игры.
📈 <b>Стабильнее FPS.</b> Меньше фризов и просадок: фоновые программы и Windows не забирают ресурсы во время игры.
📶 <b>Пинг без скачков.</b> Пакеты игры идут первыми (QoS), сетевая карта не засыпает, Windows не тормозит сеть.
🎯 <b>БУСТ в один клик.</b> Нажал — программа дождётся игры и включит всё сама.
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — или любая своя игра.

<b>Pro</b> — ещё и:
🧠 <b>Помощник под твой ПК.</b> Находит, что реально режет FPS: выключенный XMP (до +15% FPS), игра на встроенной видеокарте, одна планка памяти, Wi-Fi вместо кабеля — и объясняет, что сделать.
🧹 Очистка ОЗУ при запуске игры
🌐 Самый быстрый DNS и тест пинга до серверов
🎮 Настройки Fortnite для макс. FPS и пинг до регионов

🔒 Безопасно для аккаунта: не трогает файлы и память игры — только настройки Windows.
🪶 Во время игры сама почти не потребляет ресурсов.
🎁 7 дней Pro бесплатно · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Условия покупки</b>

• Ты покупаешь лицензию KairoBoost для личного использования. Один ключ — для одного пользователя.
• Программа меняет только настройки Windows; все изменения можно откатить кнопкой «Откатить всё».
• Результат зависит от твоего ПК и сети; конкретный прирост FPS или пинга не гарантируется.
• Возврат: в течение 14 дней, если программа не работает на твоём ПК — напиши в /paysupport.
• KairoBoost не связан с Epic Games, Valve, Riot Games и другими издателями игр.`,
    footer: "Условия: /terms · Поддержка: /paysupport · Язык: /language",
    btnStd: "🛒 Standard — {p} ⭐",
    btnPro: "💎 Pro — {p} ⭐",
    btnUp: "💎 Обновить до Pro — {p} ⭐",
    btnAbout: "ℹ️ Что умеет",
    btnKeys: "🔑 Мои ключи",
    btnDownload: "📥 Скачать программу",
    btnSupport: "💬 Поддержка",
    btnLang: "🌐 Язык",
    titleStd: "KairoBoost Standard",
    titlePro: "KairoBoost Pro",
    titleUp: "Обновление до KairoBoost Pro",
    descStd: "Standard: БУСТ в один клик, полная частота монитора, меньше задержка ввода, твики Windows для любой игры.",
    descPro: "Pro: всё из Standard + помощник под твой ПК, очистка ОЗУ, самый быстрый DNS, тест пинга, настройки Fortnite.",
    alreadyPro: "У тебя уже есть Pro 💎",
    upOnlyStd: "Обновление до Pro — для владельцев Standard.",
    alreadyHave: "У тебя уже есть эта лицензия — /mykeys",
    priceChanged: "Цена изменилась — открой меню /start и попробуй ещё раз.",
    noFile: "Программа вот-вот появится здесь — попробуй чуть позже 🙏",
    fileCaption: "Запусти KairoBoostPro.exe и разреши права администратора. Если Windows покажет «Windows защитила ваш компьютер» — «Подробнее» → «Выполнить в любом случае».\nКлюч вводится в Настройки ⚙ → «Лицензия».",
    thanks: "✅ Спасибо за покупку! Твой ключ <b>KairoBoost {tier}</b>:\n\n<code>{key}</code>\n\nСкопируй его (нажми на ключ) и вставь в программе: Настройки ⚙ → «Лицензия» → «Активировать».",
    gift: "🎁 Тебе подарили ключ <b>KairoBoost {tier}</b>:\n\n<code>{key}</code>",
    noPurchases: "У тебя ещё нет покупок.",
    yourKeys: "🔑 Твои ключи:",
    supportHint: "Напиши вопрос после команды, например:\n<code>/paysupport не активируется ключ</code>",
    supportSent: "Спасибо! Сообщение передано, ответ придёт сюда в бот или в личные сообщения.",
    chooseLicense: "Выбери лицензию:",
    chooseLang: "Выбери язык:",
    langSet: "Язык изменён ✅",
    payFailed: "Оплата получена, но ключ не удалось создать автоматически. Уже передал администратору — он пришлёт ключ вручную.",
    refunded: "Звёзды возвращены. Жаль, что не подошло 🙏",
    cmdStart: "Главное меню",
    cmdBuy: "Купить лицензию",
    cmdKeys: "Мои ключи",
    cmdTerms: "Условия покупки",
    cmdSupport: "Поддержка",
    cmdLang: "Язык",
    shortDesc: "Больше FPS, меньше задержка, стабильнее пинг — Windows под игры в один клик. Ключ сразу после оплаты ⭐",
    desc: "KairoBoost настраивает Windows под игры в один клик.\n\n🖥 Полная частота монитора (144/240 Гц вместо 60)\n⚡ Меньше задержка ввода: таймер 0.5 мс, приоритет игры\n📈 Стабильнее FPS без фризов от фоновых программ\n📶 Пинг без скачков: пакеты игры — первыми\n🧠 Pro: помощник находит, что режет FPS именно на твоём ПК\n🎮 Fortnite, CS2, VALORANT, Apex, CoD и любая игра\n\nОплата звёздами Telegram — ключ и программа сразу здесь. 7 дней Pro бесплатно.",
  },};

function tr(lang, key, vars = {}) {
  let s = (T[lang] && T[lang][key]) || T.en[key] || key;
  for (const [k, v] of Object.entries(vars)) s = s.replaceAll(`{${k}}`, String(v));
  return s;
}

// Мова користувача: вибрана вручну (/language) або з налаштувань Telegram
async function userLang(env, from) {
  const saved = await env.DB.get(`lang:${from.id}`);
  if (saved && T[saved]) return saved;
  const code = (from.language_code || "").slice(0, 2);
  if (code === "uk") return "uk";
  if (code === "ru" || code === "be" || code === "kk") return "ru";
  if (code === "de") return "de";
  return "en";
}

async function hasFile(env) {
  return !!(await env.DB.get("file"));
}

async function mainKeyboard(env, tier, lang) {
  const p = prices(env);
  const rows = [];
  if (tier < TIER.std) rows.push([{ text: tr(lang, "btnStd", { p: p.std }), callback_data: "buy:std" }]);
  if (tier >= TIER.std && tier < TIER.pro) rows.push([{ text: tr(lang, "btnUp", { p: p.up }), callback_data: "buy:up" }]);
  if (tier < TIER.std) rows.push([{ text: tr(lang, "btnPro", { p: p.pro }), callback_data: "buy:pro" }]);
  rows.push([{ text: tr(lang, "btnAbout"), callback_data: "about" }, { text: tr(lang, "btnKeys"), callback_data: "mykeys" }]);
  const row = [];
  if (await hasFile(env)) row.push({ text: tr(lang, "btnDownload"), callback_data: "download" });
  row.push({ text: tr(lang, "btnSupport"), callback_data: "support" });
  rows.push(row);
  rows.push([{ text: tr(lang, "btnLang"), callback_data: "lang" }]);
  return { inline_keyboard: rows };
}

function langKeyboard() {
  const btns = Object.entries(LANGS).map(([code, name]) => ({ text: name, callback_data: `setlang:${code}` }));
  const rows = [];
  for (let i = 0; i < btns.length; i += 2) rows.push(btns.slice(i, i + 2));
  return { inline_keyboard: rows };
}

// ---------------------------------------------------------------------------
// Дії
// ---------------------------------------------------------------------------

async function sendInvoice(env, chatId, uid, kind, lang) {
  const p = prices(env);
  const tier = await bestTier(env, uid);
  if (kind === "up" && tier !== TIER.std) return send(env, chatId, tr(lang, tier >= TIER.pro ? "alreadyPro" : "upOnlyStd"));
  if (kind !== "up" && tier >= TIER[kind]) return send(env, chatId, tr(lang, "alreadyHave"));
  const title = tr(lang, kind === "std" ? "titleStd" : kind === "pro" ? "titlePro" : "titleUp");
  return tg(env, "sendInvoice", {
    chat_id: chatId,
    title,
    description: tr(lang, kind === "std" ? "descStd" : "descPro"),
    payload: kind,
    currency: "XTR",
    prices: [{ label: title, amount: p[kind] }],
  });
}

async function sendProgram(env, chatId, lang) {
  const f = await getJson(env, "file", null);
  if (!f) return send(env, chatId, tr(lang, "noFile"));
  return tg(env, "sendDocument", { chat_id: chatId, document: f.file_id, caption: tr(lang, "fileCaption") });
}

async function deliver(env, chatId, uid, tier, kind, stars, charge, lang) {
  const { key, serial } = await makeLicenseKey(env, tier);
  await addPurchase(env, uid, { tier, kind, key, serial, stars, charge, date: new Date().toISOString() });
  await send(env, chatId, tr(lang, "thanks", { tier: TIER_NAME[tier], key }));
  await sendProgram(env, chatId, lang);
  if (env.ADMIN_ID && String(uid) !== String(env.ADMIN_ID))
    await send(env, env.ADMIN_ID, `💰 Продаж: ${TIER_NAME[tier]} (${kind}), ${stars} ⭐, користувач ${uid}, мова ${lang}`);
}

async function myKeys(env, chatId, uid, lang) {
  const list = (await userPurchases(env, uid)).filter((p) => !p.refunded);
  if (!list.length) return send(env, chatId, tr(lang, "noPurchases"), { reply_markup: await mainKeyboard(env, 0, lang) });
  const lines = list.map((p) => `<b>${TIER_NAME[p.tier]}</b> (${p.date.slice(0, 10)}):\n<code>${p.key}</code>`);
  return send(env, chatId, tr(lang, "yourKeys") + "\n\n" + lines.join("\n\n"));
}

async function mainMenu(env, chatId, uid, lang) {
  return send(env, chatId, tr(lang, "about") + "\n\n" + tr(lang, "footer"), {
    reply_markup: await mainKeyboard(env, await bestTier(env, uid), lang),
  });
}

// ---------------------------------------------------------------------------
// Команди адміністратора (українською)
// ---------------------------------------------------------------------------

function sourcesText(ss) {
  const rows = Object.entries(ss).sort((a, b) => b[1].stars - a[1].stars);
  if (!rows.length) return "";
  return "\n\n📈 Джерела (люди → продажі, зірки):\n" + rows.map(([k, v]) => `${k}: ${v.users} → ${v.sales}, ${v.stars} ⭐`).join("\n");
}

async function adminCommand(env, msg, text) {
  const chatId = msg.chat.id;
  const [cmd, a1, a2] = text.split(/\s+/);
  if (cmd === "/stats") {
    const st = await getJson(env, "stats", {});
    return send(
      env,
      chatId,
      `📊 Standard: ${st.std || 0}\nPro: ${st.pro || 0}\nОновлень: ${st.up || 0}\nПодарунків: ${st.gift || 0}\n` +
        `Повернень: ${st.refunds || 0}\nЗірок: ${st.stars || 0} ⭐\nФайл програми: ${(await hasFile(env)) ? "є ✅" : "немає — надішли exe з підписом /setfile"}` +
        sourcesText(await getJson(env, "sources", {})),
    );
  }
  if (cmd === "/give" && a1 && TIER[a2]) {
    const { key } = await makeLicenseKey(env, TIER[a2]);
    await addPurchase(env, a1, { tier: TIER[a2], kind: "gift", key, stars: 0, date: new Date().toISOString() });
    const lang = (await env.DB.get(`lang:${a1}`)) || "uk";
    await send(env, a1, tr(lang, "gift", { tier: TIER_NAME[TIER[a2]], key }));
    await sendProgram(env, a1, lang);
    return send(env, chatId, `Видано ${TIER_NAME[TIER[a2]]} користувачу ${a1}:\n<code>${key}</code>`);
  }
  if (cmd === "/refund" && a1) {
    const rec = await getJson(env, `charge:${a1}`, null);
    if (!rec) return send(env, chatId, "Платіж не знайдено.");
    const r = await tg(env, "refundStarPayment", { user_id: Number(rec.uid), telegram_payment_charge_id: a1 });
    if (!r.ok) return send(env, chatId, "Telegram відмовив у поверненні: " + (r.description || "?"));
    const list = await userPurchases(env, rec.uid);
    for (const p of list) if (p.charge === a1) p.refunded = true;
    await putJson(env, `user:${rec.uid}`, list);
    const st = await getJson(env, "stats", {});
    st.refunds = (st.refunds || 0) + 1;
    await putJson(env, "stats", st);
    const lang = (await env.DB.get(`lang:${rec.uid}`)) || "uk";
    await send(env, rec.uid, tr(lang, "refunded"));
    return send(env, chatId, "Повернення виконано.");
  }
  if (cmd === "/admin")
    return send(
      env,
      chatId,
      "Команди адміністратора:\n/stats — статистика\n/give ID std|pro — подарувати ключ\n/refund ID_ПЛАТЕЖУ — повернути зірки\n" +
        "Надішли файл KairoBoostPro.exe з підписом /setfile — і бот видаватиме його покупцям.",
    );
  return null;
}

// ---------------------------------------------------------------------------
// Обробка оновлень
// ---------------------------------------------------------------------------

export async function handleUpdate(env, u) {
  // Перевірка перед оплатою: ціна і товар ще актуальні
  if (u.pre_checkout_query) {
    const q = u.pre_checkout_query;
    const lang = await userLang(env, q.from);
    const p = prices(env);
    const kind = q.invoice_payload;
    let ok = kind in p && q.currency === "XTR" && q.total_amount === p[kind];
    let error = tr(lang, "priceChanged");
    if (ok) {
      const tier = await bestTier(env, q.from.id);
      if (kind === "up" && tier !== TIER.std) ok = false;
      if (kind !== "up" && tier >= TIER[kind]) ok = false;
      if (!ok) error = tr(lang, "alreadyHave");
    }
    return tg(env, "answerPreCheckoutQuery", ok ? { pre_checkout_query_id: q.id, ok: true }
                                                : { pre_checkout_query_id: q.id, ok: false, error_message: error });
  }

  if (u.callback_query) {
    const c = u.callback_query;
    const chatId = c.message.chat.id;
    await tg(env, "answerCallbackQuery", { callback_query_id: c.id });
    if (c.data.startsWith("setlang:")) {
      const code = c.data.slice(8);
      if (T[code]) await env.DB.put(`lang:${c.from.id}`, code);
      await send(env, chatId, tr(code, "langSet"));
      return mainMenu(env, chatId, c.from.id, T[code] ? code : await userLang(env, c.from));
    }
    const lang = await userLang(env, c.from);
    if (c.data.startsWith("buy:")) return sendInvoice(env, chatId, c.from.id, c.data.slice(4), lang);
    if (c.data === "about") return mainMenu(env, chatId, c.from.id, lang);
    if (c.data === "mykeys") return myKeys(env, chatId, c.from.id, lang);
    if (c.data === "download") return sendProgram(env, chatId, lang);
    if (c.data === "support") return send(env, chatId, tr(lang, "supportHint"));
    if (c.data === "lang") return send(env, chatId, tr(lang, "chooseLang"), { reply_markup: langKeyboard() });
    return null;
  }

  const msg = u.message;
  if (!msg) return null;
  const chatId = msg.chat.id;
  const uid = msg.from.id;
  const lang = await userLang(env, msg.from);
  const isAdmin = env.ADMIN_ID && String(uid) === String(env.ADMIN_ID);

  // Успішна оплата — видаємо ключ (повторне повідомлення про той самий платіж ігноруємо)
  if (msg.successful_payment) {
    const sp = msg.successful_payment;
    const charge = sp.telegram_payment_charge_id;
    if (await env.DB.get(`charge:${charge}`)) return null;
    const kind = sp.invoice_payload;
    const tier = kind === "std" ? TIER.std : TIER.pro;
    try {
      return await deliver(env, chatId, uid, tier, kind, sp.total_amount, charge, lang);
    } catch (e) {
      await send(env, chatId, tr(lang, "payFailed"));
      if (env.ADMIN_ID)
        await send(env, env.ADMIN_ID, `⚠️ Помилка видачі ключа: користувач ${uid}, ${kind}, платіж ${charge}: ${e}`);
      return null;
    }
  }

  // Адміністратор надсилає exe з підписом /setfile
  if (isAdmin && msg.document && (msg.caption || "").trim().startsWith("/setfile")) {
    await putJson(env, "file", { file_id: msg.document.file_id, name: msg.document.file_name, date: new Date().toISOString() });
    return send(env, chatId, `✅ Файл «${msg.document.file_name}» тепер видається покупцям.`);
  }
  if (isAdmin && msg.document)
    return send(env, chatId, "Щоб бот видавав цей файл покупцям, надішли його ще раз із підписом /setfile.");

  const text = (msg.text || "").trim();
  if (isAdmin && text.startsWith("/")) {
    const r = await adminCommand(env, msg, text);
    if (r) return r;
  }

  if (text.startsWith("/paysupport")) {
    const question = text.replace("/paysupport", "").trim();
    if (!question) return send(env, chatId, tr(lang, "supportHint"));
    if (env.ADMIN_ID) {
      const name = [msg.from.first_name, msg.from.last_name].filter(Boolean).join(" ");
      await send(env, env.ADMIN_ID, `💬 Підтримка від ${name} (@${msg.from.username || "—"}, ID ${uid}, мова ${lang}):\n${question}`);
    }
    return send(env, chatId, tr(lang, "supportSent"));
  }
  if (text.startsWith("/language") || text.startsWith("/lang")) return send(env, chatId, tr(lang, "chooseLang"), { reply_markup: langKeyboard() });
  if (text.startsWith("/terms")) return send(env, chatId, tr(lang, "terms"));
  if (text.startsWith("/mykeys")) return myKeys(env, chatId, uid, lang);
  if (text.startsWith("/buy"))
    return send(env, chatId, tr(lang, "chooseLicense"), { reply_markup: await mainKeyboard(env, await bestTier(env, uid), lang) });

  // /start і все інше — головне меню
  if (text.startsWith("/start")) await trackSource(env, uid, text);
  return mainMenu(env, chatId, uid, lang);
}

// ---------------------------------------------------------------------------
// Точка входу Worker
// ---------------------------------------------------------------------------

async function setupBot(env, origin) {
  const hook = await tg(env, "setWebhook", {
    url: `${origin}/webhook`,
    secret_token: (env.WEBHOOK_SECRET || "").trim(),
    allowed_updates: ["message", "callback_query", "pre_checkout_query"],
    drop_pending_updates: true,
  });
  // Команди й опис бота — для кожної мови окремо (без мови — англійська)
  for (const lang of ["", "uk", "en", "de", "ru"]) {
    const l = lang || "en";
    const extra = lang ? { language_code: lang } : {};
    await tg(env, "setMyCommands", {
      commands: [
        { command: "start", description: tr(l, "cmdStart") },
        { command: "buy", description: tr(l, "cmdBuy") },
        { command: "mykeys", description: tr(l, "cmdKeys") },
        { command: "terms", description: tr(l, "cmdTerms") },
        { command: "paysupport", description: tr(l, "cmdSupport") },
        { command: "language", description: tr(l, "cmdLang") },
      ],
      ...extra,
    });
    await tg(env, "setMyShortDescription", { short_description: tr(l, "shortDesc"), ...extra });
    await tg(env, "setMyDescription", { description: tr(l, "desc"), ...extra });
  }
  return hook;
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);

    // Одноразове налаштування: https://<worker>.workers.dev/setup?key=WEBHOOK_SECRET
    if (url.pathname === "/setup") {
      if (url.searchParams.get("key") !== (env.WEBHOOK_SECRET || "").trim()) return new Response("Forbidden", { status: 403 });
      const hook = await setupBot(env, url.origin);
      return new Response(hook.ok ? "Готово: бот підключено ✅" : "Помилка: " + JSON.stringify(hook), {
        headers: { "content-type": "text/plain; charset=utf-8" },
      });
    }

    if (url.pathname === "/webhook" && request.method === "POST") {
      // Приймаємо оновлення лише від Telegram (секрет у заголовку)
      if (request.headers.get("X-Telegram-Bot-Api-Secret-Token") !== (env.WEBHOOK_SECRET || "").trim())
        return new Response("Forbidden", { status: 403 });
      const update = await request.json();
      try {
        await handleUpdate(env, update);
      } catch (e) {
        console.log("update error", e && e.stack);
      }
      return new Response("ok"); // завжди 200, щоб Telegram не надсилав оновлення повторно
    }

    return new Response("KairoBoost bot", { status: 200 });
  },
};
