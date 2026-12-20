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

Food a companion served counts as assistance. Once a companion has served a dish at a camp, the Combat Statistics
adventure and the Boss Battle attempt in progress are marked as assisted and stay off the competitive boards. The
characters themselves get no permanent mark, so what they play afterwards can rank. With the option on but no dish
served, nothing is marked. The feature only runs offline.

## Stop Cooking Timer

A separate option that stops the Cooking Camp countdown, so you can cook at your own pace. It is independent of AI
Companion Cooking: either works without the other, and neither changes how fast the companions or you cook. There is no
speed setting.

| | |
| --- | --- |
| Default | Off |
| Where | Launcher, **Gameplay** page, after AI Companion Cooking, and the in-game Options menu (F1), **Gameplay** page. The F1 change applies at once, also during a camp |
| Setting | `stop_cooking_timer` in `dcp.ini` (`0` or `1`) |
| Online Play | Not available. With Online Play on, or a remote player seated at the camp, the countdown runs as usual |
| Builds | All eight supported builds |

On, the camp's countdown keeps its current value. The rest of the camp runs as usual: cursors, ingredients, cookware,
cooking progress, seasonings, the companions and the score. The timer on screen shows the same value. Off, the countdown
continues from that value, with no reset and no extra time, and the camp ends the game's usual way. The game's own
pauses (tutorial and message windows) and the camp's own early end are left as they are. Only the camp's countdown is
affected; other timers keep running.

At startup the port finds the timer code in the build's own executable and checks it before it changes anything, the
same way as for AI Companion Cooking; the option needs AI Companion Cooking's camp code to be found as well (the option
itself does not need to be On). The code was checked in the USA 1.00/1.01, Japan 1.00/1.02/1.03 and Asia/Hong Kong 1.00
executables. Asia/Hong Kong 1.02 and Europe 1.03 are only found and verified at startup. If a check fails, nothing is
installed, the log says why, and the in-game Options menu does not list the option.

While the countdown is actually being held, companions no longer stop for lack of time: they keep picking ingredients,
cooking, seasoning and serving, each with their own cook, and one that had stopped resumes at once. The remaining time
is not changed or replaced. With the option Off, with Online Play, or on a build where the timer code was not found, the
original limits apply, and they return on the next frame when the option is turned Off.

A camp where the countdown was actually stopped counts as assisted, the same way as a cheat: Combat Statistics, Boss
Battle results and the party's Character Integrity are marked, and those results stay off the competitive boards. Turning
the option Off again does not clear that mark. Turning it On without a camp, or during a camp the game itself has paused,
marks nothing. The log has `Stop Cooking Timer:` lines for each camp.

## Limits

- Online Play and camps with a remote player are not covered.
- Real play has been checked on USA 1.00 only. The other builds share its camp code and recipe table byte for byte,
  apart from where the code sits; they have not been played.
- The game's own companion logic is not replaced outside the camp.
- The recipe tables the cooks read are listed in [COOKING_RECIPES.md](COOKING_RECIPES.md).
- When something goes wrong at a camp, the log has `AI Cooking:` lines for each companion. Please attach it to a bug
  report.
