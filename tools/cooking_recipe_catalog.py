#!/usr/bin/env python3
"""Development-only: reads the cooking tables of the local CUSA10454 1.00 boot image and prints the recipe catalog.

    python tools/cooking_recipe_catalog.py [--image build/image/v1.03/boot.bin] [--markdown | --check]

--markdown prints the tables used by docs/COOKING_RECIPES.md; --check compares the names, camp lists, bonuses and boss
gates of src/ai_cooking_recipes.c with the image and the English ItemList sheet. Not used at runtime."""
import argparse
import json
import unicodedata
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PARAMS, PARAM_STRIDE, PARAM_COUNT, FIRST_ITEM = 0xBDA4D0, 0x54, 40, 113
CAMP_TABLES = (("A", 0xBDB1F0, 15), ("B", 0xBDB580, 13), ("C", 0xBDB890, 17))
CAMP_STRIDE = 0x3C
PAN_TEXT, POT_TEXT = 660, 700
# Boss ingredient gates read from the camp's gate functions (0x37bda0, 0x37c540): item -> (round, required route).
BOSS_GATES = {119: (7, 2), 121: (8, 2), 123: (8, 1), 127: (6, 1), 129: (0, 2), 132: (1, 1), 139: (3, 1), 142: (4, 1),
              143: (4, 1), 147: (5, 2), 150: (6, 1), 151: (6, 2)}
# The regular ingredient a boss ingredient replaces (the replacement function at 0x37bda0, keyed by the regular item).
REPLACES = {119: 118, 121: 120, 123: 122, 127: 149, 129: 128, 132: 131, 139: 138, 142: 141, 143: 144, 147: 146,
            150: 152, 151: 152}
LEVEL_QUALITY = {1: 0.2, 2: 0.6, 3: 1.0, 4: 0.3}


def read_boot_image(path):
    data = Path(path).read_bytes()
    if data[:8] != b"DCPBOOT1":
        raise SystemExit("not a DCPBOOT1 image: %s" % path)
    q = lambda i: struct.unpack_from("<Q", data, 8 + 8 * i)[0]
    size, segments, relocations, imports = q(0), q(2), q(3), q(4)
    pos = 8 + 8 * 6 + 8 * 5
    modules = struct.unpack_from("<Q", data, pos)[0]
    pos += 8 + modules * 7 * 8
    bindings = struct.unpack_from("<Q", data, pos)[0]
    pos += 8 + (bindings * 3 + segments * 3) * 8
    pos += imports * 128 + relocations * 32
    return data[pos:pos + size]


def fold(text):
    return unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode("ascii")


def load_names(sheet):
    entries = json.loads(Path(sheet).read_text(encoding="utf8"))["entries"]
    return {e["index"]: (e["en"] or "").strip() for e in entries}


def read_foods(image):
    foods = {}
    for i in range(PARAM_COUNT):
        w = struct.unpack_from("<21i", image, PARAMS + i * PARAM_STRIDE)
        if w[0] != i:
            raise SystemExit("food record %d has index %d" % (i, w[0]))
        foods[FIRST_ITEM + i] = {
            "value": w[1], "flag": w[6], "bonus": (tuple(w[2:6]), tuple(w[7:11])), "frames": tuple(w[12:15]),
            "spawn": w[15], "season": struct.unpack_from("<5f", image, PARAMS + i * PARAM_STRIDE + 0x40)}
    return foods


def read_camps(image):
    return {name: [struct.unpack_from("<2i", image, base + i * CAMP_STRIDE) for i in range(count)]
            for name, base, count in CAMP_TABLES}


def pct(block):
    return "%d/%d/%d/%d" % tuple(v // 100 for v in block)


def markdown(foods, camps, names):
    out = []
    for camp, records in camps.items():
        out.append("### Camp %s\n" % camp)
        out.append("| Ingredient | Item | Frying pan dish (cookware 0, 3) | Pan HP/ATK/DEF/SCORE % | Cooking pot dish (cookware 1, 2) | "
                   "Pot HP/ATK/DEF/SCORE % | Native score | L1/L2/L3 frames | Wait (+0x3c) | Boss gate (round, route) | Seasoning x (Salt, Garlic, Sake, Spices, Pepper) |")
        out.append("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |")
        for item, _gate in records:
            if item < 118:
                continue
            f = foods[item]
            gate = BOSS_GATES.get(item)
            out.append("| %s | %d | %s | %s | %s | %s | %d | %d/%d/%d | %d | %s | %s |" % (
                names[item], item, names[item + PAN_TEXT - FIRST_ITEM], pct(f["bonus"][0]),
                names[item + POT_TEXT - FIRST_ITEM], pct(f["bonus"][1]), f["value"], *f["frames"], f["spawn"],
                "round %d, route %d" % gate if gate else "none", " ".join("%.1f" % m for m in f["season"])))
        seasonings = [names[i] for i, _ in records if i < 118]
        out.append("\nSeasonings in this camp: %s.\n" % ", ".join(seasonings))
    return "\n".join(out)


def check(foods, camps, names):
    source = (ROOT / "src" / "ai_cooking_recipes.c").read_text(encoding="utf8")
    problems = []
    for item in range(118, 153):
        row = re.search(r"\{%d, \"([^\"]*)\", \"([^\"]*)\", \"([^\"]*)\", (\d+)" % item, source)
        if not row:
            problems.append("item %d is missing from kIngredients" % item)
            continue
        expected = tuple(fold(names[i]) for i in (item, item + PAN_TEXT - FIRST_ITEM, item + POT_TEXT - FIRST_ITEM))
        if row.groups()[:3] != expected:
            problems.append("item %d names %s != %s" % (item, row.groups()[:3], expected))
        mask = sum(1 << i for i, c in enumerate(camps) if any(it == item for it, _ in camps[c]))
        if int(row.group(4)) != mask:
            problems.append("item %d camp mask %s != %d" % (item, row.group(4), mask))
    for item, (rnd, route) in BOSS_GATES.items():
        if "{%d, %d, %d, %d}" % (item, rnd, route, REPLACES[item]) not in source:
            problems.append("boss gate %d/%d/%d is missing from kBossGates" % (item, rnd, route))
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", default=str(ROOT / "build" / "image" / "v1.03" / "boot.bin"))
    parser.add_argument("--sheet", default=str(ROOT / "localization" / "en" / "sheets" / "ItemList.json"))
    parser.add_argument("--markdown", action="store_true")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    image = read_boot_image(args.image)
    foods, camps, names = read_foods(image), read_camps(image), load_names(args.sheet)
    if args.check:
        problems = check(foods, camps, names)
        print("\n".join(problems) if problems else "recipe metadata matches the image and the ItemList sheet")
        return 1 if problems else 0
    if args.markdown:
        print(markdown(foods, camps, names))
        return 0
    for item, f in foods.items():
        print(item, names[item], f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
