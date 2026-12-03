# AI Companion Cooking

AI companions cook at the Cooking Camp through their own native cursors. The game performs every pickup, placement,
seasoning, stir, removal, serving, eating, score and buff; a companion only moves its cursor and presses and releases the
camp confirm. Nothing advances in a companion's flow until the game's own state shows the result.

Status: CUSA10454 1.00 (US), offline camps only, Off by default (Launcher Gameplay page and F1 Gameplay page, a single
On/Off option). The telemetry below is `DEBUG_SAULO` output in the local log and capture file; nothing is sent anywhere.

Legend: **[verified]** read from the game's code or data, or seen in a capture. **[external]** stated by a public guide.
**[strategy]** a decision of the companions' planner, not a game mechanic. **[hypothesis]** implemented, not yet seen in
gameplay. **[unknown]** not established. Recipe data and formulas are in [COOKING_RECIPES.md](COOKING_RECIPES.md).

## Feature overview

The feature is automatic. Companions use the original camp objects: the cursor, the ingredients and seasonings on the
table, the four cookware, the stir and remove controls, the plates, and the game's own eating, score and buff code. It
never creates food, bonuses, score or quality, never writes a native value, never spawns or unlocks an ingredient, never
pauses or speeds up the camp timer, and never touches the save. It only chooses what to cook and where to put the cursor.

A companion behaves like a player who knows the mechanics: it reads which ingredients exist right now, scores each
ingredient on each kind of cookware against the recipient's needs and the time left, seasons with distinct seasonings,
stirs at the moments the game allows, lifts the dish while it is well cooked, serves a plate that is free, and starts
over. When the best ingredient is missing it immediately ranks the next best one.

Added in DCP-C8F461: a guaranteed Gourmet Cook in every camp, native recipe knowledge, a transparent recipe scoring layer,
multi-seasoning, lifting at the well-cooked level (level 3, see below), recipe telemetry and the extended camp report.

Added in DCP-6A3F82 after real camps A and B (capture 697): bounded targeting with persistent per-object failure memory, a
corrected plate-state reading that fixes the meal distribution, the Gourmet Cook's first pick of the recipes, seasoning
that never costs the dish its quality, per-dish lift recovery, realistic (expected and conservative) preparation
estimates, a session reset and the telemetry that records all of it. See "Targeting failures and recovery" onward.

## Profile assignment

There are exactly six profiles: Traditional Cook, Host Helper, Multitasking Cook, Gourmet Cook, Party Support and Fast
Cook. At the first frame of each camp the eligible seats are the CPU companions only (not human, remote or empty; any
seats, contiguous or not). The assignment is:

1. one eligible companion, chosen at random, is the **Gourmet Cook**; where a camp has more than one companion the choice
   avoids the companion that was the Gourmet Cook in the previous camp;
2. the other companions receive different profiles drawn at random from the other five, never a duplicate, avoiding the
   profile the seat had in the previous camp where the spare profiles allow;
3. the assignment lasts the whole camp.

Examples: one companion at seat 2 is the Gourmet Cook. Two companions at seats 1 and 3: seat 1 Host Helper, seat 3
Gourmet Cook. Three companions: seat 1 Fast Cook, seat 2 Gourmet Cook, seat 3 Party Support; in the next camp seat 1
Gourmet Cook, seat 2 Multitasking Cook, seat 3 Traditional Cook. With three companions there are 3 x 5 x 4 = 60 ordered
assignments, each with exactly one Gourmet Cook (the unrestricted six-profile assignment of the first version allowed
120 and sometimes no Gourmet Cook; this task replaced it).

Randomness never uses the game's RNG: each camp has a session seed; the assignment uses stream `0x5eed` of it and every
companion has its own stream (seed, seat) for every later choice. `DCP_DEBUG_SAULO_AI_COOKING_SEED` (decimal or `0x`)
fixes the seed, which reproduces the assignment and the planning choices as far as the game's own state (which
ingredients exist, what the player does) is the same.

## Profile strategies

Every profile follows an ordered flow of steps (`src/ai_cooking_profiles.c`, table in the implementation notes below) and
shares one recipe planner (next sections). What differs is the weights, the seasoning appetite, who is served and the
rhythm. Weights are in `kWeights` of `src/ai_cooking_recipes.c`; the unit is "points" (see Intelligent selection).

| Profile | Recipe preference | Seasonings (first / each more, up to) | Recipient | Rhythm |
| --- | --- | --- | --- | --- |
| Traditional Cook | balanced bonuses (balance 1.0), consistent, no rarity bonus, avoids repeating the previous dish | always / 55 %, up to 2 | companions first | slow reactions, long settles, 15 % pauses |
| Host Helper | strong recipient need (0.8), Attack/Defense over Score, small rarity bonus | 60 % / 40 %, up to 2 | the player first, never forces eating, never waits for the player's plate | medium |
| Multitasking Cook | throughput: higher time (0.12/s), travel (2.0) and contention (8) costs; second dish only when a cookware is genuinely spare | 40 %, 1 | companions, closest dish first | fast, no pauses |
| Gourmet Cook | highest total benefit, Score weight 1.5, native score value weight 1.0, rarity bonus 0.5, narrow tie band (8 %), low time and travel costs | always / 90 %, up to 3 | companions | careful: long settles, 20 % pauses |
| Party Support | strongest recipient need (0.9), balance 0.4; picks the recipient first | 55 % / 35 %, up to 2 | the least fed participant, re-evaluated before serving | medium |
| Fast Cook | benefit divided by preparation time (`score = benefit x 10 / (seconds + 8)`), travel 1.5 | 30 % only with at least 2400 frames left, 1 | the nearest free plate | very fast reactions, no pauses |

All profiles: ingredient choice by recipe score, cookware by the same score, seasoning during the cooking wait, stirring at
every verified opportunity (cookware waiting in state 0 at level 1 or 2), lifting at level 3, serving a free plate,
repeat. Late in the camp each profile stops starting dishes that cannot finish (Timer), finishes what it has and lets
the native eating happen. Recovery and fallback behaviour is in the implementation notes (Coordination and recovery).

**Gourmet Cook** in detail: it inspects every ingredient currently on the table, scores both cookware kinds, prefers
high-value and rare ingredients when the score says so, plans up to three distinct seasonings (the order is the best
multiplier first), stirs, keeps the dish in the cookware at level 3 only while a further seasoning still fits before the
dish stops being perfect, lifts it, serves it and reevaluates every recipe before the next dish. It is not tied to one
dish: comparable recipes rotate. It does not wait for a missing rare ingredient and never picks an ingredient that is not
on the table. At the start of a camp it evaluates and reserves its recipe before the other companions (next sections).

## Intelligent selection

One planner (`plan_recipe` in `src/ai_cooking.c`, scoring in `src/ai_cooking_recipes.c`) serves every profile. It scores
every pair of an available ingredient object and a usable cookware, and never changes what the game computes.

**Candidates** (all from native state): an ingredient object that is idle and placed, not reserved by another companion,
not under the player's cursor and not recently failed; a cookware that is empty and cleaned up, not reserved, not under
the player's cursor and not used by the companion's other dish. Each rejection is recorded.

**Per candidate** (`ai_cook_evaluate_recipe`): the expected quality is the level-3 multiplier (1.0) times the multiplier of
the best distinct seasonings the profile wants and the table holds; the expected bonuses are the native formula
`trunc(block / 100 x quality + 0.45)` of that cookware's block; the recipient is the planned one or the one the profile
would serve. Then:

```
useful[k]  = bonus[k] x ((1 - need) + need x needFactor(k, recipient's estimated bonus k))   k = HP, ATK, DEF, SCORE
benefit    = sum(weight[k] x useful[k]) + balance x min(useful ATK, useful DEF) + valueWeight x nativeValue/1000 x quality
benefit   *= 1 + rarity (special ingredient)         benefit *= 1 - variety x min(earlier dishes of this item in the camp, 4)
score      = benefit - seconds x prepSeconds - travel x units/100 - contention x companions planning the same item
             (Fast Cook: benefit x 10 / (prepSeconds + 8) - travel term)
needFactor = 1 / (1 + estimated/reference), reference HP 40, ATK 20, DEF 20, SCORE 30 points of percent
```

The need factor is a **[strategy]**: native accumulation and caps are unknown, so the more of a bonus a recipient is
estimated to hold the less a further point is worth. It is never presented as a native cap.

**Feasibility**: a candidate whose preparation (180 pick and place + ready time + 60 removal + 120 serving) plus the
profile's finish margin exceeds the camp time left is rejected, not ranked; a long recipe is therefore never started
with too little time, and with 70 s left a recipe that allows several seasonings is still available while with 20 s only
what fits is. The camp timer is only read. The ready time is the *expected* one and feasibility uses a hedged value one
third of the way to the conservative one (Realistic preparation estimates).

