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
}

// ---------------------------------------------------------------------------
// Тексти (українська, англійська, німецька)
// ---------------------------------------------------------------------------

const LANGS = { uk: "🇺🇦 Українська", en: "🇬🇧 English", de: "🇩🇪 Deutsch" };

const T = {
  uk: {
    about: `<b>KairoBoost</b> — оптимізатор Windows для ігор 🎮

Чесно: менша затримка вводу, стабільніший FPS і пріоритет для гри — без «чарівних -50 пінгу».

<b>Standard</b>
• БУСТ одним кліком: Timer Resolution, пріоритет гри, режим гри
• Вибір гри: Fortnite, CS2, VALORANT, LoL, Apex, CoD, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals та будь-яка своя
• 25+ твіків Windows з відкатом одним кліком
• Теми, автозапуск, трей

<b>Pro</b> — усе зі Standard, а також
• Порадник: аналізує твій ПК і пояснює, що вмикати
• Очистка ОЗУ (автоматично при старті гри)
• Вибір найшвидшого DNS, тест мережі
• Налаштування Fortnite (FPS, графіка) і пінг до регіонів

Перші 7 днів після встановлення — пробний Pro безкоштовно.
Windows 10/11 · не чіпає файли й пам'ять гри.`,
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
    descStd: "Ліцензія Standard: БУСТ, вибір гри, усі твіки Windows.",
    descPro: "Ліцензія Pro: усе зі Standard + порадник, очистка ОЗУ, DNS, тест мережі, налаштування Fortnite.",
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
    shortDesc: "KairoBoost — оптимізатор Windows для ігор. Ключ одразу після оплати ⭐",
    desc: "Менша затримка вводу, стабільніший FPS і пріоритет для гри. Оплата зірками Telegram, ключ і програма — одразу в чат.",
  },
  en: {
    about: `<b>KairoBoost</b> — a Windows optimizer for games 🎮

Honest results: lower input lag, steadier FPS and priority for your game — no "magic -50 ping".

<b>Standard</b>
• One-click BOOST: Timer Resolution, game priority, game mode
• Pick your game: Fortnite, CS2, VALORANT, LoL, Apex, CoD, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals or any other
• 25+ Windows tweaks, each undone with one click
• Themes, start with Windows, tray

<b>Pro</b> — everything in Standard, plus
• Advisor: analyzes your PC and explains what to enable
• RAM cleaner (automatic on game start)
• Fastest DNS picker, network test
• Fortnite settings (FPS, graphics) and region ping

7-day free Pro trial after installing.
Windows 10/11 · never touches game files or memory.
App language: Ukrainian for now — English and German are coming in an update.`,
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
    descStd: "Standard license: BOOST, game picker, all Windows tweaks.",
    descPro: "Pro license: everything in Standard + advisor, RAM cleaner, DNS, network test, Fortnite settings.",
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
    shortDesc: "Windows optimizer for gamers: lower input lag, steadier FPS. Pay with Stars ⭐ and get your key instantly.",
    desc: "KairoBoost — an honest Windows optimizer for games.\n\n⚡ One-click BOOST: Timer Resolution, game priority, game mode\n🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL and more\n🛠 25+ Windows tweaks — undo any of them in one click\n💎 Pro: PC advisor, RAM cleaner, fastest DNS, network test\n\nPay with Telegram Stars — your license key and the app arrive right here. 7-day free Pro trial.\nNo fake \"-50 ping\" promises. Never touches game files or memory.",
  },
  de: {
    about: `<b>KairoBoost</b> — ein Windows-Optimierer für Spiele 🎮

Ehrlich: weniger Input-Lag, stabilere FPS und Priorität für dein Spiel — ohne „magische -50 Ping“.

<b>Standard</b>
• BOOST mit einem Klick: Timer Resolution, Spielpriorität, Spielmodus
• Spielauswahl: Fortnite, CS2, VALORANT, LoL, Apex, CoD, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals oder ein beliebiges eigenes
• 25+ Windows-Tweaks, jeder mit einem Klick rückgängig zu machen
• Designs, Autostart, Infobereich

<b>Pro</b> — alles aus Standard, dazu
• Berater: analysiert deinen PC und erklärt, was du aktivieren solltest
• RAM-Bereinigung (automatisch beim Spielstart)
• Schnellsten DNS wählen, Netzwerktest
• Fortnite-Einstellungen (FPS, Grafik) und Region-Ping

7 Tage Pro kostenlos testen nach der Installation.
Windows 10/11 · verändert keine Spieldateien und keinen Spielspeicher.
Sprache der App: vorerst Ukrainisch — Englisch und Deutsch kommen mit einem Update.`,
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
    descStd: "Standard-Lizenz: BOOST, Spielauswahl, alle Windows-Tweaks.",
    descPro: "Pro-Lizenz: alles aus Standard + Berater, RAM-Bereinigung, DNS, Netzwerktest, Fortnite-Einstellungen.",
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
    shortDesc: "KairoBoost — Windows-Optimierer für Spiele. Schlüssel sofort nach der Zahlung ⭐",
    desc: "Weniger Input-Lag, stabilere FPS und Priorität für dein Spiel. Bezahlung mit Telegram Stars — Schlüssel und App kommen sofort in den Chat.",
  },
};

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
  if (code === "uk" || code === "ru" || code === "be") return "uk";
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
  return { inline_keyboard: [Object.entries(LANGS).map(([code, name]) => ({ text: name, callback_data: `setlang:${code}` }))] };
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

async function adminCommand(env, msg, text) {
  const chatId = msg.chat.id;
  const [cmd, a1, a2] = text.split(/\s+/);
  if (cmd === "/stats") {
    const st = await getJson(env, "stats", {});
    return send(
      env,
      chatId,
      `📊 Standard: ${st.std || 0}\nPro: ${st.pro || 0}\nОновлень: ${st.up || 0}\nПодарунків: ${st.gift || 0}\n` +
        `Повернень: ${st.refunds || 0}\nЗірок: ${st.stars || 0} ⭐\nФайл програми: ${(await hasFile(env)) ? "є ✅" : "немає — надішли exe з підписом /setfile"}`,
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
  for (const lang of ["", "uk", "en", "de"]) {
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
