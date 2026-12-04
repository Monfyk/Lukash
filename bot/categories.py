"""Типи одягу і ключові слова, за якими їх впізнаємо в назвах категорій магазинів (укр / англ / нім).

Слово з префіксом "^" має стояти на початку назви (щоб "shirts" не ловило "T-shirts").
"""
from __future__ import annotations

SECTIONS = ["Жінки", "Чоловіки"]

TYPES: list[tuple[str, tuple[str, ...]]] = [
    ("Джинси", ("джинс", "jeans")),
    ("Штани", ("штан", "trousers", "hose")),
    ("Куртки / пальта", ("куртк", "пальт", "пухов", "верхній одяг", "jacket", "coat", "puffer", "jacke", "mäntel", "mantel")),
    ("Светри / трикотаж", ("светр", "трикотаж", "в’язан", "кардиган", "джемпер",
                           "jumper", "cardigan", "knitwear", "sweater", "pullover", "strick")),
    ("Світшоти / худі", ("світшот", "cвітшот", "светшот", "худі", "sweatshirt", "hoodie")),
    ("Футболки / топи", ("футбол", "топ", "лонгслів", "поло", "t-shirt", "top", "longsleeve", "long sleeve",
                         "langärm", "polo")),
    ("Сорочки / блузки", ("сорочк", "блузк", "^shirts", "overshirt", "hemd", "bluse")),
    ("Сукні", ("сукн", "dress", "kleid")),
    ("Спідниці", ("спідниц", "skirt", "röck")),
    ("Шорти", ("шорт", "shorts")),
    ("Піджаки / блейзери", ("піджак", "блейзер", "blazer")),
    ("Взуття", ("взутт", "shoes", "schuhe")),
]

# Категорії «усе зі знижкою»
SALE_WORDS = ("розпродаж", "спеціальна пропозиція", "special offer", "special prices", "exklusives angebot", "sale")

# Категорії, які не беремо, навіть якщо слово збіглось (Strumpfhosen ≠ Hosen)
EXCLUDE = ("socken", "strumpf", "unterwäsche", "business", "шкарпет", "білизн")

ALL_WORDS = tuple(w for _, ws in TYPES for w in ws) + SALE_WORDS


def name_matches(name: str, words: tuple[str, ...]) -> bool:
    n = name.strip().lower()
    if any(x in n for x in EXCLUDE):
        return False
    for w in words:
        if w.startswith("^"):
            if n.startswith(w[1:]):
                return True
        elif w in n:
            return True
    return False
