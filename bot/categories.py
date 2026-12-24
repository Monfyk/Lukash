"""Типи одягу і ключові слова, за якими їх впізнаємо в назвах категорій магазинів (укр / англ / нім / ісп / порт).

Слово з префіксом "^" має стояти на початку назви (щоб "shirts" не ловило "T-shirts").
Слово з префіксом "!" забороняє цей тип (порт. «casacos de malha» — кардигани, а не куртки).
"""
from __future__ import annotations

SECTIONS = ["Жінки", "Чоловіки"]

TYPES: list[tuple[str, tuple[str, ...]]] = [
    ("Джинси", ("джинс", "jeans", "vaquer", "ganga")),
    ("Штани", ("штан", "trousers", "hose", "pantal", "calças")),
    ("Куртки / пальта", ("куртк", "пальт", "пухов", "верхній одяг", "jacket", "coat", "puffer", "jacke", "mäntel", "mantel",
                         "chaquet", "abrigo", "cazadora", "plumífer", "casaco", "blusão", "blusões", "parka", "!malha")),
    ("Светри / трикотаж", ("светр", "трикотаж", "в’язан", "кардиган", "джемпер",
                           "jumper", "cardigan", "knitwear", "sweater", "pullover", "strick",
                           "jersey", "jersé", "punto", "cárdigan", "malha", "camisola")),
    ("Світшоти / худі", ("світшот", "cвітшот", "светшот", "худі", "sweatshirt", "hoodie", "sudadera")),
    ("Футболки / топи", ("футбол", "топ", "лонгслів", "поло", "t-shirt", "top", "longsleeve", "long sleeve",
                         "langärm", "polo", "camiseta")),
    ("Сорочки / блузки", ("сорочк", "блузк", "^shirts", "overshirt", "hemd", "bluse", "^camisa", "blusa", "sobrecamisa")),
    ("Сукні", ("сукн", "dress", "kleid", "vestido")),
    ("Спідниці", ("спідниц", "skirt", "röck", "falda", "saia")),
    ("Шорти", ("шорт", "shorts", "bermuda", "calções")),
    ("Піджаки / блейзери", ("піджак", "блейзер", "blazer", "americana")),
    ("Взуття", ("взутт", "shoes", "schuhe", "zapato", "calzado", "sapato", "calçado")),
]

# Категорії «усе зі знижкою»
SALE_WORDS = ("розпродаж", "спеціальна пропозиція", "special offer", "special prices", "exklusives angebot", "sale", "rebajas", "saldos")

# Категорії, які не беремо, навіть якщо слово збіглось (Strumpfhosen ≠ Hosen)
EXCLUDE = ("socken", "strumpf", "unterwäsche", "business", "шкарпет", "білизн",
           "calcetin", "meias", "ropa interior", "roupa interior", "lencer")

ALL_WORDS = tuple(w for _, ws in TYPES for w in ws if not w.startswith("!")) + SALE_WORDS


def name_matches(name: str, words: tuple[str, ...]) -> bool:
    n = name.strip().lower()
    if any(x in n for x in EXCLUDE):
        return False
    if any(w.startswith("!") and w[1:] in n for w in words):
        return False
    for w in words:
        if w.startswith("!"):
            continue
        if w.startswith("^"):
            if n.startswith(w[1:]):
                return True
        elif w in n:
            return True
    return False
