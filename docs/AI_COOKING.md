# AI Companion Cooking

At a Cooking Camp, AI companions cook through their own cursors: they pick ingredients, cook, season, stir, take dishes
out, serve the party and eat. The game does everything else. It performs every pickup, placement, stir, serving, bite,
score and buff, and a companion only moves its cursor and presses the camp confirm button. A companion never creates food,
bonuses, score or quality, never changes the camp timer and never touches your save.

## Availability

| | |
| --- | --- |
| Default | Off |
| Where | Launcher, **Gameplay** page, and the in-game Options menu (F1), **Gameplay** page. The F1 change applies at once |
| Setting | `ai_companion_cooking` in `dcp.ini` (`0` or `1`) |
| Online Play | Not available. Camps are offline only; a camp with a remote player seated leaves the companions to the game |
| Builds | All eight supported builds |

At startup the port finds the camp code in the build's own executable and checks every hooked site, the code around it
and the recipe table before it changes anything. The sites of USA 1.00/1.01, Japan 1.00/1.02/1.03 and Asia/Hong Kong
1.00 were checked against those executables. Asia/Hong Kong 1.02 and Europe 1.03 have no local executable to check against,
so their sites are only found and verified at startup. If any check fails, nothing is installed, the log says why, and
the in-game Options menu does not list the option.

With the option Off, or outside a cooking camp, the game behaves exactly as before.

## The six cooks

Each camp with companions gives every companion a different cook, chosen at random for that camp. One of them is always
the Gourmet Cook. A companion keeps its cook until the camp ends, and the next camp draws again, avoiding repeats where
there is a choice.

| Cook | How it plays |
| --- | --- |
| Traditional Cook | Balanced dishes, steady pace, serves companions first |
| Host Helper | Looks after you first, but never forces you to eat or waits for your plate |
| Multitasking Cook | Keeps several dishes going when there is spare cookware; serves the closest companion |
| Gourmet Cook | Goes for the best dishes the table offers, with up to three seasonings |
| Party Support | Serves whoever has eaten the least |
| Fast Cook | Quick, simple dishes to the nearest free plate |

## What they cook

Companions use the ingredients that are on the table now. They compare what each ingredient gives on each cookware for
the party and for the time left, and if the best ingredient is gone they take the next best. They season while a dish
cooks, stir when the game allows it, take a dish out while it is well cooked, and serve a free plate. Near the end of the
camp they stop starting dishes that cannot finish.

You keep full control. A companion does not touch an ingredient or cookware your cursor is on, and never takes, seasons
or moves your dish. If you take something a companion had planned, it chooses again. You decide when to eat.

## Leaderboards and results

Food a companion served counts as assistance. After a camp where a companion served a dish, Combat Statistics and Boss
Battle results of that session are marked as assisted and stay off the competitive boards. The feature only runs
offline, so nothing from such a camp is part of Online Play or the Leaderboards.

## Limits

- Online Play and camps with a remote player are not covered.
- Real play has been checked on USA 1.00 only. The other builds share its camp code and recipe table byte for byte,
  apart from where the code sits; they have not been played.
- The game's own companion logic is not replaced outside the camp.
- The recipe tables the cooks read are listed in [COOKING_RECIPES.md](COOKING_RECIPES.md).
- When something goes wrong at a camp, the log has `AI Cooking:` lines for each companion. Please attach it to a bug
  report.
