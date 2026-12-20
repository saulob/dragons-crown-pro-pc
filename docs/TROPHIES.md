# Trophies

Local, offline PlayStation trophies. Nothing connects to PSN, needs a PlayStation account or syncs anywhere.

## Where the data comes from

The trophy list (names, descriptions, grades, hidden flags) and the icons are in `sce_sys/trophy/trophy00.trp` of your own
game package. The launcher and the game unpack it once into `user/trophy/<NP Communication ID>/` (`Icons`, `Xml`); no trophy
content is part of this repository. Both US and Japanese packages use NP Communication ID `NPWR03852_00` and share progress.

The lists inside the pack are encrypted with a Trophy Key. Dragon's Crown Pro PC does not include, generate or download
this key; it stays on this PC and is never sent anywhere. The Trophies page offers:

- **Enter Trophy Key**: type your own key (32 hexadecimal digits, hidden while typing; "Show key" reveals it).
- **Import from shadPS4...**: pick an existing shadPS4 `keys.json` (`TrophyKeySet.ReleaseTrophyKey`) or an old `config.toml`
  (`[Keys]` `TrophyKey`). Only the key is read; nothing else from that file is copied and its location is not remembered.
  On Linux it needs the desktop's file chooser (`zenity` or `kdialog`); without one the page says so and the key can still be typed in.
- **Change...** and **Remove** once a key is configured. The page only shows "Configured", never the value. Replacing a
  configured key asks first.

The key is stored in `user/keys.json` in shadPS4's format, next to anything else that file holds:

    {"TrophyKeySet": {"ReleaseTrophyKey": "<32 hex digits>"}}

Anything other than exactly 32 hexadecimal digits is rejected. Saving or importing a key reloads the list at once. A key
that does not decrypt this game is reported on the page and kept until you change or remove it. Without a valid key the
icons are unpacked but the list is not, and the unlocks the game reports are still saved by id and appear once the key works.
Removing the key blanks `ReleaseTrophyKey` only: trophy progress, the unpacked list and your saves are untouched. The key
is never written to the log.

## Progress

`user/trophy/<NP Communication ID>/progress_user1.txt`: a text file, one `unlocked <id> <unix seconds>` line per trophy,
replaced atomically on every unlock. It is separate from `dcp.ini` and from save data, and reinstalling the game keeps it. An
unreadable file is set aside as `.corrupt`.

## Behaviour

The game's libSceNpTrophy calls (create/register context, unlock, game and trophy info, unlock state) are answered from these
files. The Platinum trophy unlocks automatically with the last of the trophies linked to it (`pid` in `TROPCONF.XML`). The unlock-state count is the number of trophies in the list. Trophy text uses English when the pack has
it. The launcher hides a locked hidden trophy's name and description; the game's own queries return the stored trophy data.

## Notifications

When the game earns a trophy, the in-game overlay shows a notification card: the trophy's icon from your pack, its name,
"Trophy earned!" and its grade (Bronze, Silver, Gold or Platinum, with a cup in that metal's colour). It slides and fades in
over about 0.4 seconds with a short light sweep, stays, and slides out; the Platinum card has a brighter outline. The
timing follows the clock, not the frame rate, so it lasts the same at 30, 60, 144 or Unlimited FPS. It never pauses the game,
takes the mouse, keyboard or controller, or changes focus.

- **One at a time, in order.** Several unlocks at once each get their full time; the Platinum comes after the trophy that
  completed it. A trophy is announced once: never again in the same session, never for unlocks from earlier sessions, and
  never when progress is only read (the launcher, the game's own queries, imports).
- **Without a Trophy Key** (or with metadata that cannot be read) the card shows the trophy's icon and "Trophy <number>",
  with no grade: nothing is guessed. A missing or broken icon shows a cup instead. A name the in-game font cannot draw (for
  example a Japanese-only list) is shown as "Trophy <number>"; a name too long for the card ends with an ellipsis.
- **Hidden trophies** appear only once earned, so the card never reveals one that is still locked.
- **Online and local co-op**: the card is local only. It shows the trophies this PC's game earns, nothing is sent to other
  players, and no protocol, lobby, integrity or cheat rule changes.
- **Sound**: a short original chime, synthesized by the port (no PlayStation sound is included), played once as the card
  appears on the default output device (SDL on the PC, AAudio on Android), mixed alongside the game's music and effects.
  Its volume is separate from the game's. To use your own, put a WAV file named `trophy_sound.wav` next to `dcp.ini` in
  `user\` (at most 4 MB and 10 seconds); a file that cannot be read falls back to the built-in chime. With the game's
  audio off (`DCP_AUDIO=none`) or no output device, the card still appears, silently.

### Settings

On the launcher's Trophies page (**Trophy Notifications** section, with **Restore Defaults**) and in F1 > Trophies, where
changes apply at once. Both write the same `dcp.ini` keys; a missing key or a value the game does not accept uses the default.

| Setting | `dcp.ini` key | Values | Default |
|---|---|---|---|
| Trophy Notifications | `trophy_notifications` | 1 / 0 | 1 (On) |
| Notification Position | `trophy_notification_position` | `top_right`, `top_left`, `top_center`, `bottom_right`, `bottom_left`, `bottom_center` | `top_right` |
| Notification Duration | `trophy_notification_duration` | 3 to 10 seconds, entrance and exit included | 5 |
| Notification Size | `trophy_notification_size` | 75, 100, 125, 150 (%) | 100 |
| Notification Sound | `trophy_notification_sound` | 1 / 0 | 1 (On) |
| Notification Volume | `trophy_notification_volume` | 0 to 100 in steps of 5 (%) | 70 |

Turning notifications off lets the card on screen leave and drops the ones waiting; unlocks while they are off are not shown
later. A new duration applies from the next card; position and size change at once.

### Trying it

- Launcher: Trophies > **Trophy Notifications** > **Preview Notification**: Bronze, Silver, Gold, Platinum or All Four, drawn
  over the launcher window with the current (unsaved) settings and the chime.
- In the game: F1 > Trophies > **Test Trophy Notification**: Left / Right choose the grade or All Four, A or Enter shows it.

Both use sample cards ("Gold Trophy (Preview)", with the game's icon when the pack has one). They never unlock a trophy, touch
`progress_user1.txt`, saves or statistics, unlock the Platinum or use the network.

### Display and renderers

The card is drawn by the port's overlay, so it appears with every renderer that draws the overlay: Vulkan 1.3, 1.2 and 1.1,
OpenGL and Direct3D 11 (both experimental), on Windows, Linux and the Steam Deck. Its size follows the window height (100%
is designed for 1080 lines), so it keeps its proportions on 16:10, 21:9 and 32:9 and at 720p to 4K; it never leaves the
window, shrinks in a very small window, and steps below or above the frame counter, Ping and notices when they share its
corner. The icon is uploaded as an overlay texture when the card starts and released after it leaves.

### Known limitations

- With the overlay unavailable (its backend failed to start) unlocks are still saved, and notifications are dropped.
- The in-game font covers Latin, Greek and Cyrillic; other scripts fall back to "Trophy <number>".
- The chime follows the system's default output device and volume, like the game's own audio; the game's in-game volume
  options do not change it.
- The launcher preview is drawn at the launcher window's size, so it looks smaller than in a full-screen game.
