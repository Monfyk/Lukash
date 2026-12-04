"""
Discord-бот "Пугач" 🦉 — музика з YouTube + голосові оголошення + запис.

Можливості:
  • Музика з YouTube (play/skip/pause/resume/queue/volume).
  • Голосом оголошує, хто зайшов/вийшов із голосового каналу —
    накладається ПОВЕРХ музики через власний мікшер, не перериваючи її.
  • Відкритий запис голосу: поки він іде, бот показує статус "🔴 Recording".
"""

import os
import threading
import tempfile
import asyncio

import discord
import numpy as np
import yt_dlp
from gtts import gTTS
from dotenv import load_dotenv

load_dotenv()
TOKEN = os.getenv("DISCORD_TOKEN")
BOT_NICK = "Пугач 🦉"

RECORDINGS_DIR = "recordings"
os.makedirs(RECORDINGS_DIR, exist_ok=True)

# 20 мс аудіо: 48 кГц, 2 канали, 16 біт = 3840 байт = 1920 семплів int16
FRAME_BYTES = 3840

intents = discord.Intents.default()
intents.voice_states = True  # потрібно, щоб бачити хто заходить у канал
bot = discord.Bot(intents=intents)

queues: dict[int, list[tuple[str, str]]] = {}
mixers: dict[int, "MixedSource"] = {}
volumes: dict[int, float] = {}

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


# ---------- Мікшер: накладає кілька джерел в одну доріжку ----------

class MixedSource(discord.AudioSource):
    """Зводить музику + голосові оголошення в один потік (48к, стерео, 16-біт)."""

    def __init__(self):
        self._lock = threading.Lock()
        self._music: discord.AudioSource | None = None
        self._music_on_end = None
        self._music_paused = False
        self._announcements: list[discord.AudioSource] = []

    def is_opus(self) -> bool:
        return False

    def set_music(self, source, on_end):
        with self._lock:
            old = self._music
            self._music = source
            self._music_on_end = on_end
            self._music_paused = False
        if old:
            old.cleanup()

    def stop_music(self):
        with self._lock:
            old = self._music
            self._music = None
            self._music_on_end = None
            self._music_paused = False
        if old:
            old.cleanup()

    def has_music(self) -> bool:
        return self._music is not None

    def pause_music(self):
        self._music_paused = True

    def resume_music(self):
        self._music_paused = False

    def set_volume(self, vol: float):
        with self._lock:
            if isinstance(self._music, discord.PCMVolumeTransformer):
                self._music.volume = vol

    def add_announcement(self, source):
        with self._lock:
            self._announcements.append(source)

    def read(self) -> bytes:
        frames: list[bytes] = []
        ended_cb = None
        with self._lock:
            if self._music is not None and not self._music_paused:
                data = self._music.read()
                if data:
                    frames.append(data)
                else:
                    ended_cb = self._music_on_end
                    self._music.cleanup()
                    self._music = None
                    self._music_on_end = None
            for a in list(self._announcements):
                d = a.read()
                if d:
                    frames.append(d)
                else:
                    a.cleanup()
                    self._announcements.remove(a)

        # трек закінчився — запускаємо наступний (поза локом)
        if ended_cb:
            ended_cb()

        if not frames:
            return b"\x00" * FRAME_BYTES  # тиша, щоб потік не обірвався

        if len(frames) == 1:
            return frames[0]

        # зводимо через numpy з обмеженням по амплітуді
        maxlen = max(len(f) for f in frames) // 2
        summed = np.zeros(maxlen, dtype=np.int32)
        for f in frames:
            arr = np.frombuffer(f, dtype=np.int16).astype(np.int32)
            summed[: len(arr)] += arr
        summed = np.clip(summed, -32768, 32767).astype(np.int16)
        return summed.tobytes()

    def cleanup(self):
        self.stop_music()
        with self._lock:
            for a in self._announcements:
                a.cleanup()
            self._announcements.clear()


def get_mixer(vc: discord.VoiceClient, guild_id: int) -> MixedSource:
    """Повертає мікшер гільдії, запускаючи його в каналі за потреби."""
    mixer = mixers.get(guild_id)
    if mixer is None or not vc.is_playing():
        mixer = MixedSource()
        mixers[guild_id] = mixer
        vc.play(mixer)
    return mixer


# ---------- Статус запису ----------

async def set_recording_status(recording: bool):
    if recording:
        activity = discord.Activity(
            type=discord.ActivityType.listening, name="🔴 Recording"
        )
    else:
        activity = discord.Activity(
            type=discord.ActivityType.listening, name="музику 🎵 | /play"
        )
    await bot.change_presence(status=discord.Status.online, activity=activity)


# ---------- Музика ----------

def extract_audio(query: str) -> tuple[str, str]:
    with yt_dlp.YoutubeDL(YTDL_OPTS) as ydl:
        info = ydl.extract_info(query, download=False)
        if "entries" in info:
            info = info["entries"][0]
        return info["url"], info.get("title", "Невідомий трек")


def play_next(guild_id: int):
    """Бере наступний трек із черги й віддає його в мікшер."""
    q = queues.get(guild_id, [])
    mixer = mixers.get(guild_id)
    if not q or mixer is None:
        return
    url, _title = q.pop(0)
    vol = volumes.get(guild_id, 1.0)
    source = discord.PCMVolumeTransformer(
        discord.FFmpegPCMAudio(url, **FFMPEG_OPTS), volume=vol
    )
    mixer.set_music(source, lambda: play_next(guild_id))


