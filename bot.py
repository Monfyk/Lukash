"""
Discord-бот: музика з YouTube + запис голосу.

Запис ВІДКРИТИЙ: поки він іде, бот показує статус "🔴 Recording",
видимий усім у списку учасників. Це чесне сповіщення про запис.
"""

import os
import asyncio

import discord
from discord.ext import commands
import yt_dlp
from dotenv import load_dotenv

load_dotenv()
TOKEN = os.getenv("DISCORD_TOKEN")

# Папка, куди зберігаються записи
RECORDINGS_DIR = "recordings"
os.makedirs(RECORDINGS_DIR, exist_ok=True)

intents = discord.Intents.default()
bot = discord.Bot(intents=intents)

# Черга треків на кожну гільдію: {guild_id: [ (url, title), ... ]}
queues: dict[int, list[tuple[str, str]]] = {}

# Налаштування yt-dlp — беремо тільки аудіо
YTDL_OPTS = {
    "format": "bestaudio/best",
    "noplaylist": True,
    "quiet": True,
    "default_search": "ytsearch",
    "source_address": "0.0.0.0",
}

FFMPEG_OPTS = {
    "before_options": "-reconnect 1 -reconnect_streamed 1 -reconnect_delay_max 5",
    "options": "-vn",
}


# ---------- Статус запису ----------

async def set_recording_status(recording: bool):
    """Вмикає/вимикає видимий усім статус '🔴 Recording'."""
    if recording:
        activity = discord.Activity(
            type=discord.ActivityType.listening, name="🔴 Recording"
        )
        await bot.change_presence(status=discord.Status.online, activity=activity)
    else:
        await bot.change_presence(status=discord.Status.online, activity=None)


# ---------- Музика ----------

def extract_audio(query: str) -> tuple[str, str]:
    """Повертає (пряме_аудіо_посилання, назва) для YouTube-запиту або URL."""
    with yt_dlp.YoutubeDL(YTDL_OPTS) as ydl:
        info = ydl.extract_info(query, download=False)
        if "entries" in info:  # результат пошуку
            info = info["entries"][0]
        return info["url"], info.get("title", "Невідомий трек")


def play_next(ctx: discord.ApplicationContext):
    """Грає наступний трек із черги, якщо він є."""
    guild_id = ctx.guild.id
    queue = queues.get(guild_id, [])
    if not queue:
        return
    url, title = queue.pop(0)
    vc = ctx.voice_client
    if vc is None:
        return
    source = discord.FFmpegPCMAudio(url, **FFMPEG_OPTS)
    vc.play(source, after=lambda e: play_next(ctx))


async def ensure_voice(ctx: discord.ApplicationContext):
    """Підключає бота до голосового каналу автора команди."""
    if ctx.author.voice is None:
        await ctx.respond("Спочатку зайди в голосовий канал.", ephemeral=True)
        return None
    channel = ctx.author.voice.channel
    if ctx.voice_client is None:
        return await channel.connect()
    if ctx.voice_client.channel != channel:
        await ctx.voice_client.move_to(channel)
    return ctx.voice_client


@bot.slash_command(description="Увімкнути музику з YouTube (посилання або пошук)")
async def play(ctx: discord.ApplicationContext, query: str):
    await ctx.defer()
    vc = await ensure_voice(ctx)
    if vc is None:
        return

    loop = asyncio.get_running_loop()
    try:
        url, title = await loop.run_in_executor(None, extract_audio, query)
    except Exception as e:
        await ctx.respond(f"Не вдалося знайти трек: {e}")
        return

    queues.setdefault(ctx.guild.id, []).append((url, title))

    if vc.is_playing() or vc.is_paused():
        await ctx.respond(f"➕ Додано в чергу: **{title}**")
    else:
        play_next(ctx)
        await ctx.respond(f"▶️ Граю: **{title}**")


@bot.slash_command(description="Пропустити поточний трек")
async def skip(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc and vc.is_playing():
        vc.stop()  # after-колбек сам запустить наступний
        await ctx.respond("⏭ Пропущено.")
    else:
        await ctx.respond("Зараз нічого не грає.", ephemeral=True)


@bot.slash_command(description="Пауза")
async def pause(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc and vc.is_playing():
        vc.pause()
        await ctx.respond("⏸ Пауза.")
    else:
        await ctx.respond("Зараз нічого не грає.", ephemeral=True)


@bot.slash_command(description="Продовжити відтворення")
async def resume(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc and vc.is_paused():
        vc.resume()
        await ctx.respond("▶️ Граю далі.")
    else:
        await ctx.respond("Немає чого продовжувати.", ephemeral=True)


@bot.slash_command(description="Показати чергу")
async def queue(ctx: discord.ApplicationContext):
    q = queues.get(ctx.guild.id, [])
    if not q:
        await ctx.respond("Черга порожня.", ephemeral=True)
        return
    lines = [f"{i + 1}. {title}" for i, (_, title) in enumerate(q)]
    await ctx.respond("**Черга:**\n" + "\n".join(lines))


# ---------- Запис голосу (відкритий) ----------

async def recording_finished(sink: discord.sinks.WaveSink, ctx: discord.ApplicationContext):
    """Колбек: коли запис зупинено — зберігає файли й скидає статус."""
    await set_recording_status(False)
    saved = []
    for user_id, audio in sink.audio_data.items():
        path = os.path.join(RECORDINGS_DIR, f"{ctx.guild.id}_{user_id}.wav")
        with open(path, "wb") as f:
            f.write(audio.file.getbuffer())
        saved.append(path)
    print(f"[rec] Збережено {len(saved)} доріжок: {saved}")


@bot.slash_command(description="Почати запис голосу (статус буде видно всім)")
async def record(ctx: discord.ApplicationContext):
    vc = await ensure_voice(ctx)
    if vc is None:
        return
    if getattr(vc, "recording", False):
        await ctx.respond("Запис уже йде.", ephemeral=True)
        return

    await set_recording_status(True)
    vc.start_recording(
        discord.sinks.WaveSink(),
        recording_finished,
        ctx,
    )
    await ctx.respond("🔴 Запис почато. Статус бота показує, що йде запис.")


@bot.slash_command(description="Зупинити запис і зберегти файли")
async def stop_record(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc and getattr(vc, "recording", False):
        vc.stop_recording()  # викличе recording_finished
        await ctx.respond("⏹ Запис зупинено, файли збережено на сервері.")
    else:
        await ctx.respond("Зараз нічого не записується.", ephemeral=True)


@bot.slash_command(description="Вийти з голосового каналу")
async def leave(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc:
        if getattr(vc, "recording", False):
            vc.stop_recording()
        await vc.disconnect()
        queues.pop(ctx.guild.id, None)
        await ctx.respond("👋 Вийшов.")
    else:
        await ctx.respond("Мене немає в каналі.", ephemeral=True)


@bot.event
async def on_ready():
    print(f"Бот запущений як {bot.user} (id: {bot.user.id})")


if __name__ == "__main__":
    if not TOKEN:
        raise SystemExit("Немає DISCORD_TOKEN. Створи файл .env (див. .env.example).")
    bot.run(TOKEN)
