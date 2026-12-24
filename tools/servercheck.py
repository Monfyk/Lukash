"""Діагностика з сервера: які магазини відповідають і чи працює кожна функція.

Запуск: python -m tools.servercheck  (друкує рядки CHECK ...)
"""
import asyncio

from bot.stores import COUNTRIES, build_stores, make_client

CANDIDATES = [
    "https://www.sinsay.com/es/es/", "https://www.sinsay.com/ua/uk/",
    "https://www.tom-tailor.at/", "https://www.soliver.at/", "https://www.only.com/de-at",
    "https://www.jackjones.com/de-at", "https://www.esprit.at/", "https://www.primark.com/de-at",
    "https://www.lefties.com/es/", "https://www.kiabi.es/", "https://www.bonprix.at/",
    "https://www.orsay.com/de-at/", "https://www.tally-weijl.com/de_AT/", "https://www.terranovastyle.com/at_de/",
    "https://www.calzedonia.com/at/", "https://www.lcwaikiki.es/",
]


async def check_store(country, s):
    try:
        cats = await s.categories()
        prods = []
        for c in cats[:6]:
            prods = await s.discounted(c.id)
            if prods:
                break
        if not prods:
            return f"CHECK {country} {s.key}: cats={len(cats)} sale=0 (немає знижок у перших категоріях)"
        p = await s.product_by_url(prods[0].url)
        return f"CHECK {country} {s.key}: OK cats={len(cats)} sale={len(prods)} link={p.price}{p.currency}"
    except Exception as e:  # noqa: BLE001
        return f"CHECK {country} {s.key}: FAIL {type(e).__name__}: {str(e)[:120]}"


async def main():
    client = make_client()
    for country in COUNTRIES:
        stores = build_stores(client, country)
        for line in await asyncio.gather(*(check_store(country, s) for s in stores.values())):
            print(line, flush=True)
    for url in CANDIDATES:
        try:
            r = await client.get(url, follow_redirects=True)
            print(f"CHECK candidate {url} {r.status_code} {len(r.text)}", flush=True)
        except Exception as e:  # noqa: BLE001
            print(f"CHECK candidate {url} ERR {type(e).__name__}", flush=True)
    print("CHECK done", flush=True)
    await client.aclose()


if __name__ == "__main__":
    asyncio.run(main())