async def ensure_voice(ctx: discord.ApplicationContext):
    if ctx.author.voice is None:
        await ctx.respond("Спочатку зайди в голосовий канал.", ephemeral=True)
        return None
    channel = ctx.author.voice.channel
    if ctx.voice_client is None:
        vc = await channel.connect()
    elif ctx.voice_client.channel != channel:
        await ctx.voice_client.move_to(channel)
        vc = ctx.voice_client
    else:
        vc = ctx.voice_client
    get_mixer(vc, ctx.guild.id)  # переконуємось, що мікшер працює
    return vc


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
    mixer = mixers[ctx.guild.id]
    if mixer.has_music():
        await ctx.respond(f"➕ Додано в чергу: **{title}**")
    else:
        play_next(ctx.guild.id)
        await ctx.respond(f"▶️ Граю: **{title}**")


@bot.slash_command(description="Пропустити поточний трек")
async def skip(ctx: discord.ApplicationContext):
    mixer = mixers.get(ctx.guild.id)
    if mixer and mixer.has_music():
        mixer.stop_music()
        play_next(ctx.guild.id)
        await ctx.respond("⏭ Пропущено.")
    else:
        await ctx.respond("Зараз нічого не грає.", ephemeral=True)


@bot.slash_command(description="Пауза")
async def pause(ctx: discord.ApplicationContext):
    mixer = mixers.get(ctx.guild.id)
    if mixer and mixer.has_music():
        mixer.pause_music()
        await ctx.respond("⏸ Пауза.")
    else:
        await ctx.respond("Зараз нічого не грає.", ephemeral=True)


@bot.slash_command(description="Продовжити відтворення")
async def resume(ctx: discord.ApplicationContext):
    mixer = mixers.get(ctx.guild.id)
    if mixer and mixer.has_music():
        mixer.resume_music()
        await ctx.respond("▶️ Граю далі.")
    else:
        await ctx.respond("Немає чого продовжувати.", ephemeral=True)


@bot.slash_command(description="Гучність музики у відсотках (0–200)")
async def volume(ctx: discord.ApplicationContext, percent: int):
    percent = max(0, min(200, percent))
    vol = percent / 100
    volumes[ctx.guild.id] = vol
    mixer = mixers.get(ctx.guild.id)
    if mixer:
        mixer.set_volume(vol)
    await ctx.respond(f"🔊 Гучність: {percent}%")


@bot.slash_command(description="Показати чергу")
async def queue(ctx: discord.ApplicationContext):
    q = queues.get(ctx.guild.id, [])
    if not q:
        await ctx.respond("Черга порожня.", ephemeral=True)
        return
    lines = [f"{i + 1}. {title}" for i, (_, title) in enumerate(q)]
    await ctx.respond("**Черга:**\n" + "\n".join(lines))


# ---------- Голосові оголошення (хто зайшов / вийшов) ----------

def make_tts(text: str) -> str:
    path = tempfile.mktemp(suffix=".mp3")
    gTTS(text=text, lang="uk").save(path)
    return path


async def announce(guild: discord.Guild, text: str):
    vc = guild.voice_client
    if not vc or not vc.is_connected():
        return
    mixer = mixers.get(guild.id)
    if mixer is None:
        mixer = get_mixer(vc, guild.id)
    loop = asyncio.get_running_loop()
    try:
        path = await loop.run_in_executor(None, make_tts, text)
    except Exception as e:
        print(f"[tts] помилка: {e}")
        return
    source = discord.FFmpegPCMAudio(path)
    mixer.add_announcement(source)


@bot.event
async def on_voice_state_update(member, before, after):
    if member.bot:
        return
    vc = member.guild.voice_client
    if not vc or not vc.channel:
        return
    ch = vc.channel
    if after.channel == ch and before.channel != ch:
        await announce(member.guild, f"{member.display_name} зайшов у канал")
    elif before.channel == ch and after.channel != ch:
        await announce(member.guild, f"{member.display_name} вийшов")


# ---------- Запис голосу (відкритий) ----------

async def recording_finished(sink: discord.sinks.WaveSink, ctx: discord.ApplicationContext):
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
    vc.start_recording(discord.sinks.WaveSink(), recording_finished, ctx)
    await ctx.respond("🔴 Запис почато. Статус бота показує, що йде запис.")


@bot.slash_command(description="Зупинити запис і зберегти файли")
async def stop_record(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc and getattr(vc, "recording", False):
        vc.stop_recording()
        await ctx.respond("⏹ Запис зупинено, файли збережено на сервері.")
    else:
        await ctx.respond("Зараз нічого не записується.", ephemeral=True)


@bot.slash_command(description="Вийти з голосового каналу")
async def leave(ctx: discord.ApplicationContext):
    vc = ctx.voice_client
    if vc:
        if getattr(vc, "recording", False):
            vc.stop_recording()
        vc.stop()
        await vc.disconnect()
        mixers.pop(ctx.guild.id, None)
        queues.pop(ctx.guild.id, None)
        await ctx.respond("👋 Вийшов.")
    else:
        await ctx.respond("Мене немає в каналі.", ephemeral=True)


@bot.event
async def on_ready():
    print(f"Бот запущений як {bot.user} (id: {bot.user.id})")
    for guild in bot.guilds:
        try:
            await guild.me.edit(nick=BOT_NICK)
        except Exception:
            pass
    await set_recording_status(False)


if __name__ == "__main__":
    if not TOKEN:
        raise SystemExit("Немає DISCORD_TOKEN. Створи файл .env (див. .env.example).")
    bot.run(TOKEN)
