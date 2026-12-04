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
// Тексти
// ---------------------------------------------------------------------------

const ABOUT = `<b>KairoBoost</b> — оптимізатор Windows для ігор 🎮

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
Windows 10/11 · не чіпає файли й пам'ять гри.`;

const TERMS = `<b>Умови покупки</b>

• Ти купуєш ліцензію KairoBoost для особистого використання. Ключ — для одного користувача.
• Програма змінює лише налаштування Windows; усі зміни можна відкотити кнопкою «Відкотити все».
• Результат залежить від твого ПК і мережі; конкретний приріст FPS чи пінгу не гарантується.
• Повернення: протягом 14 днів, якщо програма не працює на твоєму ПК — напиши в /paysupport.
• KairoBoost не пов'язаний з Epic Games, Valve, Riot Games та іншими видавцями ігор.`;

function mainKeyboard(env, tier) {
  const p = prices(env);
  const rows = [];
  if (tier < TIER.std) rows.push([{ text: `🛒 Standard — ${p.std} ⭐`, callback_data: "buy:std" }]);
  if (tier < TIER.pro && tier >= TIER.std) rows.push([{ text: `💎 Оновити до Pro — ${p.up} ⭐`, callback_data: "buy:up" }]);
  if (tier < TIER.std) rows.push([{ text: `💎 Pro — ${p.pro} ⭐`, callback_data: "buy:pro" }]);
  rows.push([{ text: "ℹ️ Що вміє", callback_data: "about" }, { text: "🔑 Мої ключі", callback_data: "mykeys" }]);
  rows.push([{ text: "📥 Завантажити програму", callback_data: "download" }, { text: "💬 Підтримка", callback_data: "support" }]);
  return { inline_keyboard: rows };
}

// ---------------------------------------------------------------------------
// Дії
// ---------------------------------------------------------------------------

async function sendInvoice(env, chatId, uid, kind) {
  const p = prices(env);
  const tier = await bestTier(env, uid);
  if (kind === "up" && tier !== TIER.std)
    return send(env, chatId, tier >= TIER.pro ? "У тебе вже є Pro 💎" : "Оновлення до Pro — для власників Standard.");
  if (kind !== "up" && tier >= TIER[kind]) return send(env, chatId, "У тебе вже є ця ліцензія — /mykeys");
  const title = kind === "std" ? "KairoBoost Standard" : kind === "pro" ? "KairoBoost Pro" : "Оновлення до KairoBoost Pro";
  const desc =
    kind === "std"
      ? "Ліцензія Standard: БУСТ, вибір гри, усі твіки Windows."
      : "Ліцензія Pro: усе зі Standard + порадник, очистка ОЗУ, DNS, тест мережі, налаштування Fortnite.";
  return tg(env, "sendInvoice", {
    chat_id: chatId,
    title,
    description: desc,
    payload: kind,
    currency: "XTR",
    prices: [{ label: title, amount: p[kind] }],
  });
}

async function sendProgram(env, chatId) {
  const f = await getJson(env, "file", null);
  if (!f) return send(env, chatId, "Файл програми ще не завантажено — напиши в /paysupport.");
  return tg(env, "sendDocument", {
    chat_id: chatId,
    document: f.file_id,
    caption:
      "Запусти KairoBoostPro.exe і дозволь права адміністратора. Якщо Windows покаже «Windows захистила ваш ПК» — " +
      "«Докладніше» → «Однаково запустити».\nКлюч вводиться в Налаштування ⚙ → «Ліцензія».",
  });
}

async function deliver(env, chatId, uid, tier, kind, stars, charge) {
  const { key, serial } = await makeLicenseKey(env, tier);
  await addPurchase(env, uid, { tier, kind, key, serial, stars, charge, date: new Date().toISOString() });
  await send(
    env,
    chatId,
    `✅ Дякую за покупку! Твій ключ <b>KairoBoost ${TIER_NAME[tier]}</b>:\n\n<code>${key}</code>\n\n` +
      "Скопіюй його (натисни на ключ) і встав у програмі: Налаштування ⚙ → «Ліцензія» → «Активувати».",
  );
  await sendProgram(env, chatId);
  if (env.ADMIN_ID && String(uid) !== String(env.ADMIN_ID))
    await send(env, env.ADMIN_ID, `💰 Продаж: ${TIER_NAME[tier]} (${kind}), ${stars} ⭐, користувач ${uid}`);
}

async function myKeys(env, chatId, uid) {
  const list = (await userPurchases(env, uid)).filter((p) => !p.refunded);
  if (!list.length) return send(env, chatId, "У тебе ще немає покупок.", { reply_markup: mainKeyboard(env, 0) });
  const lines = list.map((p) => `<b>${TIER_NAME[p.tier]}</b> (${p.date.slice(0, 10)}):\n<code>${p.key}</code>`);
  return send(env, chatId, "🔑 Твої ключі:\n\n" + lines.join("\n\n"));
}

