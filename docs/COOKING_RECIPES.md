# Cooking recipes

The recipe data AI Companion Cooking plans with: every ingredient, dish, bonus, seasoning multiplier and boss gate of the
three Cooking Camps. [AI_COOKING.md](AI_COOKING.md) explains how the companions use it.

Evidence tags used in both documents:

- **Verified native**: read from the game's tables or code (CUSA10454 1.00 image) or seen in a capture.
- **External**: stated by a public guide; a reference, never a specification.
- **AI strategy**: a decision of the companions' planner, not a game mechanic.
- **Unverified**: assumed or unknown.

The tables below are produced by `python tools/cooking_recipe_catalog.py --markdown` from the local image and the English
`ItemList` sheet; `--check` compares them with `src/ai_cooking_recipes.c` and runs in `tools\test.ps1 -CookingCamp`.

## Totals

| | Count |
| --- | --- |
| Seasonings | 5 (Salt, Garlic, Sake, Spices, Pepper), 3 in each camp |
| Ingredients | 35 distinct items (Camp A 12, Camp B 10, Camp C 14; Barracuda is in A and C) |
| Dishes | 70 (each ingredient has a frying-pan dish and a cooking-pot dish) |
| Boss ingredients | 12, so 24 dishes |
| Food records in the game's table | 40 (indices 0-4 seasonings, 5-39 ingredients; item id = 113 + index) |

## How the game builds a dish

All **verified native** unless tagged.

**Food record** (0x54 bytes at image offset 0xbda4d0, 40 records; the item table at 0xbdbc90 maps item to record):

