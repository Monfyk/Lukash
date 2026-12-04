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

import { APP_HTML, BANNER_B64 } from "./webapp.js";
import { SITE_IMG, SITE_TEXT, siteHtml } from "./site.js";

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

// Ціни для конкретного користувача: запрошений другом без покупок отримує знижку
const REF_DISCOUNT = 0.2;
const REF_GOAL = 3; // скільки друзів мають купити для нагороди

async function userPrices(env, uid) {
  const p = prices(env);
  if (!(await env.DB.get(`ref:${uid}`)) || (await userPurchases(env, uid)).length) return { ...p, ref: false };
  const d = (x) => Math.max(1, Math.round(x * (1 - REF_DISCOUNT)));
  return { std: d(p.std), pro: d(p.pro), up: p.up, ref: true, base: p };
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

// Перший /start з міткою джерела: запам'ятовуємо, звідки прийшла людина.
// Мітка ref_<ID> — запрошення від друга (знижка на першу покупку). Повертає true, якщо щойно запрошено.
async function trackSource(env, uid, text) {
  const m = text.match(/^\/start\s+([A-Za-z0-9_-]{1,32})$/);
  if (!m) return false;
  let invited = false;
  const ref = m[1].match(/^ref_(\d{1,15})$/);
  if (ref && ref[1] !== String(uid) && !(await env.DB.get(`ref:${uid}`)) && !(await userPurchases(env, uid)).length) {
    await env.DB.put(`ref:${uid}`, ref[1]);
    invited = true;
  }
  const tag = ref ? "ref" : m[1];
  if (await env.DB.get(`src:${uid}`)) return invited;
  m[1] = tag;
  await env.DB.put(`src:${uid}`, m[1]);
  const ss = await getJson(env, "sources", {});
  const e = (ss[m[1]] = ss[m[1]] || { users: 0, sales: 0, stars: 0 });
  e.users += 1;
  await putJson(env, "sources", ss);
  return invited;
}

// ---------------------------------------------------------------------------
// Реферальна програма: друг купив -> лічильник; кожні REF_GOAL друзів -> Pro або +1 ПК
// ---------------------------------------------------------------------------

async function refInfo(env, uid) {
  const r = await getJson(env, `refs:${uid}`, { friends: [], rewards: 0 });
  const n = r.friends.length;
  return { n, left: REF_GOAL - (n % REF_GOAL), rewards: r.rewards };
}

async function botUsername(env) {
  let name = await env.DB.get("botname");
  if (!name) {
    const me = await tg(env, "getMe", {});
    name = me.ok ? me.result.username : "";
    if (name) await env.DB.put("botname", name);
  }
  return name;
}

async function inviteLink(env, uid) {
  const name = await botUsername(env);
  return name ? `https://t.me/${name}?start=ref_${uid}` : "";
}

const shareUrl = (link, text) => `https://t.me/share/url?url=${encodeURIComponent(link)}&text=${encodeURIComponent(text)}`;

async function onFriendPurchase(env, friendUid) {
  const refUid = await env.DB.get(`ref:${friendUid}`);
  if (!refUid) return;
  const rec = await getJson(env, `refs:${refUid}`, { friends: [], rewards: 0 });
  if (rec.friends.includes(friendUid)) return;
  rec.friends.push(friendUid);
  const reward = rec.friends.length % REF_GOAL === 0;
  if (reward) rec.rewards += 1;
  await putJson(env, `refs:${refUid}`, rec);
  const lang = (await env.DB.get(`lang:${refUid}`)) || "uk";
  const n = rec.friends.length;
  if (!reward) return send(env, refUid, tr(lang, "refFriendBought", { n, left: REF_GOAL - (n % REF_GOAL) }));
  const tier = await bestTier(env, refUid);
  const proKey = (await userPurchases(env, refUid)).find((p) => !p.refunded && p.tier === TIER.pro);
  if (tier < TIER.pro || !proKey) {
    const { key, serial } = await makeLicenseKey(env, TIER.pro);
    await addPurchase(env, refUid, { tier: TIER.pro, kind: "ref", key, serial, stars: 0, date: new Date().toISOString() });
    await send(env, refUid, tr(lang, "refRewardPro", { key }));
  } else {
    const lk = await parseLicenseKey(env, proKey.key);
    const id = `act:${lk.serial}`;
    const act = await getJson(env, id, { tier: TIER.pro, pcs: [], revoked: false });
    act.bonus = (act.bonus || 0) + 1;
    await putJson(env, id, act);
    await send(env, refUid, tr(lang, "refRewardPc", { n: lk.serial }));
  }
  if (env.ADMIN_ID) await send(env, env.ADMIN_ID, `🎁 Нагорода за друзів: користувач ${refUid} (${n} друзів купили)`);
}

// ---------------------------------------------------------------------------
// Активації: Standard — 1 ПК, Pro — 2 ПК на один ключ
// ---------------------------------------------------------------------------

export const PC_LIMIT = { 1: 1, 2: 2 };
let cachedVerifyKey = null;

// Публічний ключ отримуємо з секретного (окремо зберігати не треба)
async function verifyKey(env) {
  if (cachedVerifyKey) return cachedVerifyKey;
  const b64 = env.SIGNING_KEY.replace(/-----[^-]+-----/g, "").replace(/\s+/g, "");
  const der = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
  const priv = await crypto.subtle.importKey("pkcs8", der, { name: "ECDSA", namedCurve: "P-256" }, true, ["sign"]);
  const { kty, crv, x, y } = await crypto.subtle.exportKey("jwk", priv);
  cachedVerifyKey = await crypto.subtle.importKey("jwk", { kty, crv, x, y }, { name: "ECDSA", namedCurve: "P-256" }, false, ["verify"]);
  return cachedVerifyKey;
}

// Ключ -> { tier, serial } або null (так само, як src/license.cpp)
export async function parseLicenseKey(env, text) {
  const vals = [];
  for (let c of String(text || "").toUpperCase()) {
    if ("- \t\r\n".includes(c)) continue;
    if (c === "O") c = "0";
    if (c === "I" || c === "L") c = "1";
    const v = ALPHABET.indexOf(c);
    if (v < 0) return null;
    vals.push(v);
  }
  if (vals.length !== Math.ceil((70 * 8) / 5)) return null;
  const raw = new Uint8Array(70);
  let bit = 0;
  for (const v of vals)
    for (let b = 4; b >= 0; --b, ++bit) if (bit < 560 && (v >> b) & 1) raw[bit >> 3] |= 0x80 >> (bit & 7);
  const payload = raw.slice(0, 6);
  if (payload[0] !== 1 || !PC_LIMIT[payload[1]]) return null;
  const prefix = new TextEncoder().encode(MSG_PREFIX);
  const msg = new Uint8Array(prefix.length + 6);
  msg.set(prefix);
  msg.set(payload, prefix.length);
  const ok = await crypto.subtle.verify({ name: "ECDSA", hash: "SHA-256" }, await verifyKey(env), raw.slice(6), msg);
  if (!ok) return null;
  return { tier: payload[1], serial: new DataView(payload.buffer).getUint32(2, true) };
}

// Запит програми: { action: "activate" | "release", key, hwid }
async function licenseApi(env, body) {
  const lk = await parseLicenseKey(env, body.key);
  if (!lk) return { ok: false, code: "invalid" };
  const hwid = String(body.hwid || "");
  if (!/^[0-9a-f]{32}$/.test(hwid)) return { ok: false, code: "bad_request" };
  const id = `act:${lk.serial}`;
  const rec = await getJson(env, id, { tier: lk.tier, pcs: [], revoked: false });
  if (body.action === "release") {
    rec.pcs = rec.pcs.filter((p) => p.h !== hwid);
    await putJson(env, id, rec);
    return { ok: true };
  }
  if (rec.revoked) return { ok: false, code: "revoked" };
  const limit = PC_LIMIT[lk.tier] + (rec.bonus || 0);
  const now = new Date().toISOString();
  const pc = rec.pcs.find((p) => p.h === hwid);
  if (pc) pc.seen = now;
  else if (rec.pcs.length < limit) rec.pcs.push({ h: hwid, first: now, seen: now });
  else return { ok: false, code: "limit", limit };
  await putJson(env, id, rec);
  return { ok: true, tier: lk.tier, limit };
}

// Адмін: ключ або номер (#12345) -> номер
async function serialFromArg(env, arg) {
  if (/^#?\d+$/.test(arg || "")) return Number(String(arg).replace("#", ""));
  const lk = await parseLicenseKey(env, arg);
  return lk ? lk.serial : null;
}

// ---------------------------------------------------------------------------
// Тексти (українська, англійська, німецька, російська)
// ---------------------------------------------------------------------------

const LANGS = { uk: "🇺🇦 Українська", en: "🇬🇧 English", de: "🇩🇪 Deutsch", ru: "🇷🇺 Русский" };

export const T = {
  uk: {
    about: `<b>KairoBoost</b> — вичавлює з твого ПК максимум для ігор 🎮

📈 <b>Стабільніший FPS</b> — менше фризів і просідань
⚡ <b>Менша затримка вводу</b> — гра швидше реагує на мишу й клавіатуру
📶 <b>Пінг без стрибків</b>
🎯 <b>БУСТ в один клік</b> — натиснув, і програма все зробить сама, щойно запуститься гра
🧹 <b>Закриває зайве на час гри</b> — браузер, торенти, синхронізацію
📊 <b>Тест FPS «до/після»</b> — сам побачиш різницю на своєму ПК
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — або будь-яка своя гра

<b>Pro</b> — ще й:
🧠 <b>Порадник під твій ПК</b> — знаходить, що саме гальмує твій комп'ютер, і пояснює, як це виправити
🧹 Очистка пам'яті перед грою
🌐 Найшвидший DNS і перевірка пінгу до серверів
🎮 Найкращі налаштування Fortnite в один клік

🔒 Безпечно для акаунта: не чіпає файли гри
🪶 Сама майже не навантажує ПК
🎁 7 днів Pro безкоштовно · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Умови покупки</b>

• Ти купуєш ліцензію KairoBoost для особистого використання. Standard працює на 1 ПК, Pro — на 2 ПК. Щоб перенести ключ на інший ПК, натисни на старому «Деактивувати на цьому ПК» або напиши в /paysupport.
• Програма змінює лише налаштування Windows; усі зміни можна відкотити кнопкою «Відкотити все».
• Результат залежить від твого ПК і мережі; конкретний приріст FPS чи пінгу не гарантується.
• Повернення: протягом 14 днів, якщо програма не працює на твоєму ПК — напиши в /paysupport.
• KairoBoost не пов'язаний з Epic Games, Valve, Riot Games та іншими видавцями ігор.`,
    footer: "Умови: /terms · Підтримка: /paysupport · Мова: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Оновити до Pro — {p} ⭐",
    btnAbout: "ℹ️ Що вміє", btnKeys: "🔑 Мої ключі", btnDownload: "📥 Завантажити програму", btnSupport: "💬 Підтримка",
    btnLang: "🌐 Мова",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Оновлення до KairoBoost Pro",
    descStd: "Standard: БУСТ в один клік, менша затримка вводу, твіки Windows для будь-якої гри.",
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
    desc: "KairoBoost налаштовує Windows під ігри в один клік.\n\n📈 Стабільніший FPS, менше фризів\n⚡ Менша затримка вводу\n📶 Пінг без стрибків\n🧠 Pro: порадник знаходить, що гальмує саме твій ПК\n🎮 Fortnite, CS2, VALORANT, Apex, CoD та будь-яка гра\n\nОплата зірками Telegram — ключ і програма одразу тут. 7 днів Pro безкоштовно.",
    btnApp: "🚀 Відкрити магазин",
    btnBack: "⬅️ Назад",
    btnTerms: "📄 Умови покупки",
    btnUnbind: "🔓 Відв'язати ПК · #{n}",
    keyPcs: "💻 ПК: {n} з {m}",
    keysHint: "Ключ вводиться в програмі: Налаштування ⚙ → «Ліцензія». Новий ПК? Спершу відв'яжи старий кнопкою нижче.",
    unbindDone: "✅ Ключ #{n} відв'язано від усіх ПК — активуй його на новому.",
    unbindWait: "Відв'язати ключ самому можна раз на 30 днів (наступного разу — після {date}). Якщо терміново — напиши в /paysupport.",
    unbindNone: "Ключ #{n} ще не активовано на жодному ПК.",
    unbindNotYours: "Це не твій ключ.",
    supportScreen: "💬 <b>Підтримка</b>\n\nНапиши питання після команди, наприклад:\n<code>/paysupport не активується ключ</code>\n\nВідповідь прийде сюди в бот.",
    appSub: "Windows під ігри в один клік",
    appBuy: "Купити за {p} ⭐",
    appUpgrade: "Оновити до Pro за {p} ⭐",
    appOwned: "✅ Уже є",
    appPopular: "Найкращий вибір",
    appKeys: "Мої ключі",
    appNoKeys: "Тут з'являться твої ключі після покупки.",
    appCopy: "Скопіювати",
    appCopied: "Скопійовано ✅",
    appUnbind: "Відв'язати ПК",
    appDownload: "📥 Завантажити програму",
    appSent: "Програму надіслано в чат з ботом 👌",
    appPaid: "Оплачено! Ключ уже в чаті з ботом ✅",
    appTrial: "🎁 Перші 7 днів Pro — безкоштовно. Просто завантаж програму.",
    appSafe: "🔒 Не чіпає файли гри — безпечно для акаунта",
    appSupport: "💬 Підтримка",
    appPcs: "ПК: {n} з {m}",
    appErr: "Щось пішло не так. Спробуй ще раз.",
    featStd: "Стабільніший FPS\nМенша затримка вводу\nПінг без стрибків\nБУСТ в один клік\nЗакриває зайві програми на час гри\nТест FPS «до/після»\nБудь-яка гра · 1 ПК",
    featPro: "Усе зі Standard\nПорадник під твій ПК\nОчистка пам'яті перед грою\nНайшвидший DNS і тест пінгу\nНалаштування Fortnite · 2 ПК",
    btnInvite: "🎁 Друзям −20%",
    btnShare: "📤 Поділитися посиланням",
    inviteScreen: "🎁 <b>Запроси друзів</b>\n\nДруг отримає <b>−20%</b> на першу покупку, а ти — <b>Pro безкоштовно</b> за кожних 3 друзів, які купили. Якщо Pro у тебе вже є — <b>+1 ПК</b> до ключа.\n\nТвоє посилання:\n<code>{link}</code>\n\nКупили за твоїм посиланням: <b>{n}</b> · до нагороди: <b>{left}</b>",
    inviteShare: "KairoBoost — стабільніший FPS і менша затримка в іграх. За моїм посиланням −20% 🎮",
    refFriendBought: "🎉 Твій друг купив KairoBoost за твоїм посиланням! Купили: {n}, до нагороди: {left}.",
    refRewardPro: "🏆 Нагорода за друзів — <b>KairoBoost Pro</b>!\n\nТвій ключ:\n<code>{key}</code>\n\nВведи його в програмі: Налаштування ⚙ → «Ліцензія».",
    refRewardPc: "🏆 Нагорода за друзів: твій Pro-ключ #{n} тепер працює ще на одному ПК (+1).",
    refWelcome: "🎁 Тебе запросив друг — на першу покупку діє знижка −20%.",
    appInvite: "Запроси друзів",
    appInviteSub: "Другу −20% на першу покупку, тобі — Pro безкоштовно за кожних 3 друзів, які купили (або +1 ПК, якщо Pro вже є).",
    appInviteBtn: "📤 Поділитися посиланням",
    appInviteProgress: "Купили: {n} · до нагороди: {left}",
    appRefDiscount: "−20% від друга",
  },
  en: {
    about: `<b>KairoBoost</b> — squeezes the most out of your PC for gaming 🎮

📈 <b>More stable FPS</b> — fewer stutters and drops
⚡ <b>Lower input lag</b> — the game reacts faster to your mouse and keyboard
📶 <b>Ping without spikes</b>
🎯 <b>One-click BOOST</b> — press it and the app does everything as soon as your game starts
🧹 <b>Closes what you don't need while you play</b> — browser, torrents, file sync
📊 <b>FPS test “before/after”</b> — see the difference on your own PC
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — or any other game

<b>Pro</b> adds:
🧠 <b>An advisor for your PC</b> — finds what's slowing your computer down and explains how to fix it
🧹 Memory cleanup before you play
🌐 Fastest DNS and ping check to game servers
🎮 Best Fortnite settings in one click

🔒 Safe for your account: never touches game files
🪶 Barely uses any resources itself
🎁 7-day free Pro trial · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Terms of purchase</b>

• You buy a KairoBoost license for personal use. Standard works on 1 PC, Pro on 2 PCs. To move your key to another PC, press "Deactivate on this PC" on the old one or write to /paysupport.
• The app only changes Windows settings; every change can be undone with "Revert all".
• Results depend on your PC and network; no specific FPS or ping gain is guaranteed.
• Refunds: within 14 days if the app doesn't work on your PC — write to /paysupport.
• KairoBoost is not affiliated with Epic Games, Valve, Riot Games or other game publishers.`,
    footer: "Terms: /terms · Support: /paysupport · Language: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Upgrade to Pro — {p} ⭐",
    btnAbout: "ℹ️ Features", btnKeys: "🔑 My keys", btnDownload: "📥 Download the app", btnSupport: "💬 Support",
    btnLang: "🌐 Language",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Upgrade to KairoBoost Pro",
    descStd: "Standard: one-click BOOST, lower input lag, Windows tweaks for any game.",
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
    desc: "KairoBoost tunes Windows for gaming in one click.\n\n📈 More stable FPS, fewer stutters\n⚡ Lower input lag\n📶 Ping without spikes\n🧠 Pro: an advisor finds what's slowing down your PC\n🎮 Fortnite, CS2, VALORANT, Apex, CoD and any other game\n\nPay with Telegram Stars — your key and the app arrive right here. 7-day free Pro trial.",
    btnApp: "🚀 Open store",
    btnBack: "⬅️ Back",
    btnTerms: "📄 Terms",
    btnUnbind: "🔓 Unlink PCs · #{n}",
    keyPcs: "💻 PCs: {n} of {m}",
    keysHint: "Enter the key in the app: Settings ⚙ → \"License\". New PC? Unlink the old one first with the button below.",
    unbindDone: "✅ Key #{n} has been unlinked from all PCs — activate it on the new one.",
    unbindWait: "You can unlink a key yourself once every 30 days (next time after {date}). If it's urgent, write to /paysupport.",
    unbindNone: "Key #{n} isn't activated on any PC yet.",
    unbindNotYours: "This isn't your key.",
    supportScreen: "💬 <b>Support</b>\n\nWrite your question after the command, for example:\n<code>/paysupport my key doesn't activate</code>\n\nThe reply will come here in the bot.",
    appSub: "Windows tuned for gaming in one click",
    appBuy: "Buy for {p} ⭐",
    appUpgrade: "Upgrade to Pro for {p} ⭐",
    appOwned: "✅ Owned",
    appPopular: "Best choice",
    appKeys: "My keys",
    appNoKeys: "Your keys will appear here after purchase.",
    appCopy: "Copy",
    appCopied: "Copied ✅",
    appUnbind: "Unlink PCs",
    appDownload: "📥 Download the app",
    appSent: "The app has been sent to your chat with the bot 👌",
    appPaid: "Paid! Your key is already in the chat with the bot ✅",
    appTrial: "🎁 The first 7 days of Pro are free. Just download the app.",
    appSafe: "🔒 Never touches game files — safe for your account",
    appSupport: "💬 Support",
    appPcs: "PCs: {n} of {m}",
    appErr: "Something went wrong. Please try again.",
    featStd: "More stable FPS\nLower input lag\nPing without spikes\nOne-click BOOST\nCloses background apps while you play\nFPS test “before/after”\nAny game · 1 PC",
    featPro: "Everything in Standard\nAn advisor for your PC\nMemory cleanup before playing\nFastest DNS and ping test\nFortnite settings · 2 PCs",
    btnInvite: "🎁 Friends get −20%",
    btnShare: "📤 Share link",
    inviteScreen: "🎁 <b>Invite friends</b>\n\nYour friend gets <b>−20%</b> on their first purchase, and you get <b>Pro for free</b> for every 3 friends who buy. Already have Pro? You get <b>+1 PC</b> on your key.\n\nYour link:\n<code>{link}</code>\n\nBought via your link: <b>{n}</b> · until reward: <b>{left}</b>",
    inviteShare: "KairoBoost — more stable FPS and lower input lag in games. −20% with my link 🎮",
    refFriendBought: "🎉 A friend bought KairoBoost with your link! Bought: {n}, until reward: {left}.",
    refRewardPro: "🏆 Your reward for inviting friends — <b>KairoBoost Pro</b>!\n\nYour key:\n<code>{key}</code>\n\nEnter it in the app: Settings ⚙ → “License”.",
    refRewardPc: "🏆 Your reward for inviting friends: Pro key #{n} now works on one more PC (+1).",
    refWelcome: "🎁 A friend invited you — you get −20% on your first purchase.",
    appInvite: "Invite friends",
    appInviteSub: "Friends get −20% on their first purchase, you get Pro for free for every 3 friends who buy (or +1 PC if you already have Pro).",
    appInviteBtn: "📤 Share link",
    appInviteProgress: "Bought: {n} · until reward: {left}",
    appRefDiscount: "−20% from a friend",
  },
  de: {
    about: `<b>KairoBoost</b> — holt das Maximum aus deinem PC fürs Gaming 🎮

📈 <b>Stabilere FPS</b> — weniger Ruckler und Einbrüche
⚡ <b>Weniger Input-Lag</b> — das Spiel reagiert schneller auf Maus und Tastatur
📶 <b>Ping ohne Spitzen</b>
🎯 <b>BOOST mit einem Klick</b> — drücken, und die App erledigt alles, sobald dein Spiel startet
🧹 <b>Schließt Unnötiges beim Spielen</b> — Browser, Torrents, Datei-Sync
📊 <b>FPS-Test „vorher/nachher“</b> — sieh den Unterschied auf deinem PC
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — oder jedes andere Spiel

<b>Pro</b> zusätzlich:
🧠 <b>Ein Berater für deinen PC</b> — findet, was deinen Computer bremst, und erklärt, wie du es behebst
🧹 Speicherbereinigung vor dem Spielen
🌐 Schnellster DNS und Ping-Check zu Spielservern
🎮 Beste Fortnite-Einstellungen mit einem Klick

🔒 Sicher für deinen Account: verändert keine Spieldateien
🪶 Braucht selbst kaum Ressourcen
🎁 7 Tage Pro gratis · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Kaufbedingungen</b>

• Du kaufst eine KairoBoost-Lizenz zur persönlichen Nutzung. Standard läuft auf 1 PC, Pro auf 2 PCs. Um den Schlüssel auf einen anderen PC zu übertragen, drück auf dem alten „Auf diesem PC deaktivieren“ oder schreib an /paysupport.
• Die App ändert nur Windows-Einstellungen; jede Änderung lässt sich mit „Alles zurücksetzen“ rückgängig machen.
• Das Ergebnis hängt von deinem PC und Netzwerk ab; ein bestimmter FPS- oder Ping-Gewinn wird nicht garantiert.
• Rückerstattung: innerhalb von 14 Tagen, wenn die App auf deinem PC nicht funktioniert — schreib an /paysupport.
• KairoBoost ist nicht mit Epic Games, Valve, Riot Games oder anderen Spielepublishern verbunden.`,
    footer: "Bedingungen: /terms · Support: /paysupport · Sprache: /language",
    btnStd: "🛒 Standard — {p} ⭐", btnPro: "💎 Pro — {p} ⭐", btnUp: "💎 Upgrade auf Pro — {p} ⭐",
    btnAbout: "ℹ️ Funktionen", btnKeys: "🔑 Meine Schlüssel", btnDownload: "📥 App herunterladen", btnSupport: "💬 Support",
    btnLang: "🌐 Sprache",
    titleStd: "KairoBoost Standard", titlePro: "KairoBoost Pro", titleUp: "Upgrade auf KairoBoost Pro",
    descStd: "Standard: BOOST mit einem Klick, weniger Input-Lag, Windows-Tweaks für jedes Spiel.",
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
    desc: "KairoBoost stimmt Windows mit einem Klick aufs Gaming ab.\n\n📈 Stabilere FPS, weniger Ruckler\n⚡ Weniger Input-Lag\n📶 Ping ohne Spitzen\n🧠 Pro: ein Berater findet, was deinen PC bremst\n🎮 Fortnite, CS2, VALORANT, Apex, CoD und jedes andere Spiel\n\nBezahlung mit Telegram Stars — Schlüssel und App kommen sofort hierher. 7 Tage Pro gratis.",
    btnApp: "🚀 Shop öffnen",
    btnBack: "⬅️ Zurück",
    btnTerms: "📄 Bedingungen",
    btnUnbind: "🔓 PCs trennen · #{n}",
    keyPcs: "💻 PCs: {n} von {m}",
    keysHint: "Den Schlüssel gibst du in der App ein: Einstellungen ⚙ → „Lizenz“. Neuer PC? Trenne zuerst den alten mit dem Button unten.",
    unbindDone: "✅ Schlüssel #{n} wurde von allen PCs getrennt — aktiviere ihn auf dem neuen.",
    unbindWait: "Du kannst einen Schlüssel selbst einmal alle 30 Tage trennen (nächstes Mal nach dem {date}). Wenn es eilt, schreib an /paysupport.",
    unbindNone: "Schlüssel #{n} ist noch auf keinem PC aktiviert.",
    unbindNotYours: "Das ist nicht dein Schlüssel.",
    supportScreen: "💬 <b>Support</b>\n\nSchreib deine Frage nach dem Befehl, zum Beispiel:\n<code>/paysupport Schlüssel lässt sich nicht aktivieren</code>\n\nDie Antwort kommt hier im Bot.",
    appSub: "Windows fürs Gaming mit einem Klick",
    appBuy: "Kaufen für {p} ⭐",
    appUpgrade: "Upgrade auf Pro für {p} ⭐",
    appOwned: "✅ Vorhanden",
    appPopular: "Beste Wahl",
    appKeys: "Meine Schlüssel",
    appNoKeys: "Hier erscheinen deine Schlüssel nach dem Kauf.",
    appCopy: "Kopieren",
    appCopied: "Kopiert ✅",
    appUnbind: "PCs trennen",
    appDownload: "📥 App herunterladen",
    appSent: "Die App wurde in deinen Chat mit dem Bot geschickt 👌",
    appPaid: "Bezahlt! Dein Schlüssel ist schon im Chat mit dem Bot ✅",
    appTrial: "🎁 Die ersten 7 Tage Pro sind gratis. Lade einfach die App herunter.",
    appSafe: "🔒 Verändert keine Spieldateien — sicher für deinen Account",
    appSupport: "💬 Support",
    appPcs: "PCs: {n} von {m}",
    appErr: "Etwas ist schiefgelaufen. Bitte versuche es erneut.",
    featStd: "Stabilere FPS\nWeniger Input-Lag\nPing ohne Spitzen\nBOOST mit einem Klick\nSchließt Hintergrund-Apps beim Spielen\nFPS-Test „vorher/nachher“\nJedes Spiel · 1 PC",
    featPro: "Alles aus Standard\nEin Berater für deinen PC\nSpeicherbereinigung vor dem Spielen\nSchnellster DNS und Ping-Test\nFortnite-Einstellungen · 2 PCs",
    btnInvite: "🎁 Freunde −20%",
    btnShare: "📤 Link teilen",
    inviteScreen: "🎁 <b>Freunde einladen</b>\n\nDein Freund bekommt <b>−20%</b> auf den ersten Kauf, und du bekommst <b>Pro gratis</b> für je 3 Freunde, die kaufen. Du hast schon Pro? Dann <b>+1 PC</b> für deinen Schlüssel.\n\nDein Link:\n<code>{link}</code>\n\nÜber deinen Link gekauft: <b>{n}</b> · bis zur Belohnung: <b>{left}</b>",
    inviteShare: "KairoBoost — stabilere FPS und weniger Input-Lag in Spielen. −20% mit meinem Link 🎮",
    refFriendBought: "🎉 Ein Freund hat KairoBoost über deinen Link gekauft! Gekauft: {n}, bis zur Belohnung: {left}.",
    refRewardPro: "🏆 Deine Belohnung fürs Einladen — <b>KairoBoost Pro</b>!\n\nDein Schlüssel:\n<code>{key}</code>\n\nGib ihn in der App ein: Einstellungen ⚙ → „Lizenz“.",
    refRewardPc: "🏆 Deine Belohnung fürs Einladen: Pro-Schlüssel #{n} funktioniert jetzt auf einem PC mehr (+1).",
    refWelcome: "🎁 Ein Freund hat dich eingeladen — auf deinen ersten Kauf gibt es −20%.",
    appInvite: "Freunde einladen",
    appInviteSub: "Freunde bekommen −20% auf den ersten Kauf, du bekommst Pro gratis für je 3 Freunde, die kaufen (oder +1 PC, wenn du Pro schon hast).",
    appInviteBtn: "📤 Link teilen",
    appInviteProgress: "Gekauft: {n} · bis zur Belohnung: {left}",
    appRefDiscount: "−20% von einem Freund",
  },
  ru: {
    about: `<b>KairoBoost</b> — выжимает из твоего ПК максимум для игр 🎮

📈 <b>Стабильнее FPS</b> — меньше фризов и просадок
⚡ <b>Меньше задержка ввода</b> — игра быстрее реагирует на мышь и клавиатуру
📶 <b>Пинг без скачков</b>
🎯 <b>БУСТ в один клик</b> — нажал, и программа всё сделает сама, как только запустится игра
🧹 <b>Закрывает лишнее на время игры</b> — браузер, торренты, синхронизацию
📊 <b>Тест FPS «до/после»</b> — сам увидишь разницу на своём ПК
🎮 Fortnite, CS2, VALORANT, Apex, CoD, LoL, Dota 2, Overwatch 2, Rocket League, R6, PUBG, GTA V, Marvel Rivals, Tarkov, Roblox, Minecraft — или любая своя игра

<b>Pro</b> — ещё и:
🧠 <b>Помощник под твой ПК</b> — находит, что именно тормозит твой компьютер, и объясняет, как это исправить
🧹 Очистка памяти перед игрой
🌐 Самый быстрый DNS и проверка пинга до серверов
🎮 Лучшие настройки Fortnite в один клик

🔒 Безопасно для аккаунта: не трогает файлы игры
🪶 Сама почти не нагружает ПК
🎁 7 дней Pro бесплатно · Windows 10/11 · 🇺🇦 🇬🇧 🇩🇪 🇷🇺`,
    terms: `<b>Условия покупки</b>

• Ты покупаешь лицензию KairoBoost для личного использования. Standard работает на 1 ПК, Pro — на 2 ПК. Чтобы перенести ключ на другой ПК, нажми на старом «Деактивировать на этом ПК» или напиши в /paysupport.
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
    descStd: "Standard: БУСТ в один клик, меньше задержка ввода, твики Windows для любой игры.",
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
    desc: "KairoBoost настраивает Windows под игры в один клик.\n\n📈 Стабильнее FPS, меньше фризов\n⚡ Меньше задержка ввода\n📶 Пинг без скачков\n🧠 Pro: помощник находит, что тормозит именно твой ПК\n🎮 Fortnite, CS2, VALORANT, Apex, CoD и любая игра\n\nОплата звёздами Telegram — ключ и программа сразу здесь. 7 дней Pro бесплатно.",
    btnApp: "🚀 Открыть магазин",
    btnBack: "⬅️ Назад",
    btnTerms: "📄 Условия покупки",
    btnUnbind: "🔓 Отвязать ПК · #{n}",
    keyPcs: "💻 ПК: {n} из {m}",
    keysHint: "Ключ вводится в программе: Настройки ⚙ → «Лицензия». Новый ПК? Сначала отвяжи старый кнопкой ниже.",
    unbindDone: "✅ Ключ #{n} отвязан от всех ПК — активируй его на новом.",
    unbindWait: "Отвязать ключ самому можно раз в 30 дней (в следующий раз — после {date}). Если срочно — напиши в /paysupport.",
    unbindNone: "Ключ #{n} ещё не активирован ни на одном ПК.",
    unbindNotYours: "Это не твой ключ.",
    supportScreen: "💬 <b>Поддержка</b>\n\nНапиши вопрос после команды, например:\n<code>/paysupport не активируется ключ</code>\n\nОтвет придёт сюда в бот.",
    appSub: "Windows под игры в один клик",
    appBuy: "Купить за {p} ⭐",
    appUpgrade: "Обновить до Pro за {p} ⭐",
    appOwned: "✅ Уже есть",
    appPopular: "Лучший выбор",
    appKeys: "Мои ключи",
    appNoKeys: "Здесь появятся твои ключи после покупки.",
    appCopy: "Скопировать",
    appCopied: "Скопировано ✅",
    appUnbind: "Отвязать ПК",
    appDownload: "📥 Скачать программу",
    appSent: "Программа отправлена в чат с ботом 👌",
    appPaid: "Оплачено! Ключ уже в чате с ботом ✅",
    appTrial: "🎁 Первые 7 дней Pro — бесплатно. Просто скачай программу.",
    appSafe: "🔒 Не трогает файлы игры — безопасно для аккаунта",
    appSupport: "💬 Поддержка",
    appPcs: "ПК: {n} из {m}",
    appErr: "Что-то пошло не так. Попробуй ещё раз.",
    featStd: "Стабильнее FPS\nМеньше задержка ввода\nПинг без скачков\nБУСТ в один клик\nЗакрывает лишние программы на время игры\nТест FPS «до/после»\nЛюбая игра · 1 ПК",
    featPro: "Всё из Standard\nПомощник под твой ПК\nОчистка памяти перед игрой\nСамый быстрый DNS и тест пинга\nНастройки Fortnite · 2 ПК",
    btnInvite: "🎁 Друзьям −20%",
    btnShare: "📤 Поделиться ссылкой",
    inviteScreen: "🎁 <b>Пригласи друзей</b>\n\nДруг получит <b>−20%</b> на первую покупку, а ты — <b>Pro бесплатно</b> за каждых 3 друзей, которые купили. Если Pro у тебя уже есть — <b>+1 ПК</b> к ключу.\n\nТвоя ссылка:\n<code>{link}</code>\n\nКупили по твоей ссылке: <b>{n}</b> · до награды: <b>{left}</b>",
    inviteShare: "KairoBoost — стабильнее FPS и меньше задержка в играх. По моей ссылке −20% 🎮",
    refFriendBought: "🎉 Твой друг купил KairoBoost по твоей ссылке! Купили: {n}, до награды: {left}.",
    refRewardPro: "🏆 Награда за друзей — <b>KairoBoost Pro</b>!\n\nТвой ключ:\n<code>{key}</code>\n\nВведи его в программе: Настройки ⚙ → «Лицензия».",
    refRewardPc: "🏆 Награда за друзей: твой Pro-ключ #{n} теперь работает ещё на одном ПК (+1).",
    refWelcome: "🎁 Тебя пригласил друг — на первую покупку действует скидка −20%.",
    appInvite: "Пригласи друзей",
    appInviteSub: "Другу −20% на первую покупку, тебе — Pro бесплатно за каждых 3 друзей, которые купили (или +1 ПК, если Pro уже есть).",
    appInviteBtn: "📤 Поделиться ссылкой",
    appInviteProgress: "Купили: {n} · до награды: {left}",
    appRefDiscount: "−20% от друга",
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

const appUrl = (env) => (env.ORIGIN ? `${env.ORIGIN}/app` : "");

async function mainKeyboard(env, tier, lang, uid) {
  const p = await userPrices(env, uid);
  const rows = [];
  if (appUrl(env)) rows.push([{ text: tr(lang, "btnApp"), web_app: { url: appUrl(env) } }]);
  if (tier < TIER.std)
    rows.push([
      { text: tr(lang, "btnStd", { p: p.std }), callback_data: "buy:std" },
      { text: tr(lang, "btnPro", { p: p.pro }), callback_data: "buy:pro" },
    ]);
  if (tier >= TIER.std && tier < TIER.pro) rows.push([{ text: tr(lang, "btnUp", { p: p.up }), callback_data: "buy:up" }]);
  const row = [{ text: tr(lang, "btnKeys"), callback_data: "mykeys" }];
  if (await hasFile(env)) row.push({ text: tr(lang, "btnDownload"), callback_data: "download" });
  rows.push(row);
  rows.push([{ text: tr(lang, "btnInvite"), callback_data: "invite" }]);
  rows.push([{ text: tr(lang, "btnSupport"), callback_data: "support" }, { text: tr(lang, "btnLang"), callback_data: "lang" }]);
  return { inline_keyboard: rows };
}

const backRow = (lang) => [{ text: tr(lang, "btnBack"), callback_data: "home" }];

// Екран у чаті: банер зверху (прев'ю посилання) + текст. Кнопки редагують те саме повідомлення,
// тому чат не засмічується.
async function showScreen(env, chatId, msgId, text, keyboard) {
  const opts = {
    parse_mode: "HTML",
    reply_markup: keyboard,
    link_preview_options: env.ORIGIN
      ? { url: `${env.ORIGIN}/banner.jpg`, prefer_large_media: true, show_above_text: true }
      : { is_disabled: true },
  };
  if (msgId) {
    const r = await tg(env, "editMessageText", { chat_id: chatId, message_id: msgId, text, ...opts });
    if (r.ok || /not modified/.test(r.description || "")) return r;
  }
  return tg(env, "sendMessage", { chat_id: chatId, text, ...opts });
}

function langKeyboard(lang) {
  const btns = Object.entries(LANGS).map(([code, name]) => ({ text: name, callback_data: `setlang:${code}` }));
  const rows = [];
  for (let i = 0; i < btns.length; i += 2) rows.push(btns.slice(i, i + 2));
  if (lang) rows.push(backRow(lang));
  return { inline_keyboard: rows };
}

// ---------------------------------------------------------------------------
// Дії
// ---------------------------------------------------------------------------

// Перевірка, чи можна купити, і дані рахунку (спільне для чату й мініапки)
async function invoiceData(env, uid, kind, lang) {
  if (!["std", "pro", "up"].includes(kind)) return { err: tr(lang, "appErr") };
  const tier = await bestTier(env, uid);
  if (kind === "up" && tier !== TIER.std) return { err: tr(lang, tier >= TIER.pro ? "alreadyPro" : "upOnlyStd") };
  if (kind !== "up" && tier >= TIER[kind]) return { err: tr(lang, "alreadyHave") };
  const title = tr(lang, kind === "std" ? "titleStd" : kind === "pro" ? "titlePro" : "titleUp");
  return {
    title,
    description: tr(lang, kind === "std" ? "descStd" : "descPro"),
    payload: kind,
    currency: "XTR",
    prices: [{ label: title, amount: (await userPrices(env, uid))[kind] }],
  };
}

async function sendInvoice(env, chatId, uid, kind, lang) {
  const inv = await invoiceData(env, uid, kind, lang);
  if (inv.err) return send(env, chatId, inv.err);
  return tg(env, "sendInvoice", { chat_id: chatId, ...inv });
}

async function sendProgram(env, chatId, lang) {
  const f = await getJson(env, "file", null);
  if (!f) return send(env, chatId, tr(lang, "noFile"));
  return tg(env, "sendDocument", { chat_id: chatId, document: f.file_id, caption: tr(lang, "fileCaption") });
}

async function deliver(env, chatId, uid, tier, kind, stars, charge, lang) {
  const first = !(await userPurchases(env, uid)).length;
  const { key, serial } = await makeLicenseKey(env, tier);
  await addPurchase(env, uid, { tier, kind, key, serial, stars, charge, date: new Date().toISOString() });
  await send(env, chatId, tr(lang, "thanks", { tier: TIER_NAME[tier], key }));
  await sendProgram(env, chatId, lang);
  if (env.ADMIN_ID && String(uid) !== String(env.ADMIN_ID))
    await send(env, env.ADMIN_ID, `💰 Продаж: ${TIER_NAME[tier]} (${kind}), ${stars} ⭐, користувач ${uid}, мова ${lang}`);
  if (first) {
    try {
      await onFriendPurchase(env, uid);
    } catch (e) {
      console.log("ref error", e && e.stack);
    }
  }
}

async function inviteScreen(env, chatId, msgId, uid, lang) {
  const link = await inviteLink(env, uid);
  const ri = await refInfo(env, uid);
  const rows = [];
  if (link) rows.push([{ text: tr(lang, "btnShare"), url: shareUrl(link, tr(lang, "inviteShare")) }]);
  rows.push(backRow(lang));
  return showScreen(env, chatId, msgId, tr(lang, "inviteScreen", { link: link || "—", n: ri.n, left: ri.left }), { inline_keyboard: rows });
}

// Ключі користувача з кількістю ПК
async function keyRows(env, uid) {
  const list = (await userPurchases(env, uid)).filter((p) => !p.refunded);
  const out = [];
  for (const p of list) {
    const lk = await parseLicenseKey(env, p.key);
    const serial = lk ? lk.serial : p.serial;
    const rec = serial != null ? await getJson(env, `act:${serial}`, null) : null;
    out.push({ tier: p.tier, date: (p.date || "").slice(0, 10), key: p.key, serial, pcs: rec ? rec.pcs.length : 0, limit: PC_LIMIT[p.tier] + ((rec && rec.bonus) || 0) });
  }
  return out;
}

const UNBIND_EVERY_DAYS = 30;

// Покупець сам відв'язує ключ від усіх ПК (новий ПК, перевстановлення Windows) — раз на 30 днів
async function selfUnbind(env, uid, serial) {
  const k = (await keyRows(env, uid)).find((x) => x.serial === serial);
  if (!k) return { code: "unbindNotYours" };
  const id = `act:${serial}`;
  const rec = await getJson(env, id, null);
  if (!rec || !rec.pcs.length) return { code: "unbindNone" };
  const next = (rec.selfReset ? Date.parse(rec.selfReset) : 0) + UNBIND_EVERY_DAYS * 86400e3;
  if (Date.now() < next) return { code: "unbindWait", date: new Date(next).toISOString().slice(0, 10) };
  rec.pcs = [];
  rec.selfReset = new Date().toISOString();
  await putJson(env, id, rec);
  if (env.ADMIN_ID && String(uid) !== String(env.ADMIN_ID))
    await send(env, env.ADMIN_ID, `🔓 Користувач ${uid} сам відв'язав ключ #${serial} від усіх ПК`);
  return { code: "unbindDone" };
}

async function keysScreen(env, chatId, msgId, uid, lang) {
  const keys = await keyRows(env, uid);
  if (!keys.length)
    return showScreen(env, chatId, msgId, tr(lang, "noPurchases"), { inline_keyboard: [backRow(lang)] });
  const lines = keys.map(
    (k) => `<b>${TIER_NAME[k.tier]}</b> · #${k.serial} · ${k.date}\n<code>${k.key}</code>\n${tr(lang, "keyPcs", { n: k.pcs, m: k.limit })}`,
  );
  const rows = keys.filter((k) => k.pcs > 0).map((k) => [{ text: tr(lang, "btnUnbind", { n: k.serial }), callback_data: `unbind:${k.serial}` }]);
  rows.push(backRow(lang));
  return showScreen(env, chatId, msgId, tr(lang, "yourKeys") + "\n\n" + lines.join("\n\n") + "\n\n<i>" + tr(lang, "keysHint") + "</i>", {
    inline_keyboard: rows,
  });
}

async function myKeys(env, chatId, uid, lang) {
  return keysScreen(env, chatId, null, uid, lang);
}

async function mainMenu(env, chatId, uid, lang, msgId = null) {
  return showScreen(env, chatId, msgId, tr(lang, "about") + "\n\n" + tr(lang, "footer"), await mainKeyboard(env, await bestTier(env, uid), lang, uid));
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
  if (["/keyinfo", "/revoke", "/unrevoke", "/resetpcs"].includes(cmd)) {
    const serial = await serialFromArg(env, a1);
    if (serial === null) return send(env, chatId, "Вкажи ключ або його номер, наприклад:\n<code>" + cmd + " #61697964</code>");
    const id = `act:${serial}`;
    const rec = await getJson(env, id, null);
    if (cmd === "/keyinfo") {
      if (!rec) return send(env, chatId, `Ключ #${serial} ще ніде не активовано.`);
      const pcs = rec.pcs.map((p, i) => `${i + 1}. ПК ${p.h.slice(0, 8)}… з ${p.first.slice(0, 10)}, востаннє ${p.seen.slice(0, 10)}`);
      return send(env, chatId, `🔑 Ключ #${serial} (${TIER_NAME[rec.tier] || "?"})${rec.revoked ? " — ЗАБЛОКОВАНО" : ""}\nПК: ${rec.pcs.length} з ${PC_LIMIT[rec.tier] || "?"}\n${pcs.join("\n")}`);
    }
    const r = rec || { tier: 0, pcs: [], revoked: false };
    if (cmd === "/revoke") r.revoked = true;
    if (cmd === "/unrevoke") r.revoked = false;
    if (cmd === "/resetpcs") r.pcs = [];
    await putJson(env, id, r);
    const done = { "/revoke": "заблоковано — програма вимкне його при наступній перевірці", "/unrevoke": "розблоковано", "/resetpcs": "відв'язано від усіх ПК — його можна активувати заново" };
    return send(env, chatId, `✅ Ключ #${serial} ${done[cmd]}.`);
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
        "/keyinfo КЛЮЧ або #номер — на яких ПК активовано\n/resetpcs КЛЮЧ — відв'язати від усіх ПК\n/revoke КЛЮЧ — заблокувати (злитий ключ)\n/unrevoke КЛЮЧ — розблокувати\n" +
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
    const p = await userPrices(env, q.from.id);
    const kind = q.invoice_payload;
    let ok = ["std", "pro", "up"].includes(kind) && q.currency === "XTR" && q.total_amount === p[kind];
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
    const msgId = c.message.message_id;
    const uid = c.from.id;
    if (c.data.startsWith("setlang:")) {
      const code = c.data.slice(8);
      if (T[code]) await env.DB.put(`lang:${uid}`, code);
      const lang = T[code] ? code : await userLang(env, c.from);
      await tg(env, "answerCallbackQuery", { callback_query_id: c.id, text: tr(lang, "langSet") });
      return mainMenu(env, chatId, uid, lang, msgId);
    }
    const lang = await userLang(env, c.from);
    if (c.data.startsWith("unbind:")) {
      const res = await selfUnbind(env, uid, Number(c.data.slice(7)));
      await tg(env, "answerCallbackQuery", {
        callback_query_id: c.id,
        text: tr(lang, res.code, { n: c.data.slice(7), date: res.date || "" }),
        show_alert: true,
      });
      return keysScreen(env, chatId, msgId, uid, lang);
    }
    await tg(env, "answerCallbackQuery", { callback_query_id: c.id });
    if (c.data.startsWith("buy:")) return sendInvoice(env, chatId, uid, c.data.slice(4), lang);
    if (c.data === "home" || c.data === "about") return mainMenu(env, chatId, uid, lang, msgId);
    if (c.data === "mykeys") return keysScreen(env, chatId, msgId, uid, lang);
    if (c.data === "download") return sendProgram(env, chatId, lang);
    if (c.data === "support")
      return showScreen(env, chatId, msgId, tr(lang, "supportScreen"), {
        inline_keyboard: [[{ text: tr(lang, "btnTerms"), callback_data: "terms" }], backRow(lang)],
      });
    if (c.data === "terms") return showScreen(env, chatId, msgId, tr(lang, "terms"), { inline_keyboard: [backRow(lang)] });
    if (c.data === "invite") return inviteScreen(env, chatId, msgId, uid, lang);
    if (c.data === "lang") return showScreen(env, chatId, msgId, tr(lang, "chooseLang"), langKeyboard(lang));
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
    const info = await updateInfo(env).catch(() => ({ ok: false }));
    return send(env, chatId, `✅ Файл «${msg.document.file_name}» тепер видається покупцям.` + (info.ok ? ` Версія ${info.version} — програми покупців запропонують оновитися.` : ""));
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
  if (text.startsWith("/language") || text.startsWith("/lang")) return showScreen(env, chatId, null, tr(lang, "chooseLang"), langKeyboard(lang));
  if (text.startsWith("/terms")) return send(env, chatId, tr(lang, "terms"));
  if (text.startsWith("/mykeys")) return myKeys(env, chatId, uid, lang);
  if (text.startsWith("/buy"))
    return mainMenu(env, chatId, uid, lang);

  // /start і все інше — головне меню
  if (text.startsWith("/start") && (await trackSource(env, uid, text))) await send(env, chatId, tr(lang, "refWelcome"));
  return mainMenu(env, chatId, uid, lang);
}

// ---------------------------------------------------------------------------
// Точка входу Worker
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Автооновлення програми: версія + SHA-256 файлу, підписані тим самим ключем, що й ліцензії
// ---------------------------------------------------------------------------

const UPDATE_PREFIX = "KairoBoost-Update-v1|";
const hex = (buf) => [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, "0")).join("");

async function tgFileBytes(env, fileId) {
  const f = await tg(env, "getFile", { file_id: fileId });
  if (!f.ok) return null;
  const r = await fetch(`https://api.telegram.org/file/bot${(env.BOT_TOKEN || "").trim()}/${f.result.file_path}`);
  return r.ok ? new Uint8Array(await r.arrayBuffer()) : null;
}

// Версію бере з маркера @@KB-VERSION:x.y.z@@ у самому exe
export function exeVersion(bytes) {
  const text = new TextDecoder("latin1").decode(bytes);
  const m = text.match(/@@KB-VERSION:(\d+\.\d+\.\d+)@@/);
  return m ? m[1] : null;
}

async function updateInfo(env) {
  const f = await getJson(env, "file", null);
  if (!f) return { ok: false };
  if (!f.sha256 || !f.version || f.metaFor !== f.file_id) {
    const bytes = await tgFileBytes(env, f.file_id);
    if (!bytes) return { ok: false };
    f.sha256 = hex(await crypto.subtle.digest("SHA-256", bytes));
    f.version = exeVersion(bytes) || "0.0.0";
    f.size = bytes.length;
    f.metaFor = f.file_id;
    const msg = new TextEncoder().encode(`${UPDATE_PREFIX}${f.version}|${f.sha256}|${f.size}`);
    f.sig = hex(await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, await signingKey(env), msg));
    await putJson(env, "file", f);
  }
  return { ok: true, version: f.version, sha256: f.sha256, size: f.size, sig: f.sig };
}

// ---------------------------------------------------------------------------
// Mini App: перевірка підпису Telegram (initData) і API
// ---------------------------------------------------------------------------

async function hmac(key, data) {
  const k = await crypto.subtle.importKey("raw", key, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return new Uint8Array(await crypto.subtle.sign("HMAC", k, typeof data === "string" ? new TextEncoder().encode(data) : data));
}

// Повертає користувача Telegram, якщо initData справжні (підписані нашим ботом, не старші за добу)
export async function checkInitData(env, initData) {
  if (!initData) return null;
  const params = new URLSearchParams(initData);
  const hash = params.get("hash");
  if (!hash) return null;
  params.delete("hash");
  const check = [...params.entries()].map(([k, v]) => `${k}=${v}`).sort().join("\n");
  const enc = new TextEncoder();
  const secret = await hmac(enc.encode("WebAppData"), (env.BOT_TOKEN || "").trim());
  const sig = [...(await hmac(secret, check))].map((b) => b.toString(16).padStart(2, "0")).join("");
  if (sig !== hash) return null;
  if (Date.now() / 1000 - Number(params.get("auth_date") || 0) > 86400) return null;
  try {
    return JSON.parse(params.get("user"));
  } catch {
    return null;
  }
}

const APP_TEXT_KEYS = Object.keys(T.uk).filter((k) => k.startsWith("app") || k.startsWith("feat"));

export async function appApi(env, action, user, body) {
  const uid = user.id;
  const lang = await userLang(env, user);
  if (action === "me") {
    const keys = await keyRows(env, uid);
    return {
      ok: true,
      t: Object.fromEntries(APP_TEXT_KEYS.map((k) => [k, tr(lang, k)])),
      prices: await userPrices(env, uid),
      tier: await bestTier(env, uid),
      invite: { link: await inviteLink(env, uid), ...(await refInfo(env, uid)), share: tr(lang, "inviteShare") },
      keys: keys.map((k) => ({ tier: k.tier, serial: k.serial, key: k.key, pcs: k.pcs, limit: k.limit })),
      hasFile: await hasFile(env),
    };
  }
  if (action === "invoice") {
    const inv = await invoiceData(env, uid, String(body.kind || ""), lang);
    if (inv.err) return { ok: false, msg: inv.err };
    const r = await tg(env, "createInvoiceLink", inv);
    return r.ok ? { ok: true, link: r.result } : { ok: false };
  }
  if (action === "unbind") {
    const serial = Number(body.serial);
    const res = await selfUnbind(env, uid, serial);
    return { ok: true, done: res.code === "unbindDone", msg: tr(lang, res.code, { n: serial, date: res.date || "" }) };
  }
  if (action === "download") {
    if (!(await hasFile(env))) return { ok: false };
    const r = await sendProgram(env, uid, lang);
    return { ok: !!(r && r.ok) };
  }
  if (action === "support") {
    await send(env, uid, tr(lang, "supportScreen"), { parse_mode: "HTML" });
    return { ok: true };
  }
  return { ok: false };
}

async function setupBot(env, origin) {
  const hook = await tg(env, "setWebhook", {
    url: `${origin}/webhook`,
    secret_token: (env.WEBHOOK_SECRET || "").trim(),
    allowed_updates: ["message", "callback_query", "pre_checkout_query"],
    drop_pending_updates: true,
  });
  // Кнопка «🚀 KairoBoost» біля поля вводу відкриває мініапку
  await tg(env, "setChatMenuButton", { menu_button: { type: "web_app", text: "🚀 KairoBoost", web_app: { url: `${origin}/app` } } });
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
    env.ORIGIN = url.origin;

    if (url.pathname === "/banner.jpg")
      return new Response(Uint8Array.from(atob(BANNER_B64), (c) => c.charCodeAt(0)), {
        headers: { "content-type": "image/jpeg", "cache-control": "public, max-age=86400" },
      });

    if (url.pathname === "/app")
      return new Response(APP_HTML, { headers: { "content-type": "text/html; charset=utf-8", "cache-control": "no-cache" } });

    if (url.pathname.startsWith("/app/api/") && request.method === "POST") {
      const json = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json" } });
      const user = await checkInitData(env, request.headers.get("x-init-data"));
      if (!user) return json({ ok: false, code: "auth" }, 401);
      try {
        const body = await request.json().catch(() => ({}));
        return json(await appApi(env, url.pathname.slice(9), user, body));
      } catch (e) {
        console.log("app error", e && e.stack);
        return json({ ok: false });
      }
    }

    // Одноразове налаштування: https://<worker>.workers.dev/setup?key=WEBHOOK_SECRET
    if (url.pathname === "/setup") {
      if (url.searchParams.get("key") !== (env.WEBHOOK_SECRET || "").trim()) return new Response("Forbidden", { status: 403 });
      const hook = await setupBot(env, url.origin);
      return new Response(hook.ok ? "Готово: бот підключено ✅" : "Помилка: " + JSON.stringify(hook), {
        headers: { "content-type": "text/plain; charset=utf-8" },
      });
    }

    if (url.pathname === "/api/update") {
      let res;
      try {
        res = await updateInfo(env);
      } catch (e) {
        res = { ok: false };
      }
      return new Response(JSON.stringify(res), { headers: { "content-type": "application/json" } });
    }
    if (url.pathname === "/api/update/file") {
      const f = await getJson(env, "file", null);
      const bytes = f && (await tgFileBytes(env, f.file_id));
      if (!bytes) return new Response("not found", { status: 404 });
      return new Response(bytes, { headers: { "content-type": "application/octet-stream" } });
    }

    if (url.pathname === "/api/license" && request.method === "POST") {
      let res;
      try {
        res = await licenseApi(env, await request.json());
      } catch (e) {
        res = { ok: false, code: "error" };
      }
      return new Response(JSON.stringify(res), { headers: { "content-type": "application/json" } });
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

    // Кнопки «Купити» на сайті й у програмі: відкриваємо бота з міткою джерела (видно в /stats)
    if (url.pathname === "/buy") {
      const src = (url.searchParams.get("src") || "site").replace(/[^A-Za-z0-9_-]/g, "").slice(0, 32) || "site";
      const name = await botUsername(env);
      return Response.redirect(name ? `https://t.me/${name}?start=${src}` : url.origin, 302);
    }

    const img = url.pathname.match(/^\/img\/(\w+)\.jpg$/);
    if (img && SITE_IMG[img[1]])
      return new Response(Uint8Array.from(atob(SITE_IMG[img[1]]), (c) => c.charCodeAt(0)), {
        headers: { "content-type": "image/jpeg", "cache-control": "public, max-age=86400" },
      });

    // Сайт: мова з ?lang= або з налаштувань браузера
    if (url.pathname === "/" && request.method === "GET") {
      let lang = url.searchParams.get("lang");
      if (!SITE_TEXT[lang]) {
        const al = (request.headers.get("accept-language") || "").toLowerCase();
        lang = /^(uk)/.test(al) ? "uk" : /^(ru|be|kk)/.test(al) ? "ru" : /^de/.test(al) ? "de" : al.includes("uk") ? "uk" : "en";
      }
      const src = (url.searchParams.get("src") || "site").replace(/[^A-Za-z0-9_-]/g, "").slice(0, 32) || "site";
      return new Response(siteHtml(lang, prices(env), url.origin, src), {
        headers: { "content-type": "text/html; charset=utf-8", "cache-control": "public, max-age=300" },
      });
    }

    return new Response("Not found", { status: 404 });
  },
};
