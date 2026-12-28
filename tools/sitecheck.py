"""Разова перевірка, які сайти магазинів відповідають із цього сервера. Друкує рядки SITE …"""
import asyncio

from bot.stores.base import make_client

SITES = {
    "H&M": "https://www2.hm.com/de_at/index.html",
    "Bershka": "https://www.bershka.com/at/",
    "Pull&Bear": "https://www.pullandbear.com/at/",
    "Stradivarius": "https://www.stradivarius.com/at/",
    "Massimo Dutti": "https://www.massimodutti.com/at/",
    "Mango": "https://shop.mango.com/at/de",
    "Zalando": "https://www.zalando.at/",
    "Peek&Cloppenburg": "https://www.peek-cloppenburg.at/",
    "About You": "https://www.aboutyou.at/",
    "Primark": "https://www.primark.com/de-at",
    "Lefties": "https://www.lefties.com/es/",
    "Kiabi": "https://www.kiabi.es/",
    "Esprit": "https://www.esprit.at/",
    "Tally Weijl": "https://www.tally-weijl.com/de_AT/",
}
MARKERS = ("captcha", "access denied", "cf-chl", "challenge-platform", "px-captcha", "_abck", "bot detection")


async def one(client, name, url):
    try:
        r = await client.get(url, follow_redirects=True)
        body = r.text[:200000].lower()
        flags = [m for m in MARKERS if m in body]
        return f"SITE {name}: {r.status_code} {len(r.text)}b {flags or ''}"
    except Exception as e:  # noqa: BLE001
        return f"SITE {name}: ERR {type(e).__name__}"


async def main():
    client = make_client()
    for name, url in SITES.items():
        print(await one(client, name, url), flush=True)
    await client.aclose()


if __name__ == "__main__":
    asyncio.run(main())