| Offset | Meaning |
| --- | --- |
| +0x00 | record index (item - 113) |
| +0x04 | score value of the dish; the score the game adds at the third bite is `value x quality`. It equals the "completion score" of the 2013 4Gamer table for all 35 ingredients |
| +0x08..+0x14 | frying-pan block: HP, ATK, DEF, SCORE in hundredths of a percent |
| +0x18 | a flag whose meaning is **unverified** (set for items 118, 127, 139, 141, 149 and 5 more); it is not "boss" |
| +0x1c..+0x28 | cooking-pot block, same order |
| +0x30, +0x34, +0x38 | frames of cooking levels 1, 2 and 3 |
| +0x3c | frames the food object waits before leaving its first step (code 0x38f083): **verified** as the respawn wait (capture 697: a replacement of an item with +0x3c = 700 / 1500 / 2500 / 4000 became pickable after 733 / 1532-1535 / 2535 / 4032 frames, i.e. the record's wait plus about 32; the guides say it grows with the stat gain, 9999 for Red Dragon). A respawned unit sits in state 11 for that time, then 0xa4 |
| +0x40..+0x50 | quality multiplier of each of the five seasonings (1.1 to 1.4) |

**Cookware kind**: the cookware placing the food stores its kind on the food (0x3836f0): cookware 0 and 3 use the
frying-pan block and the dish names `ItemList[660 + record]`; cookware 1 and 2 use the cooking-pot block and
`ItemList[700 + record]`.

**Quality**, computed when the dish is served (0x389f39..0x38a2a6) and stored on the food (capture 693: every dish the
player lifted at level 4 stored 0.3 and scored exactly `value x 0.3`, for example 4500 x 0.3 = 1350):

```
quality = levelMultiplier[cooking level when lifted] x product of seasoning multiplier of each DISTINCT seasoning applied
levelMultiplier: level 1 = 0.2, level 2 = 0.6, level 3 = 1.0, level 4 = 0.3   (table at 0x74c860)
```

The cookware keeps one bit per seasoning type (0x38ebe1), so applying the same seasoning twice adds nothing; different
seasonings multiply. Each accepted seasoning also pays +50 score (seen for three distinct seasonings; a repeat was not captured). The level is a count: a dish needs about 180 frames
to reach level 1, then each level lasts the table time or ends early at a stir (levels 1 and 2 only), and level 3
always runs its full time before level 4. **Level 3 is the well-cooked state; level 4 is overcooked.**

**Bites** (0x38c1d2..0x38c940): a dish has 3 bites. At the first bite the game applies the HP block, at the second the
ATK and DEF blocks, at the third the SCORE block and adds `value x quality` to the score. Each applied percentage is
`trunc(block / 100 x quality + 0.45)` and is shown by the buff display message.

**Boss gates**: scene data holds, for each of nine dungeon rounds, a route value and a flag. A boss ingredient replaces
one regular ingredient when its round was cleared on the listed route (function 0x37bda0; the gates are in
`kBossGates`). The Barracuda gate (round 6, route 1) is the replacement of Salt Pork in camp C; how camp A treats the
Barracuda that is also in its list is **unverified**.

| Boss ingredient | Round, route | Replaces | Camp |
| --- | --- | --- | --- |
| Kraken | 0, 2 | Lobster | A |
| Minotaur Tongue | 1, 1 | Wild Boar Meat | B |
| Harpy Egg | 3, 1 | Snake Meat | B |
| Sliced Myconid | 4, 1 | Potato | C |
| Sliced Worm | 4, 1 | Smoked Beast Meat | C |
| Demon Heart | 5, 2 | Scorpion | C |
| Barracuda | 6, 1 | Salt Pork | C |
| Wyvern Meat | 6, 1 | Chicken | C |
| Red Dragon Meat | 6, 2 | Chicken | C |
| Chimera Meat | 7, 2 | Smoked Meat | A |
| Killer Rabbit Meat | 8, 2 | Rabbit Meat | A |
| Gazer Eye | 8, 1 | Salamander | A |

**Respawn** (verified): dropping an ingredient into a cookware respawns the same table record (item 0x38cdf0, sub 0xf), so
an unlocked ingredient is never used up; it reappears after its wait. A boss ingredient the camp does not spawn is
absent: the planner treats it as `NOT_UNLOCKED_BY_BOSS_OR_ROUTE`.

## Recipe tables

Columns: HP/ATK/DEF/SCORE are the **base** percentages before quality (quality multiplies them as above). Native score is
the dish value. Level frames are the level 1/2/3 times. The seasoning columns are the quality multiplier of each
seasoning for that ingredient (only the camp's three seasonings can be used).

### Camp A

| Ingredient | Item | Frying pan dish (cookware 0, 3) | Pan HP/ATK/DEF/SCORE % | Cooking pot dish (cookware 1, 2) | Pot HP/ATK/DEF/SCORE % | Native score | L1/L2/L3 frames | Wait (+0x3c) | Boss gate (round, route) | Seasoning x (Salt, Garlic, Sake, Spices, Pepper) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Salamander | 122 | Roasted Salamander | 10/1/1/1 | Diced Salamander Soup | 8/1/2/2 | 2000 | 300/300/640 | 700 | none | 1.3 1.3 1.3 1.1 1.1 |
| Gazer Eye | 123 | Deep-fried Gazer | 8/4/2/8 | Gazer Soup | 8/2/4/8 | 5000 | 640/640/300 | 2500 | round 8, route 1 | 1.2 1.4 1.2 1.1 1.1 |
| Mussels | 126 | Paella with Mussels | 10/1/2/2 | Mussels Bouillabaisse | 10/2/1/2 | 2000 | 420/420/420 | 1500 | none | 1.2 1.2 1.4 1.1 1.1 |
| Herring | 124 | Deep-fried Herrings | 8/2/1/1 | Herring Soup | 8/1/1/2 | 1500 | 300/300/640 | 700 | none | 1.4 1.2 1.2 1.1 1.1 |
| Oyster | 125 | Sauteed Oysters | 6/1/2/3 | Oyster Stew | 8/2/1/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.3 1.3 1.1 1.1 |
| Lobster | 128 | Lobster Thermidor | 6/2/2/3 | Lobster Soup | 8/3/1/2 | 3500 | 420/420/420 | 1500 | none | 1.4 1.2 1.2 1.1 1.1 |
| Kraken | 129 | Deep-fried Kraken | 20/3/7/4 | Kraken Cacciatore | 20/7/3/4 | 8000 | 640/640/300 | 4000 | round 0, route 2 | 1.4 1.2 1.2 1.1 1.1 |
| Smoked Meat | 118 | Ham Steak | 10/2/2/2 | Ham Soup | 8/1/3/1 | 2000 | 300/300/640 | 700 | none | 1.3 1.3 1.3 1.1 1.1 |
| Chimera Meat | 119 | Chimera Steak | 20/6/2/4 | Chimera Pot Roast | 20/2/6/5 | 8000 | 420/420/420 | 4000 | round 7, route 2 | 1.2 1.2 1.4 1.1 1.1 |
| Rabbit Meat | 120 | Seared Hare | 8/2/3/2 | Rabbit Stew | 8/3/2/2 | 3500 | 420/420/420 | 1500 | none | 1.2 1.4 1.2 1.1 1.1 |
| Killer Rabbit Meat | 121 | Killer Rabbit Filet | 14/2/5/4 | Killer Rabbit Royale | 14/5/2/4 | 8000 | 640/640/300 | 4000 | round 8, route 2 | 1.2 1.2 1.4 1.1 1.1 |
| Barracuda | 127 | Barracuda Meunière | 10/4/2/2 | Creamy Barracuda Stew | 10/2/4/2 | 4500 | 420/420/420 | 1500 | round 6, route 1 | 1.2 1.4 1.2 1.4 1.1 |

Seasonings in this camp: Sake, Salt, Garlic.

### Camp B

| Ingredient | Item | Frying pan dish (cookware 0, 3) | Pan HP/ATK/DEF/SCORE % | Cooking pot dish (cookware 1, 2) | Pot HP/ATK/DEF/SCORE % | Native score | L1/L2/L3 frames | Wait (+0x3c) | Boss gate (round, route) | Seasoning x (Salt, Garlic, Sake, Spices, Pepper) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Harpy Egg | 139 | Harpy Egg Omelette | 20/1/4/4 | Harpy Egg Drop Soup | 20/4/1/4 | 8000 | 640/640/300 | 2500 | round 3, route 1 | 1.4 1.1 1.2 1.1 1.2 |
| Snake Meat | 138 | Grilled Snake | 8/3/2/1 | Snake Stew | 8/2/2/2 | 3500 | 420/420/420 | 1500 | none | 1.2 1.1 1.2 1.1 1.4 |
| Cabbage | 135 | Stuffed Cabbage | 10/2/1/2 | Cabbage Soup | 10/1/2/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.1 1.3 |
| Bat | 134 | Stir-fried Bat | 6/1/2/6 | Bat Soup | 6/2/1/6 | 2000 | 420/420/420 | 1500 | none | 1.2 1.1 1.2 1.1 1.4 |
| Escargot | 133 | Escargot | 8/1/1/3 | Snail Soup | 10/1/1/2 | 1500 | 300/300/640 | 1500 | none | 1.3 1.1 1.3 1.1 1.3 |
| Pea | 130 | Pea Croquettes | 10/2/1/2 | Pea Potage | 8/1/2/3 | 2000 | 420/420/420 | 1500 | none | 1.4 1.1 1.2 1.1 1.2 |
| Carrot | 137 | Sauteed Carrots | 8/2/1/2 | Carrot Soup | 10/1/2/1 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.1 1.3 |
| Green Onion | 136 | Onion Rings | 10/1/1/2 | Onion Soup | 8/1/2/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.1 1.3 |
| Wild Boar Meat | 131 | Boar Piccata | 12/2/3/2 | Slow-cooked Boar Stew | 12/3/2/2 | 3500 | 420/420/420 | 1500 | none | 1.2 1.1 1.4 1.1 1.2 |
| Minotaur Tongue | 132 | Sauteed Minotaur Tongue | 20/7/2/4 | Stewed Minotaur Tongue | 20/2/7/4 | 8000 | 640/640/300 | 3000 | round 1, route 1 | 1.2 1.1 1.4 1.1 1.2 |

Seasonings in this camp: Sake, Spices, Salt.

### Camp C

| Ingredient | Item | Frying pan dish (cookware 0, 3) | Pan HP/ATK/DEF/SCORE % | Cooking pot dish (cookware 1, 2) | Pot HP/ATK/DEF/SCORE % | Native score | L1/L2/L3 frames | Wait (+0x3c) | Boss gate (round, route) | Seasoning x (Salt, Garlic, Sake, Spices, Pepper) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Smoked Beast Meat | 144 | Smoked Beast Cutlet | 10/1/3/2 | Hearty Meat Soup | 10/3/1/2 | 3500 | 420/420/420 | 1500 | none | 1.2 1.1 1.4 1.2 1.1 |
| Sliced Worm | 143 | Julienned Sauteed Worms | 8/3/2/3 | Gelatinous Worm Soup | 10/2/3/2 | 3500 | 420/420/420 | 1500 | round 4, route 1 | 1.4 1.1 1.2 1.2 1.1 |
| Wyvern Meat | 150 | Wyvern Steak | 16/2/6/3 | Stewed Wyvern Soup | 16/6/2/3 | 4500 | 420/420/420 | 1500 | round 6, route 1 | 1.4 1.1 1.2 1.2 1.1 |
| Red Dragon Meat | 151 | Red Dragon Steak | 34/18/10/15 | Red Dragon Stew | 34/10/18/15 | 15000 | 640/640/300 | 9999 | round 6, route 2 | 1.2 1.1 1.2 1.4 1.1 |
| Chicken | 152 | Roasted Chicken | 12/2/4/4 | Chicken Soup | 12/4/2/4 | 4500 | 640/640/300 | 3000 | none | 1.4 1.1 1.2 1.2 1.1 |
| Wheat | 145 | Toasted Bread | 8/1/2/2 | Macaroni Soup | 8/2/1/2 | 2000 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.3 1.1 |
| Scorpion | 146 | Deep-fried Scorpion | 10/1/3/1 | Scorpion Soup | 8/3/1/2 | 3500 | 420/420/420 | 1500 | none | 1.2 1.1 1.4 1.2 1.1 |
| Demon Heart | 147 | Sauteed Demon Heart | 20/9/3/4 | Demon Heart Soup | 20/3/9/4 | 10000 | 640/640/300 | 4000 | round 5, route 2 | 1.2 1.1 1.2 1.4 1.1 |
| Potato | 141 | French Fries | 8/1/2/1 | Potato Potage | 6/2/1/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.3 1.1 |
| Sliced Myconid | 142 | Sauteed Myconid | 12/3/1/9 | Myconid Soup | 12/1/3/9 | 4500 | 640/640/300 | 2500 | round 4, route 1 | 1.2 1.1 1.2 1.4 1.1 |
| Bean | 148 | Fried Beans | 8/3/3/3 | Bean Soup | 10/3/3/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.3 1.1 |
| Salt Pork | 149 | Roast Ham Steak | 10/1/3/2 | Roast Ham Soup | 10/3/1/2 | 3500 | 640/640/300 | 3000 | none | 1.2 1.1 1.4 1.2 1.1 |
| Barracuda | 127 | Barracuda Meunière | 10/4/2/2 | Creamy Barracuda Stew | 10/2/4/2 | 4500 | 420/420/420 | 1500 | round 6, route 1 | 1.2 1.4 1.2 1.4 1.1 |
| Enoki | 140 | Grilled Enoki Mushrooms | 8/1/2/2 | Enoki Mushroom Soup | 8/2/1/2 | 1500 | 300/300/640 | 700 | none | 1.3 1.1 1.3 1.3 1.1 |

Seasonings in this camp: Sake, Salt, Pepper.


## Best dishes

By native base bonuses at quality 1.0 (level 3, no seasoning). No dish is best for everyone: the planner weighs the
recipient's estimated bonuses, the time left and the profile (see [AI_COOKING.md](AI_COOKING.md)).

| Camp | HP | Attack | Defense | Score | Highest total |
| --- | --- | --- | --- | --- | --- |
| A, all | Deep-fried Kraken, Kraken Cacciatore, Chimera Steak (20) | Kraken Cacciatore (7), Chimera Steak (6) | Deep-fried Kraken (7), Chimera Pot Roast (6) | Deep-fried / soup Gazer (8) | Deep-fried Kraken, Kraken Cacciatore (34) |
| A, common | Roasted Salamander, Paella with Mussels (10) | Barracuda Meuniere (4) | Creamy Barracuda Stew (4) | Sauteed Oysters, Lobster Thermidor (3) | Barracuda dishes (18) |
| B, all | Harpy Egg dishes, Minotaur Tongue dishes (20) | Sauteed Minotaur Tongue (7) | Stewed Minotaur Tongue (7) | Stir-fried Bat, Bat Soup (6) | Minotaur Tongue dishes (33) |
| B, common | Boar Piccata, Slow-cooked Boar Stew (12) | Grilled Snake, Boar Stew (3) | Boar Piccata (3) | Stir-fried Bat, Bat Soup (6) | Boar dishes (19) |
| C, all | Red Dragon Steak and Stew (34) | Red Dragon Steak (18) | Red Dragon Stew (18) | Red Dragon dishes (15) | Red Dragon dishes (77) |
| C, common | Roasted Chicken, Chicken Soup (12) | Chicken Soup (4) | Roasted Chicken (4) | Roasted Chicken, Chicken Soup (4) | Chicken dishes (22) |

Balanced dishes (the largest smaller of Attack and Defense): Camp A Deep-fried Kraken and Kraken Cacciatore, camp B
Boar Piccata (common) or Minotaur Tongue (boss), camp C Red Dragon dishes or Bean Soup (common).

Quality changes the ranking: with every seasoning of the camp the product of multipliers is 1.4 to 1.9, which is why
the planner counts seasonings in a recipe's expected quality, and a dish lifted at level 4 is worth 0.3 of one lifted at
level 3.

## Differences from the public guides

The 4Gamer table (2013, original release) was compared with the native values for all 35 ingredients:

- The native **score value** equals the guide's completion score for 35 of 35 ingredients.
- The native **bonus blocks** equal the guide's dish stats in only 1 of 70 dishes. Examples (guide, native):
  Red Dragon Steak 35/18/10/15 against 34/18/10/15; Kraken fried 20/3/8/4 against 20/3/7/4; Demon Heart sauteed
  20/8/2/4 against 20/9/3/4; Sliced Myconid 20/2/2/10 against 12/3/1/9; Wyvern Meat 8/2/2/2 against 16/2/6/3; Chicken
  roast 15/3/5/4 against 12/2/4/4. The Pro tables differ from the PS3 data, so the guides' numbers must not be used for
  planning. The pan carries the "fried" dish (Attack or Defense as the guide describes it) and the pot the "stew".
- The seasoning multipliers (1.1 to 1.4) and which seasoning is best per ingredient agree with the guide where it lists
  them (Kraken 1.4 Salt, Gazer 1.4 Garlic, Red Dragon 1.2/1.2 Salt and Sake).
- Guides say used ingredients reappear after a wait that grows with the stat gain: consistent with the +0x3c values.
- Guides say stirring shortens the dish, burnt food is worse, and best timing gives more points: consistent with the
  level multipliers above (the guides do not give the 0.2 / 0.6 / 1.0 / 0.3 values).
- The guide's remark that a dish is done when the stir mark disappears matches the stir control being offered only below
  level 3; the best lift time is level 3, not "when the mark disappears and later".

## Unresolved

- How the game accumulates and caps eaten bonuses (the buff application site was not located). The AI therefore counts
  bonuses as **estimates**.
- The meaning of the record flag at +0x18, and the camp A Barracuda gate.
- Labyrinth of Chaos camps: **external** sources say the camp appears after every floor without boss ingredients; not
  verified locally, and the camp variant of the Labyrinth has not been captured.
- A lift at level 3 for a companion's click is **verified** (capture 697, camps A and B). A lift right after a seasoning
  was consumed produced the station click without the lift in two cases; the companions wait for the cookware to settle.
  Lifting at level 2 was never attempted.

## Measured cooking times (capture 697)

Level times are the record's three frame values; a stirred level ends about 170 frames after it starts (84 to 178
measured), an unstirred one at its table time, and level 3 always runs fully. Time from placing to level 3 for dishes
with no seasoning held back: 420 / 420 levels, no stir 1013-1037 (180 + 420 + 420 = 1020); 300 / 300 levels, no stir 775
(780); two stirs 508-549 (180 + 2 x 170 = 520); one stir 730-911. The companions' estimator uses these as its best (two
stirs), expected (the share of stirs actually taken) and conservative (no stir) times; the planner, the telemetry and the
tests use the same numbers.

## Sources

Read on 2026-12-02: 4Gamer "ドラゴンズクラウン データ攻略: キャンプ" (https://www.4gamer.net/games/134/G013480/FC20130716004/),
Ludo.guide cooking summary (https://www.ludo.guide/guide/dragons-crown/cooking-dccoo). The Fandom Camp page
(https://dragons-crown.fandom.com/wiki/Camp), the GameFAQs cooking guide and the atwiki page could not be fetched
(HTTP 402, 403 or a challenge page); only search snippets of the last two were seen and are not relied on.