// ---------------------------------------------------------------------------
// Команди адміністратора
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
        `Повернень: ${st.refunds || 0}\nЗірок: ${st.stars || 0} ⭐`,
    );
  }
  if (cmd === "/give" && a1 && TIER[a2]) {
    const { key } = await makeLicenseKey(env, TIER[a2]);
    await addPurchase(env, a1, { tier: TIER[a2], kind: "gift", key, stars: 0, date: new Date().toISOString() });
    await send(env, a1, `🎁 Тобі подарували ключ <b>KairoBoost ${TIER_NAME[TIER[a2]]}</b>:\n\n<code>${key}</code>`);
    await sendProgram(env, a1);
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
    await send(env, rec.uid, "Зірки повернено. Шкода, що не підійшло 🙏");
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
    const p = prices(env);
    const kind = q.invoice_payload;
    let ok = kind in p && q.currency === "XTR" && q.total_amount === p[kind];
    let error = "Ціна змінилась — відкрий меню /start і спробуй ще раз.";
    if (ok) {
      const tier = await bestTier(env, q.from.id);
      if (kind === "up" && tier !== TIER.std) ok = false;
      if (kind !== "up" && tier >= TIER[kind]) ok = false;
      if (!ok) error = "У тебе вже є ця ліцензія — /mykeys";
    }
    return tg(env, "answerPreCheckoutQuery", ok ? { pre_checkout_query_id: q.id, ok: true }
                                                : { pre_checkout_query_id: q.id, ok: false, error_message: error });
  }

  if (u.callback_query) {
    const c = u.callback_query;
    const chatId = c.message.chat.id;
    await tg(env, "answerCallbackQuery", { callback_query_id: c.id });
    if (c.data.startsWith("buy:")) return sendInvoice(env, chatId, c.from.id, c.data.slice(4));
    if (c.data === "about") return send(env, chatId, ABOUT, { reply_markup: mainKeyboard(env, await bestTier(env, c.from.id)) });
    if (c.data === "mykeys") return myKeys(env, chatId, c.from.id);
    if (c.data === "download") return sendProgram(env, chatId);
    if (c.data === "support") return send(env, chatId, "Напиши питання одним повідомленням з командою /paysupport — відповім особисто.");
    return null;
  }

  const msg = u.message;
  if (!msg) return null;
  const chatId = msg.chat.id;
  const uid = msg.from.id;
  const isAdmin = env.ADMIN_ID && String(uid) === String(env.ADMIN_ID);

  // Успішна оплата — видаємо ключ (повторне повідомлення про той самий платіж ігноруємо)
  if (msg.successful_payment) {
    const sp = msg.successful_payment;
    const charge = sp.telegram_payment_charge_id;
    if (await env.DB.get(`charge:${charge}`)) return null;
    const kind = sp.invoice_payload;
    const tier = kind === "std" ? TIER.std : TIER.pro;
    try {
      return await deliver(env, chatId, uid, tier, kind, sp.total_amount, charge);
    } catch (e) {
      await send(env, chatId, "Оплату отримано, але ключ не вдалося створити автоматично. Уже передав адміністратору — він надішле ключ вручну.");
      if (env.ADMIN_ID)
        await send(env, env.ADMIN_ID, `⚠️ Помилка видачі ключа: користувач ${uid}, ${kind}, платіж ${charge}: ${e}`);
      return null;
    }
  }

  // Адміністратор надсилає exe з підписом /setfile
  if (isAdmin && msg.document && (msg.caption || "").startsWith("/setfile")) {
    await putJson(env, "file", { file_id: msg.document.file_id, name: msg.document.file_name, date: new Date().toISOString() });
    return send(env, chatId, `✅ Файл «${msg.document.file_name}» тепер видається покупцям.`);
  }

  const text = (msg.text || "").trim();
  if (isAdmin && text.startsWith("/")) {
    const r = await adminCommand(env, msg, text);
    if (r) return r;
  }

  if (text.startsWith("/paysupport")) {
    const question = text.replace("/paysupport", "").trim();
    if (!question) return send(env, chatId, "Напиши питання після команди, наприклад:\n<code>/paysupport не активується ключ</code>");
    if (env.ADMIN_ID) {
      const name = [msg.from.first_name, msg.from.last_name].filter(Boolean).join(" ");
      await send(env, env.ADMIN_ID, `💬 Підтримка від ${name} (@${msg.from.username || "—"}, ID ${uid}):\n${question}`);
    }
    return send(env, chatId, "Дякую! Повідомлення передано, відповідь прийде сюди в бот або в особисті.");
  }
  if (text.startsWith("/terms")) return send(env, chatId, TERMS);
  if (text.startsWith("/mykeys")) return myKeys(env, chatId, uid);
  if (text.startsWith("/buy")) return send(env, chatId, "Обери ліцензію:", { reply_markup: mainKeyboard(env, await bestTier(env, uid)) });

  // /start і все інше — головне меню
  return send(env, chatId, ABOUT + "\n\nУмови: /terms · Підтримка: /paysupport", {
    reply_markup: mainKeyboard(env, await bestTier(env, uid)),
  });
}

// ---------------------------------------------------------------------------
// Точка входу Worker
// ---------------------------------------------------------------------------

export default {
  async fetch(request, env) {
    const url = new URL(request.url);

    // Одноразове налаштування: https://<worker>.workers.dev/setup?key=WEBHOOK_SECRET
    if (url.pathname === "/setup") {
      if (url.searchParams.get("key") !== (env.WEBHOOK_SECRET || "").trim()) return new Response("Forbidden", { status: 403 });
      const hook = await tg(env, "setWebhook", {
        url: `${url.origin}/webhook`,
        secret_token: (env.WEBHOOK_SECRET || "").trim(),
        allowed_updates: ["message", "callback_query", "pre_checkout_query"],
        drop_pending_updates: true,
      });
      await tg(env, "setMyCommands", {
        commands: [
          { command: "start", description: "Головне меню" },
          { command: "buy", description: "Купити ліцензію" },
          { command: "mykeys", description: "Мої ключі" },
          { command: "terms", description: "Умови покупки" },
          { command: "paysupport", description: "Підтримка" },
        ],
      });
      await tg(env, "setMyShortDescription", { short_description: "KairoBoost — оптимізатор Windows для ігор. Ключ одразу після оплати ⭐" });
      await tg(env, "setMyDescription", {
        description: "Менша затримка вводу, стабільніший FPS і пріоритет для гри. Оплата зірками Telegram, ключ і програма — одразу в чат.",
      });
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