**Choice**: candidates within the profile's `spread` of the best score (8 % Gourmet, 10 % Fast, 15-20 % others) are
comparably useful and one is drawn from the companion's own stream; a clearly better recipe wins deterministically.
Different cookware of the same ingredient score alike unless the recipient's estimated Attack and Defense differ, so the
pan or the pot is picked by need, then travel and the companion's preferred cookware.

**Recipient needs**: `estimatedBonus[seat]` adds the expected bonuses of every dish a companion served to that seat
(**estimated**). When the third bite of a dish is seen, the formula is applied to the quality the game stored on the
food and reported as **derived**, never as the game's buff value (the buff display messages are not parsed). Unknown
and capped bonuses are not modelled.

**Fallback**: while planning, the best recipe of the camp's boss ingredients that is not available is evaluated too. If it
would have scored higher the companion records `RARE_INGREDIENT_UNAVAILABLE` (once per item and camp, with the reason)
and `RECIPE_FALLBACK`, and cooks the best available recipe. Common-only camps work the same: the companion cooks the best
common recipe and is never idle for a missing rare ingredient.

## Ingredient availability

**Why boss ingredients are not always there** [verified]: each camp lists its ingredients in a static table; a boss
ingredient is spawned only when the scene data says its dungeon round was cleared on a given route, and it replaces one
regular ingredient (table in COOKING_RECIPES.md). A camp can therefore have all, some or none of them. Used ingredients
respawn: dropping one into a cookware respawns the same record, so an unlocked ingredient is never exhausted, only
briefly absent (the food record's wait, **[external]** longer for stronger food).

The planner classifies an ingredient only from what it can see:

| State | Established from |
| --- | --- |
| AVAILABLE | an idle, placed object that nobody reserves or touches |
| HELD_BY_HUMAN / HELD_BY_COMPANION | the object is held by that cursor |
| RESERVED | another companion's plan names it |
| RESPAWNING | the object is in its native spawning or appearing state |
| NOT_AVAILABLE_IN_THIS_CAMP | the item is not in this camp's static table |
| NOT_UNLOCKED_BY_BOSS_OR_ROUTE | a boss ingredient of this camp with no object |
| TEMPORARILY_UNAVAILABLE | an object exists but is not idle (for example under the player's cursor) |
| UNKNOWN | listed but absent for a reason the native data does not state (for example a regular ingredient replaced by a boss one) |

Labyrinth of Chaos camps: **[external]** camps after floors have no boss ingredients; not verified locally. The planner
needs nothing special because it only uses what is on the table.

## Seasoning and quality

Verified in the game's code and capture 693 (details and formulas in COOKING_RECIPES.md):

- Five seasonings exist (Salt, Garlic, Sake, Spices, Pepper); each camp offers three (A: Salt, Garlic, Sake; B: Salt, Sake,
  Spices; C: Salt, Sake, Pepper).
- Each ingredient has one multiplier per seasoning (1.1 to 1.4). Different seasonings **stack multiplicatively**; the same
  seasoning twice has no extra effect (one bit per type). The order does not matter. All three can be applied to one dish.
  Each accepted seasoning also pays +50 score. A seasoning can be accepted in the early levels and at level 3 (captured);
  acceptance at level 4 and on an empty cookware are not established.
- The dish's quality is `levelMultiplier x seasoning multipliers`, level multipliers 0.2 / 0.6 / 1.0 / 0.3 for levels 1 / 2 /
  3 / 4. **Level 3 is the well-cooked state; level 4 is overcooked.** The previous version lifted at level 4 (every dish
  stored 0.3; the human reference capture did the same); the companions now lift at level 3. **[verified]** in real
  camps A and B (capture 697): lifts at level 3 are accepted. A refused lift is handled per dish (Native removal timing);
  the whole camp only falls back to level 4 (`REMOVAL_LEVEL_FALLBACK`) when four lifts were refused and none was ever
  accepted.
- Stirring ends level 1 or 2 early (only while the cookware waits in state 0); level 3 always runs its full time.
- Overcooking: level 4 is reached when level 3 runs out. The planner leaves 150 frames of safety at level 3.

The Gourmet Cook seasons with distinct seasonings in the order of the dish's multipliers while the dish cooks, tracks
attempted, released and accepted seasonings separately (`SEASONING_APPLIED` on the game's consumption of the object,
`SEASONING_ACCEPTED` with the distinct-type result) and never repeats a type on a dish. Other profiles want fewer.

## Human cooperation

The player keeps full control; reservations exist only inside the planner.

- A companion never targets an ingredient or cookware the player's cursor is on, nor a dish the player placed, and never
  steals, removes, seasons or redirects the player's dish.
- If the player takes an ingredient a companion planned (or uses its cookware), the reservation is dropped on the next
  frame and the recipe is chosen again (`TARGET_REJECTED`, new `RECIPE_SELECTED`). The camp is never a competition.
- Plates: an occupied plate, a plate being eaten from, one in its cleanup after the last bite or one being served by
  another cursor is never a target; an empty plate is free in all of its three resting states (Recipient fairness). A
  companion does not wait indefinitely for the player's plate.
- Recipients: meals received and pending serves weigh against a plate (`300 x meals + 200 x others planning it`), so a seat
  with nothing is preferred; Host Helper serves the player first but never forces eating, and the player decides when
  to eat. Native fullness and class needs are not modelled.
- Cookware: a second dish needs a cookware beyond what the others and the player (while active) need.

## Recipe database

Every ingredient, dish, bonus and gate is in [COOKING_RECIPES.md](COOKING_RECIPES.md) with the best dishes per camp, the
differences from the public guides and the unresolved items.

## Targeting failures and recovery

**What went wrong in capture 697** [verified]: in camp A the Gourmet Cook chose Gazer Soup (ingredient unit 152) and then
circled the middle of the camp for 37 seconds (frames 3140 to 5398), re-selecting unit 152 every ten seconds. Unit 152 was
available (state 0xa4, idle) and stood at touch point (-394, 61). The cause was a **learned hover point**: when 152
spawned at frame 308 the game's hover word reported it for the player's cursor, which rested at (0, 0), and the executor
stored (0, 0) as the verified point for unit 152. Every attempt aimed at (0, 0), found a neighbouring ingredient there
(154, 132, 161), searched in rings around the wrong point and was reset by the ten-second watchdog, which also wiped the
list of avoided objects. Nothing was wrong with the recipe, the object or its lifecycle: the object was a valid candidate
and a reachable native object, but the executor held a wrong coordinate for it.

Fixes (**[strategy]**, all inside the companions; no native value is written):

- A hover is learned for an ingredient or seasoning only when it is positioned and the cursor is within 200 units of its
  touch point (captures show real hovers up to about 150 away). Learned points that fail that test are discarded.
- A learned point that did not produce the expected hover at the aim point is dropped once (`HOVER_POINT_DISTRUSTED`) and
  the object's own touch point is aimed at, before any search starts. The mismatch is judged after three frames at the
  aim point.
- The search around an aim point is bounded: 120 frames for an ingredient or seasoning (which stand where their touch
  point says), 330 for cookware and plates (whose point is only known once the hover has reported it), 240 for stations.
  `TARGET_SEARCH_STARTED` and `TARGET_SEARCH_EXHAUSTED` record it.
- When the budget runs out the target is marked **temporarily inaccessible** for this companion: 480, 960, 1920, then
  3600 frames for strikes 1, 2, 3 and more (`TARGET_TEMPORARILY_INACCESSIBLE`, `TARGET_REJECTION_HISTORY`). The history is
  per object (native unit id) and survives flow restarts, replans and the watchdog. It ends early only when the game
  changes the object: someone holds it, it moves or it is gone. A different unit of the same item stays available, so a
  recipe is never banned for one bad object; a recovered object is chosen again like any other.
- The planner then picks another ingredient (`TARGET_RESELECTED` records the replacement). If nothing useful exists the
  companion waits with zero stick input and re-evaluates every frame; its only movement while waiting is the plate survey
  that learns where the plates are, and that is suppressed while a dish needs a stir.
- Cookware and plates that could not be reached follow the same rule; a plate that could not be reached is skipped by the
  recipient ranking while it is marked. Repeated geometry failures of a station action back that action off instead of
  searching again.
- Stale input is cleared whenever an action ends, is deferred, times out or the camp stops (the executor builds the stick
  and button fresh every frame from the current action only). `EXCESS_TRAVEL` flags a trip longer than three times the
  direct distance plus 300 units.

## Recipient fairness and plate states

**What went wrong in capture 697** [verified]: camp A meals went Fighter 1, Sorceress 1, Elf 1, Wizard 8; camp B Wizard 6
of 10. A plate rests in state 0xa4 when empty, becomes 0 under a carried dish's cursor and **1 when that cursor leaves; it
returns to 0xa4 only after a meal** (state 6 to 0xa4). The reading "busy unless 0xa4 or 0" therefore classed every plate
that had been visited once as busy for the rest of the camp. Only the Wizard's plate, which the Wizard's own meals reset
every time, kept being eligible. The same misreading produced the "plate busy" serve failures: the state flickers 0 / 1 as
the cursor jitters over the plate, and a flicker was treated as a geometry problem.

Now an empty plate is free in 0xa4, 0 and 1. The reasons a plate is not a recipient are separated and logged by
`RECIPIENT_RANKING` for every participant (eligible or the reason, meals received, pending serves, estimated bonus,
bites still possible): *the meal is being eaten*, *food on it*, *cleanup pending after the last bite*, *reserved by another
companion*, *the player is serving it*, *unknown state*, *serving paused / unreachable recently*. A plate that becomes
occupied while a dish is carried towards it is a recipient problem, not geometry: `PLATE_BUSY_REPLAN` keeps the dish,
drops no movement history into a search and chooses another eligible plate at once; with none free the companion waits
without moving. Eligible plates rank by meals received (300 each), pending serves (200 each), never-fed bonus, the
recipient's estimated bonus (2 per percent point) and, near the end, the bites a meal served now can still deliver (the
first bite follows the fill by about 130 frames, then one every 64); a plate that cannot deliver a bite is a last resort,
and a plate that can deliver only some is still allowed. Host Helper still serves the player first; nobody forces the
player to eat or overwrites an occupied plate.

The game's own eating is untouched. Each plate holding food makes the game issue an eat request every 16 frames and a bite
follows every fourth request (capture 697: 122 requests, 22 bites for the Wizard in camp A, 8 meals): that is ordinary
native cadence, independent of the companion's flow, and the capture reports it separately as native eat messages
(`EAT_COMMAND_GENERATED`), confirmed bites (`EAT_OBSERVED`) and completed meals (`BONUS_OBSERVED`).

## Gourmet initial recipe priority

At the start of a camp the Gourmet Cook evaluates and reserves its first feasible recipe before the other companions make
their first reservations (a companion without a first plan waits at its reserve or select step; the human is never held).
The hold ends when the Gourmet has chosen, has found nothing feasible, or after 150 frames (`GOURMET_INITIAL_PRIORITY`).
Nothing stays reserved for the Gourmet afterwards: other companions choose their own available recipes immediately and may
cook any special ingredient the Gourmet did not take. The Gourmet's own initial reaction wait is 1 to 6 frames so the
hold is short. In capture 697 camp B the Elf (Fast) had taken Minotaur Tongue and the Sorceress Harpy Egg before the
Wizard (Gourmet) chose Stuffed Cabbage.

## Seasoning versus optimal quality

Quality is `levelMultiplier x seasoning multipliers` and level 4 is x0.3, so an optional seasoning never justifies an
overcooked dish: in camp B the Gourmet carried a seasoning while its dish reached level 3, applied it 464 frames later,
lifted at level 4 and served at an estimated 0.48 with three seasonings (a dish lifted at level 3 with one or two
seasonings scores about 1.2 to 1.4 for the same ingredient).

A seasoning cycle is: walk to the seasoning, pick it up (about 70 frames), walk to the cookware, press and release (about
110), then the game consumes the seasoning and the cookware settles (about 100 + 90 frames); a dish cannot be lifted before
that ends (the lift after a seasoning in transit produced the station click but no lift in capture 697). Before starting a
seasoning the companion computes that time from the real distances and starts only if it ends before the dish's
**deadline**: the rest of the way to level 3 (assuming stirs, the soonest case) plus the level-3 time less 150 frames of
safety, and it still leaves time to lift and serve before the camp ends. Otherwise the seasoning is skipped
(`SEASONING_SKIPPED_FOR_QUALITY`, with the needed and available frames) and the dish's seasoning plan ends. While a
seasoning is in hand the same check runs every frame; if it no longer fits the seasoning is put down on empty table, the
same release the flow already used for other carried objects, which the game accepts (capture 697: a dropped seasoning was
confirmed) (`SEASONING_CANCELLED`). If a drop is ever not confirmed the companion applies the seasoning instead of trying
again. Nothing writes the game's quality or seasoning flags. In practice short level-3 times (300 to 420 frames) leave no
room for a seasoning at level 3, so seasonings go on during levels 1 and 2; items with a 640-frame level 3 still allow one.

## Stirring

Capture 697: of 22 stir opportunities (levels 1 and 2 of 11 dishes) the companions took 10 in camp A; a dish with two
stirs was ready after 508 to 549 frames, one stir 730 to 911, none about 1013 to 1037 for 420-frame levels. Companions
were away searching, surveying plates or fetching a seasoning. Now, **[strategy]**: a dish on a stirrable level that has
not taken its stir keeps its companion from surveying plates; a seasoning pick that has not yet grasped anything is
deferred (`ACTION_DEFERRED`, no failure counted) when the cookware's stir window opens; stirs are never repeated (one
press per window, confirmed by the game's stirring state). When a level ends with the window open and no stir the capture
records `STIR_WINDOW_MISSED` with what the companion was doing and how far it was from the station. The native state-0
readiness check is unchanged.

## Native removal timing

The station click is accepted by the game's handler (sub 14) and the lift (sub 5) follows only when the cookware is
settled. Capture 697: three clicks produced sub 14 without sub 5; two of them came 25 and 32 frames after the game
consumed a seasoning, the third had no seasoning nearby (not explained). So:

- a lift waits while a seasoning is travelling to the dish and for 90 frames after the game consumed it;
- a refused lift is retried on the same dish after 45 frames; two refusals that were not next to a seasoning make that
  dish lift at level 4 (its quality is lost anyway), while other dishes keep lifting at level 3;
- the whole camp falls back to level 4 only after four such refusals when no level-3 lift was ever accepted;
- every dish records when level 3 was reached, how much of its window was left at the lift and the level it was lifted at
  (`OPTIMAL_REMOVAL_WINDOW`: `level3_reached`, `lifted`, `lift_refused`); the camp report counts lifts per level.

## Realistic preparation estimates

The estimate used to be 420 frames (180 to level 1 plus the best-case stirred levels of 120 each) and the dishes of capture
697 were ready after 508 to 1498. The level times come from the food record: a stirred level takes about 170 frames from
its start (measured 84 to 178), an unstirred one its table time, and level 3 always runs its full time. Unstirred a dish is
ready after `180 + L1 + L2` frames (420-frame levels: 1020, measured 1013 to 1037; 300-frame levels: 780, measured 775).
The delays above that came from seasonings held at level 3.

The companions now keep three numbers per dish: **best** (both stirs taken, `180 + 2 x min(L, 170)`, 520 for 300 to 420
frame levels, measured 508 to 549), **conservative** (no stir) and **expected**, in between by the share of stir
opportunities the companions of this camp actually took (a prior of 35 % worth four observations, updated at every level
change). Profiles whose flow does not stir use the conservative time. Ranking and the displayed preparation time use the
expected time; feasibility for a *new* dish uses the expected time plus a third of the way to the conservative one
(`new_dish_safe_frames`); there is still no universal early cutoff. `ESTIMATED_COMPLETION` records the three numbers when a
dish is placed and `ACTUAL_COMPLETION` the measured level-3 time, stirs, lift level, total time and expected versus actual
quality when it is served.

## Late-camp planning

Capture 697 camp B: the Elf (Fast) started a Harpy Egg (640-frame levels) with about 24 seconds left; it needs 1132 to
1460 frames without both stirs and never finished. With the realistic estimate such a dish is rejected as *cannot finish
before the timer* at that point (`RECIPE_REJECTED`) while shorter dishes are still started; the late-camp rules are
unchanged: no optional seasoning, valid stirs first, lift as soon as allowed, serve an eligible plate promptly, never
extend or pause the timer, and let the native eating continue. A recipient that cannot deliver even one bite before zero is
a last resort but a partial benefit is never forbidden.

## Recipe consistency

A recipe is one plan: `RECIPE_SELECTED` once, then `RECIPE_REPLANNED` (previous dish, new dish, cause) when the cookware
reserved for a held ingredient became unusable or the ingredient disappeared (camp A: Deep-fried Kraken became Kraken
Cacciatore when the reserved pan was taken while the Kraken was in hand: a legitimate replan, now reported as one).
Abandoned candidates are counted as replans, not as selected or completed recipes; a recipe is completed only when its
plate is filled.

## Session reset

`ai_cooking_begin` resets everything that belongs to a camp: agents, flows, plans, reservations, dishes, target failure
histories, action correlation, plate meal and bite history (the third session of log 697 reported an eating event before
its timer started because the last camp's bite counter was kept), pending bonus observations, estimates and stir statistics,
the removal level and level-3 evidence, the Gourmet hold and the human-idle tracking. It keeps only (**retained
deliberately**): plate and cookware hover points keyed by seat and cookware index for the same camp and seat set, and the
previous camp's profiles used to rotate the Gourmet Cook. The cursors' start positions are **the game's**: each camp
starts them where the last camp left them (capture 697: the end positions of camp A are the start positions of camp B,
and the first camp starts at the origin), which the companions do not touch. `SESSION_STATE_RESET` records the reset, the
retained geometry and the initial plate bites.

## Telemetry added in DCP-6A3F82

All local, development-only, in the JSONL capture; the log keeps one readable line per decision.

| Event | When |
| --- | --- |
| `TARGET_SEARCH_STARTED` / `TARGET_SEARCH_EXHAUSTED` | the hover at the aim point was not the target / its search budget ran out (frames searched, rounds, hover changes) |
| `TARGET_TEMPORARILY_INACCESSIBLE`, `TARGET_REJECTION_HISTORY` | an object was marked (strike, frames wasted, time unavailable) and the active history |
| `TARGET_RESELECTED` | the planner replaced a marked target |
| `HOVER_POINT_DISTRUSTED`, `EXCESS_TRAVEL` | a learned point failed once / a trip far longer than direct |
| `RECIPE_REPLANNED` | a plan changed before the dish was placed |
| `GOURMET_INITIAL_PRIORITY` | the first-recipe hold ended (frames, why) |
| `SEASONING_SKIPPED_FOR_QUALITY`, `SEASONING_CANCELLED` | an optional seasoning did not fit / a carried one was put down |
| `STIR_WINDOW_MISSED` | a stirrable level ended with its window open and no stir |
| `OPTIMAL_REMOVAL_WINDOW` | level 3 reached, a lift, or a refused lift (window left, cause) |
| `PLATE_BUSY_REPLAN`, `RECIPIENT_RANKING` | a recipient plate became occupied / every participant's eligibility, score and reason |
| `ESTIMATED_COMPLETION`, `ACTUAL_COMPLETION` | best / expected / conservative times at placement; the measured ones and quality at serving |
| `SESSION_STATE_RESET` | camp start |

`ACTION_METRICS` gains `search_frames`, `SEAT_REPORT` gains `targeting` (search frames, wasted frames, objects marked) and
`removed_at_level`, `CAMP_REPORT` gains `search_frames`, `wasted_targeting_frames`, `targets_marked_inaccessible`,
`plate_busy_replans`, `stir_opportunities`, `stir_hits` and `removed_at_level`, and the log prints a one-line camp targeting
summary. `python tools/cooking_capture_report.py --recovery <capture.jsonl>` prints these (also as the last section of the
full report).

## Debugging

```powershell
.\tools\build.ps1                      # you run the build; Claude never does
$env:DCP_DEBUG_SAULO_COOKING_CAMP = '1'
# Optional: $env:DCP_DEBUG_SAULO_AI_COOKING_SEED = '0x36be4f78'; $env:DCP_DEBUG_SAULO_COOKING_TUTORIAL = '1'
# Start the game yourself. Turn AI Companion Cooking On, then from the Inn:
#   Ctrl+F3  camp A alone, human reference capture (AI input off)
#   Ctrl+F4  camp A with three CPU companions
#   Ctrl+F5  camp B with three CPU companions
#   Ctrl+F6  camp C with three CPU companions
```

**Ingredient scenarios** (inside the isolated debug session only; the game's own boss-route data of the session snapshot
is edited and restored, the real save and the campaign are never touched; nothing is spawned):

| `DCP_DEBUG_SAULO_COOKING_BOSS` | Scenario |
| --- | --- |
| unset, `1` | every boss ingredient offered (route 1 where a round has two) - the default |
| `2` | every boss ingredient offered, route 2 where a round has two |
| `0` | the session's own progress, untouched |
| `none` | no boss ingredient: common-only camps |
| `only:0,5,7` | boss ingredients of rounds 0, 5 and 7 only (rounds 0-8): a partial camp |

The round of each boss ingredient is in COOKING_RECIPES.md (Boss ingredient / Round, route). The same variable is read when
the debug entry arms, so set it before starting the game. Debug scenario setup is independent of the production recipe
selection: the planner only sees which objects exist.

**Capture and reports**: each debug camp writes `dragons_crown_pro_<N>_cooking_capture[_<session>].jsonl` next to the game log
(JSON Lines, schema 2). `python tools/cooking_capture_report.py <file>` summarizes one; `--recipes` prints only the recipe
sections (profile and Gourmet assignment, selections and rankings, special and common ingredients, cookware choices,
seasonings, estimated versus derived bonuses, completion, availability, fallbacks, recipients, benefit per preparation
second); several files add a comparison table across camps and seeds. Python is a development tool only, not part of the
game. Headless checks: `.\tools\test.ps1 -CookingCamp`.

Examples of the telemetry (illustrative values, real ones are in the capture):

```
Seat 2 elf Flow 4 Gourmet Cook | RECIPE_SELECTED | Selected Chimera Pot Roast | cookware: Cooking Pot | base 20/8/3/4% | recipient seat 1 | comparable to the best (within 8%), chosen for variety | 99 s left
Seat 2 elf Flow 4 Gourmet Cook | RARE_INGREDIENT_UNAVAILABLE | Red Dragon Meat unavailable (NOT_UNLOCKED_BY_BOSS_OR_ROUTE)
Seat 2 elf Flow 4 Gourmet Cook | RECIPE_FALLBACK | Red Dragon Meat unavailable (NOT_UNLOCKED_BY_BOSS_OR_ROUTE); selected Sauteed Demon Heart as the best feasible alternative
```

## Technical references

- **Verified native data**: food records (0xbda4d0), item table (0xbdbc90), camp ingredient tables (0xbdb1f0 / 0xbdb580 /
  0xbdb890, counts at 0x6a98e8), level quality table (0x74c860), seasoning item table (0xbe0ee0), dish names through the
  string ids 660 + record (pan) and 700 + record (pot) read by 0x47020 / 0x47080. Functions: food lookup 0x46fb0, eating and
  buffs 0x38c0c0 (bites 0x38c1d2..0x38c940), quality at serving 0x389f39..0x38a2a6, cookware kind 0x3836f0, seasoning
  acceptance 0x38ebe1, station click 0x3815a0, plate click 0x389a50, boss replacement 0x37bda0 and gate 0x37c540, food step
  timer 0x38f083, camp variant at scene +0x4418.
- **External**: 4Gamer 2013 data page, Ludo.guide cooking summary; checked 2026-12-02 (details and the pages that could not
  be fetched in COOKING_RECIPES.md).
- **Strategy decisions**: the profile weights, the need factor and its references, variety and contention terms, the
  150-frame level-3 safety, the fallback to level 4 and the seasoning counts per profile.
- **Unverified assumptions**: the native accumulation and caps of eaten bonuses, the acceptance of a companion's level-3
  lift, seasoning acceptance at level 4 or on an empty cookware, Labyrinth of Chaos camps.

# Implementation notes

## Architecture

| File | Role |
| --- | --- |
| `src/ai_cooking_profiles.[ch]` | The six flows as declarative step tables, the profile assignment (one Gourmet Cook per camp) and the PRNG streams. |
| `src/ai_cooking_recipes.[ch]` | Recipe knowledge: ingredient and dish names, camp lists, boss gates, the quality and bonus formulas, the profile weights and the recipe scoring. Planning only. |
| `src/ai_cooking.c` | Native semantics (pot states, carried object, verified hover points), the flow interpreter, the native action executor and all AI telemetry. |
| `src/ai_cooking_hooks.c` | The game side: reads the camp, builds the per-seat virtual pads, feeds the capture. Only this file knows addresses. |
| `src/cooking_capture.[ch]` | `DEBUG_SAULO` JSON Lines capture (schema 2). Observational only. |
| `src/debug_cooking_camp.[ch]` | `DEBUG_SAULO` camp entry (Ctrl+F3..F6), save isolation, tutorial choice, message hooks. |
| `tools/cooking_capture_report.py` | Development-only summary of capture files, including the recipe sections and a comparison table. Not used at runtime. |
| `tools/cooking_recipe_catalog.py` | Development-only: reads the recipe tables from the local image, prints the catalog and checks `src/ai_cooking_recipes.c`. |

Planning (which flow step, which recipe, cookware, seasoning and recipient), native execution (cursor, hover check,
press, hold, release) and confirmation (the game's state) are separate layers.

## Human reference capture 693

`build/logs/dragons_crown_pro_693_cooking_capture.jsonl`: camp A, Ctrl+F3, the Fighter alone at seat 0, 6002 frames,
6064 events, 0 dropped. Every action in it is the Fighter's. Session 692 (Fighter, Sorceress, Elf, Wizard) is a different
session and only has a log.

Verified sequences (frames are capture frames):

| Dish | Pick | Release | Cookware link | Lifted | Served | Bites |
| --- | --- | --- | --- | --- | --- | --- |
| item 127 (unit 144) | 335 | 459 toward 131 | 460 | 1924 (returned at 2037, lifted again 2220) | 2363 | 2879, 2957, 3050 |
| item 124 (unit 138) | 579 | 660 toward 132 | 661 | 2611 (returned), 3164 | 3303 | 3454, 3543, 3633 |
| item 125 (unit 139) | 814 | 894 toward 133 | 895 | 3765 | 3913 | 4203, 4284, 4365 |
| item 129 (unit 140) | 1043 | 1142 toward 134 | 1143 | 4465 | 4576 | 4735, 4805, 4889 |

Later placements: 4078, 5038, 5563, 5956. Seasonings: item 114 picked 5127, released 5207 toward 132, consumed 5288 (+50);
item 113 picked 5309, released 5397 toward 131, consumed 5496 (+50); item 115 picked 5639, released 5716 toward 133,
consumed 5815 (+50). Stirs: 1356 (cookware 131), 1465 (132), 1578 (133), 1700 (134).

The unit ids above belong to that session. The AI reads unit ids every frame and never uses fixed ones.

## Capture 695: why companions could not stir or remove

Capture 695 (Ctrl+F4, seed `0x36be4f78`): Fighter (human, seat 0), Sorceress (Fast Cook), Elf (Party Support), Wizard
(Host Helper). The companions picked, placed and seasoned (CAMPCMD sub 0 mode 1, 15 and 2 from seats 1-3), but none of
the 133 stir and removal presses produced a sub 14, so no sub 4 or sub 5 followed and every dish stayed at level 4.

**[verified]** The station click handler (0x3815a0, a virtual of the station class, called with the station, the seat
and the click point) builds sub 14 only when, in order: the pot's cookware level is above 0; the seat's cursor carries
nothing; and the click point lies inside the **stir control** (station `+0x3bbc..+0x3bc8`, offered only while the
level is below 3) or the **remove control** (`+0x3bd0..+0x3bdc`). Any other point returns silently. The station
initializer (0x37f560) places the stir control at the station position plus (-50, -50) and the remove control at
(+50, -50), each ±40 units, projected into the cursor's space; the click point is the controller's screen point
projected the same way (in 693 the screen point is exactly twice the cursor point).

All ten human sub 14 clicks in 693 lie on the right control (stirs at y ≈ -142, removals at y ≈ -165 to -194, above
the stations at y = -95). The CPU presses in 695 were at y ≈ -5 to -110: the camp manager's hover word reported the
station, but the hover region is much larger than the controls. There was no CPU-specific rejection: the handler's seat
test (0x27190) only requires a local seat, which companions are.

**[verified]** The plate click handler (0x389a50) serves a carried dish onto any empty plate (no ownership check) and,
with an empty cursor, lets only the plate's owner eat (`plate subtype - 12 == seat`). It has no control rectangle:
serving needs the native hover on the intended plate.

## Native objects

Camp objects are units of category 2 with a subtype **[verified]**:

| Group | Subtypes | 693 units | Role | States seen |
| --- | --- | --- | --- | --- |
| A station | 0-3 | 123-126 | The pot's interaction point for stirring and removal | 0xa4 idle, 12 hovered, 13 unhover, 14 pressed |
| B carrier | 4-7 | 127-130 | Carries a lifted dish under the cursor | 0xa4, 5 carried, 1 returned, 6 served |
| C cookware | 8-11 | 131-134 | Holds food, level, placer | 0xa4 empty, 0 highlighted, 1 unhighlight, 2 placed, 3 cooking, 4 stirring, 5 lifted, 6 served |
| D plate | 12+seat | 135 | A participant's plate | 0xa4 empty, 0 under a carried dish's cursor, 1 empty after the cursor left (stays until a meal), 5 filled, 7 eat-ready, 8 eating, 6 finished |
| E food | 16+ | 136+ | Ingredient or seasoning (items 113-117) | 0xa4 idle, 9 hovered, 10 unhover, 0 held, 2 released toward, 3 in cookware, 128 spawning, 11 appearing (a respawned unit stays at 11 for its record's wait, 1500 to 4000 frames in capture 697, then becomes 0xa4) |

Fields read: state `+0x103`, step `+0x104`, position `+0x3f0/+0x3f4/+0x3f8`, hit offset `+0x2c00/+0x2c04/+0x2c08`, linked
unit `+0x38c0` (A-D), level `+0x38c2` and placer `+0x4cb0` (C), bites `+0x3bb8` (D), target unit `+0x3bb8` and quality
`+0x3bbc` (E), item `+0x29c4` (E), unit id through the unit's id getter (a plain field read, never called).

Identity: an object's address is valid for one frame only. Slots are reused (693: address `0x10048a62c0` held seasoning
unit 146 until 5288 and unit 154 from 5397) and placed ingredients respawn as new units (147-157). Every reservation,
plan and confirmation uses the native unit id; the capture gives each (address, unit, subtype) its own `oid` and counts
address generations.

## Interaction targets

**[verified in code]** The native touch test (0x2b8b00) walks the touchables at units `+0x408`. For camp objects the
touchable interface is at object `+0x430` (constructor 0x37ec70); its distance method 0x28c120 adds the hit offset to the
position, 0x4a480 folds z into y, and 0x7990 measures the cursor point (cursor `+0x3f0`) against a radius from a global
parameter. The nearest hit wins and a camp filter (vtable `+0x10`) decides eligibility. So an object's touch point is
`(x + hit_x, y + hit_y + z + hit_z)`.

**[verified in 693]** Cookware and plates stay at `(0, 0)` and still hover, with regions that depend on what the cursor
carries: carrying food over the table reports cookware units, an empty cursor reports stations (only while their pot has
food), ingredients and plates; a carried dish reports plates. Regions overlap and are wide; for example cookware 131
accepted food at (-338, -212) and (-481, 23). Carried objects lag the cursor by varying offsets.

**[unknown]** Where the cookware and plate hover geometry comes from (not their own position). The AI therefore never
aims at an origin and never adds fixed offsets. It uses, in order:

1. a verified point: any seat's cursor position where the camp manager's hover word reported that unit for at least
   two frames with the same carried context (human and AI observations). Plates and cookware are stored by seat and pot
   index, so the points are kept for the next camp with the same camp letter and the same seats present and dropped
   for any other layout. Per plate and context (empty cursor, food, dish) the choice is, in order: the point of the
   last confirmed serve (or placement, or eating); else the observed point with the most clearance from the other
   plates' points, close to the middle of its own points. A plate with no dish point falls back to its empty-cursor
   points (logged as cross-context). Plate regions are wide and overlap (696: the second plate answered over x from -43
   to 462), so a point near a region's edge is avoided;
2. the native touch point when the object is positioned (stations, ingredients, seasonings);
3. the food linked to a cookware or plate (food inside a cookware sits at the drawn pot);
4. for empty cookware, the station of the same pot, then a ring search (6 radii, 8 angles);
5. for a plate never seen, a sweep along the row of verified plates, else the lower half of the table.

The press only starts when the seat's native hover reports the intended unit for two frames. For stirring and removal
the cursor must also be inside the station's stir or remove control, read from the station every frame (with a 15 %
margin); the aim is a point in the middle of that control, and the hover word alone is never taken as proof. A mismatch
at the aim point is logged (`TARGET_REJECTED`, `HOVER_ACTUAL`) and the search continues; a hover or control that is
left during the hold is waited out for up to 18 frames.

## Input

**[verified in 696]** Cursor kinematics: the cursor acts on the stick two frames late, its speed builds only while the
stick stays pushed (3 units a frame after 1 frame, about 17 after 28 frames) and it stops two frames after release at the
speed it had. Pulsing the stick, as the first version did, therefore kept the cursor slow: serving took 43-210 frames in
camp A and 46-496 in camp B, with 1-4 hover changes on the slow ones. The companions now push continuously, release
one braking distance (about `2 * (speed + 1.5)` units) before the aim point and correct with single taps; the settle
before a press is 1-4 frames when something is carried.

**[verified in code]** The camp cursor's pressed value is native action 0x2a (or 0x29 in one condition), tested by
0x44930. An action's raw buttons are int32 entries at its `+0`, count at `+0x15`, flag at `+0x14`, disabled/blocked at
`+0x11/+0x13`, and a device source pointer at `+0x28` decides alone when set. The cursor latches the pressed value at
controller `+0xb1b`; the click is the release edge.

**[verified in 693]** The human's confirm was raw button 6: 51 presses, successful holds of 2-12 frames, mostly 5-8. Pick
at release: button up 333, CAMPCMD 334, food held 335.

Virtual pad of each AI seat: a copy of the player's pad with all buttons clear and every action's device source cleared,
so the player's input never reaches an AI cursor. Action 0x2a is set to one raw button that no other action uses. The
stick comes through the axis hook; the cursor normalizes it and accelerates from 5 to about 19 units a frame, so the last
40 units are walked in single-frame pushes.

Input phases: `MOVE_TO_TARGET` / `SEARCH_HOVER` → `SETTLE` → `BUTTON_PRESS` → `BUTTON_HELD` (the profile's 5-8 frames) →
`BUTTON_RELEASE` → `WAIT_NATIVE_CONFIRMATION`. No press starts while a released action awaits its result.

## Native actions and confirmation

| Action | Target hover | Verified sequence | Confirmation used |
| --- | --- | --- | --- |
| PICK_INGREDIENT / PICK_SEASONING | the food unit | CAMPCMD sub 0 mode 1; state 9 → 0 | own held interface (`cursor +0x3910` = object `+0x3e8`) and state 0 |
| PLACE_INGREDIENT | the cookware unit | sub 15, sub 2; food 0 → 2 with target = cookware; next frame cookware links it, level 0, placer = seat | cookware link and placer |
| APPLY_SEASONING | the cookware unit (holding the companion's food) | sub 15, sub 2; seasoning 0 → 2 toward it; 80-100 frames later the object is removed, +50 | release: state 2 toward the cookware (`SEASONING_RELEASED`); acceptance: the object's removal (`SEASONING_APPLIED`) |
| STIR | the pot's station | sub 14; station 12 → 14; sub 4 mode 2; cookware 0 → 4; level +1; about 107 frames later 4 → 3 and +100 | cookware state 4 |
| REMOVE_DISH | the pot's station | sub 14; sub 5 mode 1 and mode 0; carrier links the food, state 5, held; cookware 5 | own held interface is the carrier linked to the food |
| SERVE_DISH | the recipient's plate | sub 6 mode 2, sub 6, sub 5; plate links the food, state 5, 3 bites; carrier and cookware 6 | plate link |
| EAT (own plate) | the companion's plate | plate 7; click → sub 8, state 8; about 61 frames later EAT_CALL, sub 7, a bite | plate state 8 or a bite |
| CANCEL_OR_DROP | no hover | carrying a dish, a click on nothing returns it (carrier 5 → 1, cookware 5 → 1 → 3) | the cursor carries nothing |

CAMPCMD subs 9/10/164 are hover chatter; 3 marks food settling and timed level steps; 12/13 station hover; 1 unhighlight;
7 eat update. Message classes are named by their own getter (DC_CAMPCMD_REQUEST, COOK_STATE_UP, COOK_STATE_SHARE,
ADDSCORE_REQUEST/NOTIFY, ADDBUFFDISP_REQUEST/NOTIFY, EAT_UPDATE, CURSOR_ON_OFF_REQUEST/NOTIFY, REST_TIME_ZERO_*).
**[unknown]** sub 1 mode 2 and sub 0 mode 0 beyond what is listed.

### Cooking progression

**[verified]** Placement sets level 0; about 180 frames later level 1. Each level then lasts the food's table time
(record `+0x30`, three int32; item 127: 420/420/420, item 124: 300/300/640, item 129: 640/640/300) and a stir completes the
current level at once. **[verified]** The stir control exists only at levels 1 and 2 (the handler needs a level above
0 and 0x37b603 offers stirring below 3). **[verified]** Level 4 is overcooked: the game stores quality 0.3 for a dish lifted at
level 4 and 1.0 for level 3 (see COOKING_RECIPES.md); the human reference capture lifted every dish at level 4. The
companions lift at level 3 and fall back to level 4 only if the game refuses. The human left a done dish 1400 frames
with no change: level 4 does not get worse by itself.

**[verified in captures 693 and 696]** A stir only starts while the cookware waits in **state 0**, which it enters part-way
through levels 1 and 2 (state 3 is the level timer running, state 1 a transition). Every sub 14 click (the station
handler's own message, sent whatever the cookware state) that arrived in state 0 was followed by sub 4 (24 of 25 in
696 and the 4 in 693); clicks in state 1 or 3 were followed by it in 3 of 18 (those 3 may be a state change in the same
frame; not verified). Camp A of 696 had 12 / 11 / 8 stir clicks and 8 / 3 / 4 stirs for the three companions. Level times in 696: level 0 → 1 after 180 frames; an unstirred
level lasts its table time, a prompt stir ends it after about 36-170 frames; level 3 always runs its full table time
(item 124: 300/300/640 reached level 4 after 1034-1091 frames with two stirs and 1448-1462 with none; item 123:
640/640/300 after 678-684 frames). Removal followed level 4 by about 50 frames, serving by another 50-250.

### Removal, serving and delayed cleanup

**[verified]** The plate links the food before the cookware lets go: dish 1 was on the plate at 2363, the carrier link
cleared at 2469, the cookware link at 2470, its level at 2495 and its state at 2496. Cookware states for the AI:
`AVAILABLE` (no link, level -1, idle), `IN_USE`, `READY` (level 4; a level-3 dish is `IN_USE` but removable while the lift level is 3), `DISH_OUT` (lifted), `CLEANUP_PENDING` (served, link or
level not yet cleared). Dish states: `COOKING`, `READY_FOR_REMOVAL`, `REMOVAL_REQUESTED`, `DISH_CARRIED`,
`SERVING_REQUESTED`, `PLATE_FILLED`, `COOKWARE_CLEANUP_PENDING`, `COOKWARE_AVAILABLE`. A companion is free as soon as the
plate holds its dish; no companion reserves cookware until it is `AVAILABLE`. The capture reports the cookware link
clearing as `COOKWARE_CLEANUP`, not as a removal.

### Seasoning

**[verified]** Seasonings (items 113-117) use the ingredient pickup and placement; all three human seasonings went into
cookware already holding food (levels 0 and 3) and were consumed. The mechanics (distinct types stack, one bit per type,
multipliers per ingredient) are in "Seasoning and quality" above. The AI seasons only its own cooking dish, tracks
attempted, released and accepted separately, counts a seasoning only when the game consumes the object, and never writes
quality or score.

## Flow tables

Each flow is a row of `kProfiles` in `src/ai_cooking_profiles.c`: an ordered list of steps, each with a dish slot and
flags (`OPT` skipped when its native precondition fails, `STIRS` monitoring stirs whenever allowed, `IF_SAFE` keeps
cookware for others, `NEW` prefers a different item than last cycle). SELECT_INGREDIENT and RESERVE_COOKWARE both run the
recipe planner, which picks the ingredient and the cookware together; the second one finds the plan valid. `#2` is the second dish,
`#closest` the dish nearest completion, `#remaining` the other one.

| Flow | Steps |
| --- | --- |
| 1 Traditional Cook | RESERVE_COOKWARE > SELECT_INGREDIENT (NEW, regular food) > PICK_INGREDIENT > PLACE_INGREDIENT > PICK_SEASONING > APPLY_SEASONING > MONITOR_COOKING (STIRS) > REMOVE_DISH > SELECT_RECIPIENT (companions first) > SERVE_DISH > REPEAT |
| 2 Host Helper | RESERVE_COOKWARE > SELECT_INGREDIENT (NEW) > PICK > PLACE > [PICK_SEASONING] > [APPLY_SEASONING] > MONITOR (STIRS) > SELECT_RECIPIENT (player first) > REMOVE_DISH > SERVE_DISH > REPEAT |
| 3 Multitasking Cook | RESERVE > SELECT > PICK > PLACE > [RESERVE #2 (IF_SAFE)] > [SELECT #2 (NEW)] > [PICK #2] > [PLACE #2] > [season, stir dish 1] > [season, stir dish 2] > MONITOR #closest (STIRS) > REMOVE #closest > SELECT_RECIPIENT > SERVE #closest > [MONITOR, REMOVE, SELECT_RECIPIENT, SERVE #remaining] > REPEAT |
| 4 Gourmet Cook | SELECT_INGREDIENT (recipe planner, NEW) > RESERVE > PICK > PLACE > PICK_SEASONING > APPLY_SEASONING > [STIR] > MONITOR (STIRS, returns to PICK_SEASONING while more distinct seasonings fit) > REMOVE > SELECT_RECIPIENT > SERVE > REPEAT |
| 5 Party Support | SELECT_RECIPIENT (least fed) > RESERVE > SELECT (NEW) > PICK > PLACE > [season] > MONITOR (STIRS) > REMOVE > SERVE (the party is re-evaluated) > REPEAT |
| 6 Fast Cook | SELECT_INGREDIENT (shortest time) > RESERVE > PICK > PLACE > [season, 2400+ frames left] > MONITOR (STIRS) > REMOVE > SELECT_RECIPIENT (nearest) > SERVE > REPEAT |

| Flow | Seasoning | Reaction | Settle (empty cursor) | Hold | Path bend | Pauses | Margin | Late below |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | always when allowed, second 55 % | 20-55 | 6-14 | 5-8 | 8 % | 15 % | 120 | 28 % |
| 2 | 60 %, second 40 % | 15-45 | 5-12 | 5-8 | 6 % | 10 % | 120 | 28 % |
| 3 | 40 % | 8-25 | 3-8 | 5-7 | 4 % | none | 150 | 33 % |
| 4 | always, more 90 % each (up to 3) | 12-35 | 8-18 | 6-8 | 10 % | 20 % | 180 | 30 % |
| 5 | 55 %, second 35 % | 18-45 | 5-12 | 5-8 | 8 % | 10 % | 120 | 28 % |
| 6 | 30 % | 3-10 | 2-5 | 5-6 | 3 % | none | 60 | 22 % |

While carrying an ingredient, seasoning or dish the settle is 1-4 frames and the path is straight.

Between steps a waiting companion's cursor stays still (or surveys the plate row, see below); it never presses there except to eat
from its own plate once it is eat-ready. Host Helper never makes the player eat and serves someone else while the
player's plate is occupied.

## Natural variation

Within the verified limits and per action: ingredient among the near-best candidates, cookware tie-breaks, seasoning,
recipient among equals, reaction delay and occasional pauses, settle time, hold frames (5-8), approach curve (a waypoint
bent sideways by a few percent of the distance, either side, only with an empty cursor), the chosen verified hover point
and a ±2 unit jitter around it. Variation never makes an action fail on purpose and never changes food, score or
buffs.

## Timer

The native frames left are read every frame and never changed. A new dish starts only if
`180 pick and place + ready + 60 removal + 120 serving + the flow's margin` fits, where `ready = 180 + min(level 1 time,
120) + min(level 2 time, 120)` while dishes are lifted at level 3 (level 3 is no longer waited for) and the old
`... + level 3 time` after the fallback to level 4. The 120-frame stir wait comes from the measured stir delays in 696.
With the level-3 lift every dish needs about 780 frames from pick to serve (it was 1100-1700 with the level-4 wait). There
is no fixed cutoff: a Fast Cook starts a dish with about 24 s left, others later or earlier by their flow margin. Second
dishes need the timer to fit and a spare cookware; seasoning needs the flow's minimum time and is skipped in the late
share. When nothing fits, `TIME_REJECTION` records the shortfall and the flow finishes existing dishes and waits. At
level 3 a dish waits for further seasonings only while at least 240 frames remain of the level's time minus 150 frames
of safety.

## Coordination and recovery

- Recipients: each plate scores `300 * meals received so far + 200 * other companions planning it`, minus 150 while it
  has received nothing, plus the flow's preference (companions first, player first, least fed, nearest plate at half
  its distance). A plate that holds food, is being eaten from, is in the 17-frame cleanup after the last bite (state 6)
  or is being served by someone else is rejected with that reason. Camp A of 696 had given meals 1 / 4 / 0 / 4 to the
  player and three companions, because the nearest-plate flow ignored what each seat had received.
- A second dish (Multitasking Cook) needs a free cookware beyond those other companions without a dish need and beyond one
  kept for the player, who counts as needing one until idle for 4 s or while cooking (`SECOND_COOKWARE_REJECTED` names the
  counts). The earlier fixed "two free" rule and "first half of the camp" rule are gone.
- Reservations (ingredient, seasoning, cookware, plate) are by unit and per companion; a companion never targets what
  another plans or is acting on, nor what the player's cursor hovers. Cookware the player hovers or uses is skipped; a
  dish the player placed is never touched; occupied plates are never targeted.
- Target invalid before the press (taken, respawned, not free, cookware busy): `TARGET_REJECTED`, choose again.
- Hover never reported: at the aim point a mismatch first drops a failed learned point and aims at the touch point, then
  starts a bounded search; when the budget runs out the target is marked inaccessible for this companion (480 frames,
  doubling, up to 3600) and another is chosen (Targeting failures and recovery).
- Press not latched or no result after the release: checked again late, then `INPUT_NOT_CONSUMED` or a new aim.
- Stir, removal, serving and eating failures are diagnosed from the observed handler (`FAIL_DIAGNOSIS`):
  `INPUT_NOT_CONSUMED`, `WRONG_INTERACTION_TARGET` (handler not entered or point outside the control),
  `STIR_NOT_READY`, `NATIVE_ACTION_REJECTED` (command built, no state change), `CPU_SEAT_REJECTED` (not the plate's
  owner), `NATIVE_STATE_MISMATCH`. Failures of the same action on the same cookware or plate are counted across replans:
  the third aims at the control's exact centre, the fifth and later pause that action for 5 s, 10 s, ... while the
  companion keeps doing other work; a confirmation resets the count.
- A dish slot is released when the plate links its food. The serve confirmation arrives a frame later and used to
  re-open the cleared slot, which logged `DISH_STATE dish -1 ... PLATE_FILLED` and `RECOVER dish -1 left cookware -1` for
  every serve in 696 (9 and 8 times); it now leaves a cleared slot alone, so cleanup is never counted as a recovery.
- A stir or removal whose cookware is not ready when the press would start is deferred (`ACTION_DEFERRED`), not failed
  and not retried: the companion waits for state 0 (stir) or level 4 (removal) and the retry budget is untouched. The
  press itself waits up to 18 frames more for state 0.
- A waiting companion does not wander: its cursor stays still, eats from its own ready plate, or passes along the plate
  row (`SURVEY_PLATES`) until every present seat's plate has been reported by the native hover.
- Holding something the step does not expect: it is placed, applied or served first; after 15 s without a destination a
  dish is returned to its cookware (verified), food is let go once (**[hypothesis]**: not observed), and a refused drop is
  not retried for a minute.
- A step that fails 4 times is skipped if optional, otherwise the cycle replans from the native state (cooking dishes are
  monitored, nothing held is abandoned). No confirmation for 10 s logs the blocker and clears plans.

## Telemetry

Log lines (`DEBUG_SAULO AI Cooking:`) name elapsed time, seat, class, flow, step, event, remaining time, cursor, hover and
carried object. The capture (schema 2) holds everything, one JSON object per line.

Every line: `seq`, `f` (camp frame), `t_us` (monotonic), `ev`, `sid`, `camp`, `build`, `rem` (native frames left). With a
seat: `seat`, `actor_kind` (human, CPU, remote, empty, unknown), `class`, `pid` (the native seat record), `corr`; for CPU
seats `profile` and `flow_step`.

| Event | Content |
| --- | --- |
| `CAPTURE_START` / `CAPTURE_END` | version 2, mode, tutorial, AI setting, seed and its source, screen; end: frames, events, bytes, dropped, write failures, messages, presses, per-event counts |
| `PARTICIPANT` | each seat's kind, class, record, cursor, driven, profile (at start and on change) |
| `INPUT_SAMPLE` | every frame per seat with a cursor: ownership, raw axes, effective velocity, requested stick/button, consumed stick and axis reads, pad lookups, button mask and edges, action bits and source-driven actions, confirm hold frames, virtual confirm button, latch, touch state/mode/tap, active, screen, world and touch points, delta, hovered unit, expected unit, action, phase, action correlation, held unit and item |
| `CURSOR_MOVE` / `CURSOR_STILL` / `CURSOR_ACTIVE` | as in schema 1, with held and hovered units |
| `HOVER_CHANGED` / `HELD_CHANGED` | the manager's hover word with the full hovered object; the held interface and carried unit |
| `BUTTON_DOWN` / `BUTTON_UP` / `ACTION_DOWN` / `ACTION_UP` / `STICK` | human pad edges, hold frames, hover at the edge |
| `OBJECT_DISCOVERED` / `OBJECT_REMOVED` / `OBJECT_STATE_CHANGED` | `oid`, `gen`, unit, group, subtype, item, state, step, position with z, hit offset with z, touch point, link, level, frames, placer, bites, target, quality |
| `FOOD_HELD`, `FOOD_RELEASED`, `LINK_SET`, `LINK_CLEARED`, `COOKWARE_CLEANUP`, `PLATE_FILLED`, `PLATE_BITE` | native transitions |
| `ACTION_OBSERVED` | `action` (PICK, PICK_SEASONING, PLACE, SEASONING_RELEASED_TOWARD_COOKWARE, SEASONING_APPLIED, SEASONING_REJECTED, STIR, REMOVE, DISH_RETURNED_TO_COOKWARE, SERVE, EAT_REQUEST, EAT), `actor_seat`, `actor_class`, `attribution_source` (held_iface, placer, carrier, hover_unit, plate_owner, UNKNOWN), `source_seat`, `cookware_owner`, `recipient_seat`, `plate_owner`, `message_sender`, `last_sub` |
| `NATIVE_MESSAGE` | site, receiver and its resolved `receiver_oid`/`receiver_unit`/`receiver_group`/`receiver_offset` (containment in the object, never dereferenced), type, class and the class's own name, vtable; CAMPCMD and CURSOR_ON_OFF fields |
| `EAT_CALL`, `REACTION`, `COOK_STAGE`, `SCORE_ADDED`, `SCORE_CHANGED`, `CAMP_STATE`, `TUTORIAL_CHANGED`, `TICK` | as in schema 1 |
| AI events | `FLOW_ASSIGNED`, `FLOW_STARTED`, `FLOW_STEP_STARTED`, `FLOW_STEP_COMPLETED`, `FLOW_STEP_SKIPPED`, `FLOW_CYCLE_COMPLETED`, `PLAN`, `CANDIDATES` (ranking and every rejection with its reason), `TARGET_SELECTED`, `TARGET_REJECTED`, `RESERVATION`, `MOVE_REQUESTED`, `MOVE_CONSUMED`, `HOVER_EXPECTED`, `HOVER_ACTUAL`, `BUTTON_PRESS_REQUESTED`, `BUTTON_PRESS_CONSUMED`, `BUTTON_RELEASE_REQUESTED`, `BUTTON_RELEASE_CONSUMED`, `NATIVE_ACTION_REQUEST`, `NATIVE_ACTION_RESULT`, `CONFIRM`, `FAIL`, `RECOVER`, `REPLAN`, `WAIT`, `DISH_STATE`, `SEASONING_APPLIED`, `SEASONING_REJECTED`, `EAT_OBSERVED`, `SEAT_REPORT`, `CAMP_REPORT`; each with the flow, step, cycle, action, phase, carried object and action correlation |

Station and plate handlers are observed at their entry (0x3815a0, 0x389a50; reads only, original code continues):
`STATION_HANDLER_ENTERED` / `PLATE_HANDLER_ENTERED` with the click point and the branch the handler takes,
`STATION_HANDLER_REJECTED` / `PLATE_HANDLER_REJECTED` with the reason, `STIR_COMMAND_GENERATED`,
`REMOVE_COMMAND_GENERATED`, `SERVE_COMMAND_GENERATED`, `EAT_COMMAND_GENERATED`, and `NATIVE_ACTION_CONFIRMED` with every
`CONFIRM`. Human clicks are recorded too. `MOVE_REQUESTED` for station actions carries the native control rectangle;
station objects in the capture carry `stir_control` and `remove_control`. At camp completion each companion's
`native dispatch` line and `SEAT_REPORT.native_dispatch` say which operations reached the handlers and which became
commands. `WAIT` is logged when its reason changes and every 10 s, not every frame.

`*_COMMAND_GENERATED` now means the game dispatched the message: `STIR_COMMAND_GENERATED` / `REMOVE_COMMAND_GENERATED` are
the station's sub 14 sent by that seat right after a predicted stir or remove click, `STIR_COMMAND_ACCEPTED` the sub 4 and
`REMOVE_COMMAND_ACCEPTED` the sub 5 (mode 1) that followed, `SERVE_COMMAND_GENERATED` the sub 6 and
`EAT_COMMAND_GENERATED` the sub 8. The handler hook only predicts (`predicted_accept`). Version 7E4B92 additions:
`ACTION_METRICS` (total, acquire, travel frames, path, direct and excess distance, search rounds, target changes, cache
hit/cross/miss), `ACTION_DEFERRED`, `DISH_TIMING` (estimated and actual ready and pick-to-serve frames, stirs),
`TIME_REJECTION`, `SECOND_COOKWARE_REJECTED`, `PLATE_AVAILABILITY` (available, food, eating, cleanup, busy), and in
`SEAT_REPORT` idle seconds by reason (reaction, cooking wait, timer, backoff, resource, other), serve frame statistics,
cache use and the dispatch counts; `CAMP_REPORT` has meals received and bites eaten per seat. `tools/cooking_capture_report.py`
summarizes them (mean, median and maximum per action, serving rows, estimate error, stir dispatch per seat).

Recipe events (DCP-C8F461): `RECIPE_EVALUATED` (the top candidates with ingredient, cookware, dish, special flag, score,
expected quality and bonuses, seasonings planned and availability, plus the feasible and rejected counts),
`RECIPE_REJECTED` (ingredient or ingredient/cookware rejections with their reasons), `RECIPE_SELECTED` (ingredient and its
availability, special or common, cookware and kind, dish, base and expected bonuses, intended recipient with its estimated
bonuses and their source, preparation time, seasoning plan, remaining time, score, best score, rank and reason),
`COOKWARE_TYPE_SELECTED`, `RECIPE_FALLBACK`, `RARE_INGREDIENT_UNAVAILABLE` (once per item and camp with the state and the
boss round and route), `SEASONING_PLAN`, `SEASONING_ACCEPTED` (distinct-type result and expected quality; `SEASONING_APPLIED`
still marks the consumption), `BONUS_ESTIMATE` (at serving, source `estimated`), `BONUS_OBSERVED` (third bite seen, source
derived from the observed native quality), `GOURMET_ASSIGNED`, `GOURMET_RECIPE_COMPLETED` and `REMOVAL_LEVEL_FALLBACK`. A
candidate is described once per planning, not every frame; an empty ranking is logged at most every two seconds.
`SEAT_REPORT.recipes` and `CAMP_REPORT` carry the recipe summary: recipes selected, prepared, completed and failed,
fallbacks, common and special ingredients, cookware kinds, accepted seasonings per type, intended recipients kept,
preparation time, estimated and derived bonuses per companion and per seat (never reported as received before the third
bite), and for the Gourmet Cook the top-ranked recipes selected and completed and the missing rare ingredients. The game's
own score stays separate from the planner's scores.

`CONFIRM` is only emitted with native evidence. Attribution never uses cursor colour or proximity guesses; what cannot be
established is `UNKNOWN`. Consumed stick values are what the game's axis reader received since the previous camp frame.

The file is written through an 8 MB buffer, flushed every 120 frames or 512 KB, at camp completion, session end and
process exit; dropped events and write failures are counted. A three-companion camp is expected to produce tens of
megabytes.

At camp completion each companion's `SEAT_REPORT` (and log line) gives cycles started and completed, picked, placed,
seasonings attempted and accepted, stirs attempted and accepted, removed, served and to which seats, eat clicks and bites,
requested/confirmed/failed actions, recoveries, idle time, final action and state, and the reason for each unfinished
dish; `CAMP_REPORT` sums them.

## Remaining unknowns

- Cookware and plate touch points come from per-layer camera matrices (0x5714e0); the AI relies on verified hover
  points, a search for cookware and a plate-row survey during waits.
- Plate positions of seats other than the player's have not been seen in a capture.
- Level-3 lifts are accepted (capture 697); why three lifts produced the station click but no lift (two next to a
  seasoning's consumption) is only partly explained; the retry and the per-dish fallback cover it.
- The exact length of the stir window of each level (it opens at state 0 after a part of the level) and the game's own
  seasoning consumption time (about 100 frames in capture 697) are measured, not read from the code.
- Whether the game accepts a stir during seasoning consumption and a lift at level 2 (unverified, not attempted).
- How the game accumulates and caps eaten bonuses (the buff site was not located): bonuses are estimates or derived values.
- Seasoning acceptance on an empty cookware or at level 4, and a repeat seasoning's score.
- Letting go of food over nothing (a seasoning put down over empty table was confirmed in capture 697).
- Whether the game's own companion logic also eats while its seat is driven (the AI eats only from an eat-ready own
  plate after 20 frames).
- Native fullness limits for recipients.
- Camp A's Barracuda gate, the +0x18 food flag, Labyrinth of Chaos camps.
- CUSA10454 1.00 only; offline only. The telemetry and capture contain `DEBUG_SAULO` and must be removed or reduced before
  a release.
