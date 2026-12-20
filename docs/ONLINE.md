# Online play

Dragon's Crown Pro's own multiplayer code runs unchanged: the port answers the console services it calls
(NpManager, NetCtl, NpMatching2, NpToolkit2, the P2P socket of libSceNet and libSceRudp). Players meet through a small
lobby; game traffic goes directly between their PCs over UDP, and through the lobby only for a pair of players that
cannot reach each other directly (see Relay). Nothing in the game executable is patched for online play, and with online play off every import keeps its offline behaviour (`src/runtime_services.c`, the bundled
NpToolkit2 module).

Status: two instances on one PC play together through the online service (stages, loot, a player who disconnects
becomes a CPU ally). Play between PCs on different Internet connections (NAT traversal) has not been confirmed yet.

## Playing online

1. In the launcher's **Online** page, on the **Settings** tab, turn **Online play** On. The other settings and the
   Friends and Lobby tabs work only then; until it is On they show a yellow card whose **Go to Online** button opens
   Settings.
2. Choose your **Online name**: what other players see (up to 16 letters, digits, `-` or `_`; `Player` until you change
   it). Changing it later keeps your friend code and your friends.
3. Share **Your friend code** (`XXXX-XXXX`, **Copy** puts it on the clipboard) with the players you want to meet.
4. On the **Friends** tab, enter a friend's code and **Send request**. A request to you appears as a **New friend request**
   card at the top of the page, and the Online entry in the sidebar shows how many are waiting; **Accept** or
   **Decline** it there. The list updates by itself and shows each friend's Online name and whether they are online:
   Online while their launcher or game is connected, "Online, in a room" while they are in a game room. Under the
   name, an online friend also shows the client project, platform and version their own client reported
   (`Online · Windows · v0.9.0` from a lobby that does not list clients; `Online · OpenCrown · Linux · v1.4.0` or
   `Online · Dragon's Crown Pro PC · Windows · v2.1.0` from one that does), and **Incompatible** when their room uses
   another online protocol. Everything there is self-reported by the friend's client and never verified.
5. **Connection test** > **Run test**. PLAY waits for one finished test while Online play is On, whatever its result;
   until then the section is outlined in gold with **Connection test required** and a gold Run test button, and pressing
   PLAY opens the Online page at it;
   it is saved (`online_connection_test_port`), so later starts do not ask again. Turning Online play Off, or another
   UDP port (`online_udp_port`, `DCP_UDP_PORT`), asks for a new one. The test binds the game's UDP port (3658, or the
   configured one) and uses that one socket for STUN and the UPnP probe; when the port cannot be opened it says so
   instead of using another. On Windows this gives Windows Firewall the chance to ask for network access before the
   game starts. "Ready for online play" means other players can probably reach you directly, "Ready for online play
   through the relay" that a match will work but not directly, and "direct depends on your network" that the online
   service and the game's UDP see different public addresses (a proxy or VPN); otherwise the lines below it say what is
   missing. The log has the addresses and the endpoint a match would report.
   "Online service: Connected · N ms" is the time the online service took to answer the test's sign-in, measured once
   per test; it is not the Ping to players. "Direct connections" says a UDP endpoint is available; whether a given player
   can really reach it is only known when joining a match. "Relay fallback: Available" appears when the online service said in
   its sign-in answer that it relays (`capabilities.relay_supported`) and the UDP port opened; the test sends no relay
   frame, so it does not prove a path to any player.
6. **Ping display** On shows the in-game Ping from the start; **F3** shows or hides it while playing.
7. Press **Play**.
8. Play through the game's own Network menu: host or join a room, or pick a friend's room in Join Friends Room.

The game offers online play only after a character has passed the opening tutorial and story section, as on the PS4.
The Gameplay page's Story Skip Offer and Tutorial Skip Offer let a new character skip there.

Nothing else needs setting up. With Online play Off the game runs offline as before, and F3 does nothing.

### Early Story Online (experimental)

Off by default, on every platform (Windows, Linux and Android share the setting, its default and the Online page's
Settings tab, below Ping display). Each start logs one line with the setting, where it came from (default, persisted
or the `DCP_EARLY_STORY_ONLINE` override), Online Play, the effective value and why the Hydeland prompt is or is not
eligible. The launcher's Online page has an **Early Story Online** switch (`early_story_online`, applied at the
next game start, only with Online play On; it is not in the in-game Options menu). The switch is for the **host**: with
it On, online play opens as soon as the character reaches controllable Hydeland after Dragon's Haven Inn, whatever its
story step, so the first story stage can be played with friends. The tutorial stays single-player. Off keeps the game's
own unlock at step 45 exactly. A guest does not need the
switch: every current client can join an early story room whatever its own setting is.

- **The game's own online UI.** Nothing new is drawn. Once Hydeland accepts input (the four checks the game's own
  prompt makes), the game's Network Status line and its Network Menu (Begin online; once online, Join a random
  room and Join a Friend's room) are available for the rest of the run, in Hydeland and in the stages, Yes or No. The
  same moment shows the game's own "Go online? Network games will become available.", also for a character loaded
  straight into Hydeland, and without moving or visiting the Town Gate. It is the game's own prompt function and rules,
  run from the town's update: once per run (the game's own flag), so returning from the Inn, the Guild or a shop, or
  walking to the Town Gate, asks nothing more. No stays offline with the menu still there. The access is a runtime
  latch, never saved, and the story step is never changed. If the town does not ask, the Castle Gate and the Stables still do, as
  the game does from step 45. The Stables keep their own story unlock, and the step-45 "Network Menu" story notice
  still waits for step 45. Nothing is saved for this.
- **Network Menu in Hydeland: Y / Triangle.** Hydeland has no character menu this early in the story, so with the
  switch On, Y (Triangle on a PlayStation layout, or the key bound to it) opens the game's own Network Menu there, once
  the prompt above is out of the way, offline or online; Cancel returns to Hydeland. MENU stays the game's: it opens the
  character menu when the game offers one, and Y keeps opening the Network Menu. While the shortcut is armed (Hydeland
  with the switch On, no menu or prompt open) the game does not receive player 1's Triangle. With the switch Off Y is
  the game's own button. While it is armed the game's own top help dialog shows the hint "[Triangle] Open Network Menu"
  (the glyph is the game's logical Triangle button: Y with Xbox prompts, Triangle with PlayStation ones; "Abrir Menu de
  Rede" with Brazilian Portuguese). It is hidden in the Network Menu, while the prompt is open, and everywhere but
  Hydeland. The hint always shows the controller glyph; it does not follow the keyboard. A build that lacks one of the
  dialog's functions keeps the shortcut and has no hint. The Network Status line is not shown.
- **An online host is joinable in Hydeland.** The game only keeps a room for a player at the Castle Gate, the Stables
  and in stages: being online in Hydeland is a flag, and Join a Friend's room finds nobody. With the switch On, a host
  keeps the game's own room in every town location, as the game does at the Castle Gate: the room is created by the
  game's room machinery as soon as the host is online (Yes on the prompt, or Begin online in the Network Menu), and
  friends see it in Join a Friend's room. Below step 45 it carries the story session attribute and stays out of random
  search; from step 45 on it is a normal public room with no story attribute. A friend's game accepts a host in town
  only at the Castle Gate or the Stables, so the host's room info gives the Castle Gate as its town location; the
  friend's own game then leaves its room and joins, as it always does. A guest seated in the host's room, a story
  room or a normal one, keeps it in every town location the same way until it leaves, whatever the guest's own switch
  says: otherwise entering a town building such as Canaan Temple made the guest's own game leave the room the host
  still kept. It closes as any room does: End online, leaving, a disconnect, the title. The friend list
  and the game's presence connect to the online service on their own, so friends show (and see this player) without a
  room; the log line after the prompt says whether the game went online.
- **Capability is not the setting.** A client declares `story_session` when its game hooks are installed, so it can
  join a story room, follow the host's story and keep its own progress, with the switch On or Off. The switch only
  lets that player open online play early and host. A guest below step 45 who has the switch Off still has no Network
  Menu of their own; this does not add an invitation flow.

- **The host owns the story.** A guest whose own story differs from the host's follows the host's story for the shared
  stage scripts and cutscenes while in the room. The guest's saved story step, level, gear, skills, gold, talismans and
  B routes are never rewritten, and the four functions that write campaign progression (story step, difficulty tier,
  talismans, story flags) do nothing for that guest. The guest's in-memory story step is also held at its value from the
  join: the game refills the character record during the session, and the step goes back to it. XP, gold, loot and items
  are ordinary rewards and stay normal. When the guest leaves, disconnects or the room closes, its own story applies again
  at once.
- **One session, one story.** A guest in a story session room follows the host's story for its whole membership, also
  while both are at the same step, through every town facility and stage; only leaving the room (or a disconnect, the
  room closing, End online) gives it its own story back. Two characters past step 45 in a normal room keep today's online
  play.
- **Advanced characters can replay the early story with friends.** An early character (below step 45) can join an
  advanced host only in a Normal difficulty story stage 0-8; Hard, Infernal, the Labyrinth and the Arena are refused.
- **Early story rooms are not public.** A room hosted below step 45 is hidden from random search and reached through
  friends or the join code. The tutorial stays solo.
- **Old versions.** A story room only admits clients that declare the `story_session` capability, and a host refuses to
  create one until the online service says it enforces that. This needs the updated Worker (see below); until it is
  deployed, Early Story Online can join rooms but cannot host early rooms.

Details a test cannot see (story cutscenes with remote players, same-step guests receiving the stage clear, local
co-op players in an online session) are still unproven in the game, so the feature is experimental and its multiplayer
behaviour is not claimed to work yet. `DCP_EARLY_STORY_ONLINE=1` or `0` overrides the saved choice for test instances.
Technically: the lead character record selector returns a copy with the host's step for a visitor, the online check's
threshold is answered by a hook (step 45 as shipped; always once the host's access latch is set, and for a visitor; the
story hint and the Network Menu notice keep the original threshold), the prompt function the Castle Gate and Stables
run is also run on a stand-in owner object from the town object's update, and the room carries a private attribute
(`0x7f01`, the host's step plus one, so a step-0 host counts) plus the hidden flag; every site is located by its bytes and installed all together or not at all, on
each supported build. `0x7f01` is for finding the room and the guest's starting point. While the room lives, its owner
sends each new story step as a private room internal binary attribute (`0x7f02`: format 1, step) through the normal
SetRoomDataInternal path, and members get it as `room.internal`, also with the join answer. The guest's port takes it
out before the game's room callback (an update with nothing else is not delivered), so the game only ever sees its own
`0x57`. The latest live step wins; a replicated host record never overrides it. If the room changes owner, the story
session ends for everyone in it, the room follows the normal-room rule, and the new owner's search attributes drop
`0x7f01`.

### Party pass guard (DCP-KGKAMF)

Crash report DCP-KGKAMF: recruiting an ally in Dragon's Haven Inn while an Early Story Online room was active closed the
game with an access violation (USA 1.01, host at story step 7, room kept after the Adventurers Guild and Canaan Temple
visits).

**Established (USA 1.00, USA 1.01, JP 1.00 executables).**

- The scene's online party pass visits each of the four local players. For every one with a controller it asks the game's
  lookup (`0x29e90` in USA) for that player's party slot and makes the slot address from the answer, 0 for an answer past
  the fourth slot. The lookup answers 4 for a signed-in local player that has no local-human slot.
- USA then tests the slot with a function that reads its owner field (`+0x21e0`); JP reads the slot's flags (`+0x21e4`)
  inline. Both read through the slot pointer without testing it, so a missing seat faults at address `0x21e0` / `0x21e4`.
  The crash is this: `RIP 0x271a0`, `RDI = 0`, local player 0, the host.
- Slot fields: `+0x21dc` pad, `+0x21e0` owner (-1 empty, 0 local, 1 remote), `+0x21e4` flags (bit 0 = AI).
- A slot that is not a local human is skipped by the pass: the branch after the test goes straight to the next player.
- Early Story Online keeps the room alive inside the Inn; the original game closes it before the Inn, so a signed-in
  local player without a seat during the pass is a state the shipped game does not reach in normal online play.

**Not established.** Why the host had no seat at that moment. A seat created by the recruitment is a hypothesis, not a
finding; the log of a reproduction would show it (below).

**Correction.** `src/party_pass_guard.c` hooks the two tests of the looked-up slot and answers them as the game answers
for a slot that is not a local human, only when the slot is null:

- USA family: the call to the local-human function is replaced when its argument is null; the result is false and the
  call is not made. Nothing else changes: every register, the loop counter and the branch the game takes for a slot that
  is not a local human are the game's own.
- JP/HK family: the inline test cannot be skipped from a hook, so a null slot is replaced for that one read by a host-owned
  record whose flags have the AI bit set. The game takes the same skip branch (the slot register is dead there).
- A slot that exists, whatever its owner, flags or pad (local, AI, remote, empty, a full party), is read as before. No
  other seat, empty seat or character is ever substituted, so occupancy and flags of empty slots play no part. The earlier
  substitute-seat approach in the Boss Battle party-slot hook was not kept: it could leave the null in place when no slot was
  free and depended on Boss Battle being installed.

**Independence.** The guard is its own module and its own hook set; it is installed whenever Online Play is active on a
supported build, whether or not Boss Battle is enabled, installed or refused. It finds its two sites by their code, not
by the Boss Battle sites, and is not affected by a hook already sitting on the lookup calls. Online Play off: not installed.

**Installation safeguards.** The sites are accepted only when the lookup call, the slot arithmetic (`imul 0x23b0`,
`cmp 3`, `lea [+0xa8]`, `cmovbe`) and the test match exactly, and there are exactly two in one function of one form; the
USA form also requires the target to be the game's local-human function. Anything else leaves the image untouched and logs
`Party pass guard: unavailable`. A hook on a missing seat logs
`Online party pass: a local player has no seat; skipped safely (n)` at counts 1, 2, 4, 8 ... only.

**Builds.**

| Build | Evidence |
| --- | --- |
| USA 1.00, USA 1.01 | executable disassembled; sites `0x4293ae`, `0x4295fd`; seat-test form |
| JP 1.00 | executable disassembled; sites `0x428634`, `0x4287ff`; inline flags form |
| JP 1.02, JP 1.03, HK 1.00, HK 1.02, EU 1.03 | no executable available; located by the same signature in the synthetic parity images only. If a real executable has another layout the guard is not installed (logged) and the crash remains possible there |

**Other callers of the same lookup, not changed.** USA `0x42e4b7`, `0x430412`, `0x438c3b`, `0x51b639` (and the equivalents
in JP) build the slot the same way and read through it (`+0x27`, `+0x2c`) without a test. Each is a null read for a missing
seat; none was in the crash and none has a verified skip path, so they are listed here, not patched.

**Manual reproduction.** Host an Early Story Online room with a remote participant connected, reach story step 7, enter
Dragon's Haven Inn with the room still active, recruit a CPU ally, remove it and recruit another, and continue the
adventure. Look in the log for `Online party pass:`: any line is a pass that met a missing seat and skipped it.

### Boss Battle Online (experimental)

With Online Play on, opening Boss Battle in the Inn first runs the game's own "Go online?" prompt (the same prompt and
stand-in owner as Early Story Online, asked once per Boss Battle visit). No keeps the visit offline and Boss Battle
works solo as before; Yes is the game's own online activation. The page's help line shows the game's Network Status
(SystemMsg 1252/1253). While the page is online the Network Menu shortcut is Early Story's: the same pad filter and
the same top help dialog hint ("Open Network Menu" with the logical Triangle glyph, drawn as Y or Triangle by the
controller). One feature owns the shortcut at a time, Early Story over Boss Battle; the page owns it only while it
accepts it (the online prompt, the Network Menu, a start or another window hide it), and takes no input while the menu
is up. The Inn has no player character, so the scene director's Menu loop never reaches its Menu poll there; the page
makes the request the director makes after that loop (the game's menu window for pad 0 and player 1, the call found
from the director's code on every build), and both features make that window the Network Menu the same way. The page
is never closed for it: while the menu is up the page's list is hidden and reads no input (the game's own list flag and
its update), and once the menu is gone the page comes back on the same boss, with the button that closed the menu held
back from it until released. The game ends the Options page when the menu closes, so the page is opened again through
the Inn's own lifecycle; the scene fader covers the Inn menu that lifecycle shows and fades back in once the new page has
run. The Network Menu opened from the page has Join a random room, Join a Friend's room and Close Network Menu: its Return
to town row is not built, and its End online row only reads Close Network Menu (its text is set and marked for layout
again, as the game's own setters do). Confirm on that row is answered by the list as B at the list's Back query, so the
game takes the B path from there on: the same answer, sound and close, no Confirm handling and no list left locked by a
choice. The Return to town row is not built: the game's row helper is skipped, or, where the row is built inline,
the unadded row is released as the game's own list clear releases rows. A list the window kept from before the open was
known, and that still holds Return to town, is cleared and built again by the game's own setup. Every other Network Menu
is the game's own. The host's room is made while the page waits: once the visit is online the Inn asks the game's own room wish, the
one Early Story's town asks, with the Inn's scene (again only after the room was lost). A boss start then reuses that
room, and the room is joinable again when the page returns. With Online Play off the page is unchanged.

- **Setting and capability.** As in Early Story Online, the capability is the installed hooks and the setting only
  decides who hosts. With Boss Battle on, a player enters Boss Battle and hosts a room; with it off the Boss Battle row
  is absent and no room is ever originated. Every player on a build with the hooks declares `boss_battle_session` and
  can join a Boss Battle room by the Network Menu's friend join, whatever the setting: joining a room tagged `0x7f03`
  starts a visitor session that follows the host, shows "Waiting for the host" and ends with the room, leaving the
  saved setting and the Inn menu as they were.

- **Host authority.** The room owner chooses the boss, Fight All and the start. A guest's page shows "Waiting for the
  host" with the host's boss; a guest's confirm starts nothing. The host's game server takes every player to the arena
  and back, as for any online stage; each player's own session sets its own campaign aside and puts it back, merges
  only the progression Boss Battle keeps, saves its own campaign and records its own `boss_battle.dat`.
- **Rooms.** A Boss Battle room carries the private int attribute `0x7f03` (1 taking players, 2 in a fight or at a
  Fight All checkpoint) and its host's state as the private internal binary attribute `0x7f04` (format 1, phase,
  Fight All, boss index, start sequence), taken out before the game's room callback as `0x7f02` is. A host's start
  waits for the lobby's answer to that update, which the lobby sends after the members' copy. Stale sequences are
  ignored.
- **Isolation.** Only clients that declare `boss_battle_session` host or join one, whatever their Boss Battle setting;
  a search or join made from the Boss Battle page (`boss_battle` in the request) finds only open Boss Battle rooms, and
  a random search from anywhere else finds none. A normal room that already has other players is never tagged.
- **Ends.** Leaving Boss Battle clears the tag and tells the members; a change of owner, the host leaving or the room
  closing ends the session for its guests (a guest in a fight leaves it as a Quit from its own game). When the owner
  changes, the lobby removes the tag and the host state, so the next owner has a normal room. A Boss Battle room is no
  story session. Needs the updated Worker; until it is deployed a host refuses to create one.

### Bug reports

The launcher's Bug Report page sends a report only when the player presses Send report, and an optional preview shows exactly
what goes out. A report holds the player's description, the launcher version, the game build, game version and CUSA, the
operating system, the selected log's file name and that log after the privacy filter (`launcher/log_scrubber.cpp`), at
most its last 64 KiB. No personal user data is intentionally included, and the filter cannot promise to catch everything
a log might hold, which is why the page offers the preview.

The filter replaces IPv4 and IPv6 addresses (not loopback), the Windows or Linux account name, the computer name, the
profile folder, the folder the port runs from, other folders outside the system's (the file name stays), network paths,
the online secret, the account id, other players' account ids, room codes, Friend Codes and values labelled as passwords,
tokens or keys, and it drops chat lines. Ordinary diagnostics stay, including hashes of game files and driver versions.
The Online name the player chose is not removed, because a log shows it only for that player's own session.

To send, the launcher signs in with this PC's online account, as the Connection test does, without showing the player
online; a PC that never went online gets its random online identity then. The service uses the account and the
connection's address only to count the report limits: the quota table keeps salted hashes of them for 24 hours, and the
stored report holds neither.

An account may file 2 accepted reports per rolling hour and 10 per rolling 24 hours; a report leaves each window that long
after it was accepted, and only accepted reports count. The Worker alone decides: the launcher keeps no counter, shows no
numbers and leaves Send report available. A refused report is not stored, and the page keeps the description, the selected
log and any open preview. `incident_hourly_limit` shows "Too many reports were sent recently", `incident_daily_limit` shows
"Daily report limit reached"; with both reached the hourly one is answered. The service has further protections of its own,
which answer the plain `limit` code and show the same message as the hourly limit.

The Worker stores the report as received, with the log text itself in its Durable Object database, or refuses it; it filters
and rewrites nothing, so the preview, the request, the stored report, the admin view and the downloaded log are the same text.
Reports are readable only in the private `/admin` (`DCP_DASHBOARD_TOKEN`), tab Bugs, where each log can be viewed, copied or
downloaded as a `.log` file through the same token. The service keeps the newest 500; removing the local log does not remove
a sent report.

### Crash dumps in bug reports

On Windows a fatal exception in the game ends the process after the loader's textual crash report, and a minidump is written
beside the session log with the log's own name: `dragons_crown_pro_433.log` gets `dragons_crown_pro_433.dmp`
(`src/crash_dump.c`). A dedicated thread writes it, because `MiniDumpWriteDump` suspends the other threads, and the crashing thread
waits at most a minute, so a dump that cannot be written never keeps the process from ending; the log says what became of it. A dump is
never overwritten: when the name is taken the next one is `dragons_crown_pro_433_2.dmp`, which the launcher does not offer. A
log number whose `.dmp` still exists is never reused for a new session. The dump holds thread stacks, thread and module lists and
the exception, not the heap, and its comment names only the log file. It can still contain process memory used for diagnostics,
and unlike the log it is not filtered for privacy. Linux writes no minidump: it keeps the textual crash report and sends the log only.

The Bug Report page marks a log **Crash detected** only when its own dump exists, never because the word CRASH is in the text.
The dump belongs to the log when all of these hold: the file is named exactly after the log, in the same folder, and is a
regular file (a link is refused); it was written within 120 seconds of the log; it is 32 bytes to 8 MiB and begins with `MDMP`.
Then **Attach crash report** is on by default for that log, with a note that the dump may contain process memory. There is no file
chooser: only the log's own dump can go. A dump that exists but cannot be sent (too large, not a minidump) turns the box off and
the log is sent alone. The preview lists `Crash report: <name> (<size>, sent as a file, not shown here)` and never the bytes;
changing the box closes the preview.

The dump travels with the same report, never as a second one. `incident.file` carries `dump_file` (the log's name with `.dmp`;
the Worker checks it) and `dump_bytes` (32 to 8 MiB), together or not at all, and its answer adds `dump: "expected"`. The
launcher then sends the file on the same connection:

1. `incident.dump` with `ticket` and `receipt` answers `stored`, `bytes` and `complete`: where the Worker's copy ends.
2. Binary messages follow, each the four bytes `44 49 01 01` ("DI", version 1, chunk) and up to 64 KiB of the file, read from
   disk in chunks and sent in order from `stored`. A first chunk that does not begin with `MDMP` is not stored and
   `incident.dump_end` answers `bad_request`; a frame that is not valid for the announced size, or that this socket did not
   announce, closes the socket with 1008. No report is named in a frame, so a frame cannot reach another report.
3. `incident.dump_end` with `ticket` and `receipt` answers `complete: true` once exactly `dump_bytes` arrived and begin like a
   minidump, else `dump_incomplete` with `stored`; asking again for a finished dump changes nothing.

`incident.dump` and `incident.dump_end` take no `hello`; the receipt is the only proof, like `incident.status`, and a ticket
alone, a wrong receipt or a report that announced no dump answers `not_found` or `bad_request`. The launcher makes up to 3
attempts, each on a new connection when needed and resuming from what the Worker holds. When the report was filed but the
dump did not arrive, the page says so, shows **Retry crash report upload**, and the retry uses the same Report ID and receipt:
it never files again. Neither the receipt nor the dump's contents are logged.

A dump is not a report for the quota. `incident.file` counts as before, and `incident.dump` has a limit of its own per address
(12 burst then 1 per 20 s, `limit` beyond it) that also draws from the lookup budget; chunks cost nothing. The Worker keeps the newest
100 dumps in `incident_dumps` and `incident_dump_chunks` (64 KiB BLOB rows), two additive tables created when the object starts, so
reports from before crash dumps are unchanged and show no dump. An upload that never finishes is dropped a day after its report,
a dump leaves with its report when `/admin` deletes it or the 500-report limit drops it, and `/admin` → Bugs shows **Crash report**:
`Stored` with name and size, `Announced, upload not finished`, or `No crash report`, independent of the report's status and
player feedback. **Download minidump** appears only for a stored dump and is served through the dashboard token as the report's
`<Report ID>-<name>.dmp`, with no public link.

### Report status and My reports

A report's life: the player sends it and it starts as **New**; the developer sets a status in `/admin` → Bugs, with an optional
fixed version and a short message; the launcher checks later and My reports shows what changed.

| Status | Machine value | Meaning |
| --- | --- | --- |
| New | `new` | Not reviewed yet |
| Investigating | `investigating` | Being investigated |
| Awaiting player test | `awaiting_player_test` | A possible fix is ready: the launcher asks the player whether it worked (see Player test feedback) |
| Fixed | `fixed` | The problem has been corrected; the only status that says so, and the only one with a fixed version |
| Cannot reproduce | `cannot_reproduce` | Could not be reproduced with the available information |
| Duplicate | `duplicate` | The same problem is already tracked by another report |
| Not a bug | `not_a_bug` | The behavior is expected, or not a Dragon's Crown Pro bug |
| Closed | `closed` | Intentionally finished without a specific fix or a more precise status. It does not mean Fixed |

Who owns a report is known only to the PC that sent it. An accepted report answers with a **receipt**: 256 random bits, a
capability for that one report, derived from nothing. The launcher keeps it in `user/bug_reports.json`, never in `dcp.ini` and
never in a log. The Worker stores only a salted SHA-256 of it. There is no account or address in the status table, no query by
account or address, and no list of one player's reports; the temporary quota hashes above stay a separate matter.

`incident.status` and `incident.read` take no `hello`, so a lookup never involves the account and Online Play can stay off. They
accept only a ticket with its receipt: a report ID alone reads nothing. A wrong receipt, an unknown ticket and a report from
before receipts all answer alike: left out of the list, or `not_found`. Lookups have their own limits, write nothing and
cost no report quota. Seen and unseen are local: the service never learns whether a player read a status.

A developer message is a message the admin typed with the status; an empty one is not a reply. The launcher shows a message that
is new or changed as a **new reply** and any other change as an **update**, and a reply is announced before a plain update. The
admin can also **Delete report** in `/admin` → Bugs: it removes the report, its log, its status and message, and the receipt hash,
so the owner's lookups no longer find it. The service does not say a report was deleted: it simply stops answering for it, like
an unknown ticket. A launcher whose check was answered without a report it asked about marks that report **No longer
available**, keeps its last known status and message, stops asking about it on its own (a manual **Refresh** asks again) and
never shows it as an update.

My reports belongs to one installation. It is not an account feature: another PC, or a removed file, sees none of these reports.
Reports from before receipts have none and cannot be claimed, so they stay out of My reports; they still have a status in
`/admin`. The local list keeps the newest 50 reports, and **Remove from this PC** deletes only the local entry and its receipt.

Logs and statuses have separate limits. `incidents` keeps the newest 500 reports with their logs; `incident_tracking` keeps the
newest 5000 statuses, a row of at most about 2 KB, so at most about 11 MB. A status therefore outlives its log: once the log is
gone, **What was sent** says the report is no longer available, and the status still updates. Past both limits the launcher keeps
showing the last status it knew.

### Player test feedback

**Awaiting player test** is a status the developer sets with a message for the player. It does not replace **Fixed**, which stays
the developer's final status with its fixed version, and the player's answer never changes the status.

While a report is Awaiting player test, My reports shows the message and **Did this fix the issue?** with **Yes, fixed** and
**No, still happening**. The answer is a separate, small state of the open test request: `pending` (no answer), `fixed` or
`not_fixed`, with the time it was given and the launcher version and game build it was given from. `incident.status` returns
`test_feedback` (and `test_feedback_at` once answered) only on an Awaiting player test report; an older service that leaves it out
reads as no answer.

A request is identified by its `status_updated_at`, which the launcher sends back as `revision` in `incident.feedback`. The
answer is taken only if that is still the report's open request: after any newer change (a new request, another status) the
service answers `stale_request` and keeps the newer request untouched. Saving an Awaiting player test with a changed message, or
returning to it from another status, is a new request and reads as `pending` again; an unchanged save keeps both time and answer.
The first answer to a request is final: the same answer again is accepted and changes nothing, a different one is
`already_answered`. A `bad_request` answer carries `detail`, the name of the refused field and never a value; an older service
that does not know the operation answers `bad_request` without one.

`incident.feedback` takes `ticket`, `receipt`, `revision`, `result` (`fixed` or `not_fixed`) and optional `launcher_version` and
`game_build`, nothing else and no free text. It needs no `hello`, and like `incident.status` it proves ownership only with the
ticket's receipt: a ticket alone, a wrong receipt and an unknown ticket all fail alike (`bad_request` for a malformed request,
`not_found` otherwise). It has its own per-address limit, separate from report quota. `incident_tracking` gains five additive
columns for the answer; existing rows are untouched and read as no answer, and an older answer stays stored when a new request
makes it `pending`.

The launcher sends the answer off the UI thread and shows the answer only once the service has it, so a failure keeps the buttons
for a retry. After **Yes, fixed** it shows "You confirmed that this issue is fixed". After **No, still happening** it says the
issue is still happening and asks the player to send a new Bug Report for fresh logs, with a **Send a new report** button that
scrolls to the form. It never sends a report or attaches logs by itself. The launcher log shows each answer as
`Bug report feedback: ticket=… result=… revision=…`, then `accepted`, or `failed` with `stage=connect|call`, the lobby's or the
transport's `code` and the `detail`; never the receipt. The answer is kept in `bug_reports.json`
(`test_feedback`, `test_feedback_revision`), so a restart does not offer it again; a newer request does.

In `/admin` → Bugs the **Player feedback** column sits beside Status and reads **Awaiting response**, **Player confirmed fixed**,
**Still happening**, or a dash when no test request is open. The **Player feedback** filter (All, Awaiting response, Confirmed
fixed, Still happening) uses the same value, which the Worker computes once per report. The detail has a Player feedback section
with the same label and, once answered, the response time and the launcher version and game build it came from. The answer
shows only while the report is Awaiting player test; the **Bugs** tab shows a count of the reports whose status is New, read when
the page signs in and each time the Bugs list is refreshed. Neither Investigating reports nor player feedback count.

### Privacy and usage statistics

The online service stores anonymous aggregate usage statistics: player counts, sessions, rooms created and joined,
how many players each room reached and how long it lasted, how many rooms needed the relay,
the Dragon's Crown Pro PC version, the platform (Windows, Linux, Steam Deck, Android) and the country. These statistics do not
store player names, Online names, Friend Codes, account IDs, IP addresses, room codes or friend lists, and there is no
per-player or per-session record, except the Early Story Online record described below and the Boss Battle results of
players who turned on Share Boss Battle Statistics (Boss Battle statistics). The same holds for the party statistics
below.

Android clients use this same lobby and the same `online_protocol`, so Android and PC players can share rooms. The `platform`
a client reports is informational: it never decides who can join, and it is the only device information the service sees
unless the player turns on Share Device Diagnostics (below). Android sessions were counted as Other before platform tracking
learned the name; those rows are not rewritten, and only sessions after the Worker was updated count as Android. Multiplayer
rooms that end after the update also count their platform mix: cross-platform rooms, Android rooms, Android cross-platform
and PC and Android rooms, and Android rooms that **used relay**, meaning the relay carried at least one frame of the room (a
room can also have been direct). The dashboard lists every mix under its full name ("Windows + Android", "Windows + Linux +
Steam Deck + Android") with direct and relayed rooms apart; Steam Deck is its own platform, and Android is never counted as
Linux. Clients that send no new field behave as before.

**Share Device Diagnostics (Android only).** A launcher option on the Gameplay page, Off by default and independent of
Online Play. With it on, the app sends one report after each game run to the lobby's `device.report` (capability
`device_diagnostics`), over the same kind of short sign-in as Share Boss Battle Statistics (`presence: false`). Off discards
the reports not sent yet and stops the measurements at the next game start. Bug reports are separate and keep their own
preview.

- *What a report holds.* Android version and API level, manufacturer and model, SoC manufacturer and model, the CPU ABI and
  core count, total RAM (stored as a range such as 6-8 GB), the GPU hardware name when the kernel exposes it, the display
  size and refresh rate. The Vulkan device name, the driver that ran (Turnip or the system driver) and the one selected
  (Auto, Turnip, System), the driver and Vulkan versions, the compatibility profile and the internal render size, all from
  the run's own Vulkan start (a previous run's driver is never reused). A PanVK run reports no driver, and a choice of
  PanVK, Turnip faux123 or an imported driver is not reported; Turnip Legacy counts as Turnip. The game's title ID and update, the app version,
  the build fingerprint and the FEXCore commit. For the run: how it ended (normal, closed by the player, native crash with
  its signal, Java crash, ANR, freeze, graphics start failure, low memory, ended by the system, unknown), its length and
  time on screen, frames shown, a 14-bucket frame-time histogram (never individual frames), stalls over 15 s, memory
  pressure events, peak and average RSS and PSS, and whether Online Play was on. A value the system does not expose is left
  out and shown as unavailable.
- *What it never holds.* No IMEI, serial number, advertising or Android ID, phone number, account, Online name, address,
  save content, log text, crash dump, token, Trophy Key or file. The report id is random per report, used only so a
  repeated delivery is counted once; the lobby keeps it 30 days, apart from the statistics. The signed-in account only pays
  the rate limits and is not stored with the report.
- *Storage.* One row per report with the day (never the time), kept 90 days. The dashboard groups them; averages, rates and
  percentiles of a group with fewer than 5 runs are withheld.
- *Delivery.* A run's report is queued once, when the launcher records the run's outcome (also when it finds the outcome of
  a run that ended while it was closed), and sent at once or at the next launcher start. A report the lobby answered for is
  removed; one not sent within 13 days is dropped.

- The country is worked out by Cloudflare from your connection and kept only as a count per day (for example "Brazil:
  12 sessions"). The service never keeps your city, region or address for these statistics, and the game never sends a
  country.
- A session is a sign-in of the launcher or the game to the online service that has no counted sign-in of the same
  account in the previous 10 minutes, so a quick reconnect is not counted again and sessions are not a number of players.
  The only count of players is the total number of registered accounts, read from the account table, and the Shared
  Online count below; there is no other per-day or per-player count.
- Shared Online: each sign-in's client project (this port, OpenCrown, another client or an unidentified one, from the `client`
  the program reports about itself) is counted per day with its platform and version, as above. So the dashboard can tell
  how many different accounts each project had, the service keeps one row per day, project and account in which the account
  is replaced by a salted digest (the salt is secret and never leaves the service), kept 90 days and then deleted; it holds
  no name, address, room or time of day, and the dashboard shows only the totals. Rooms of two or more players are counted
  by which projects and platforms sat in them, which project hosted and joined, how long mixed rooms lasted and whether
  they used the relay, never by room, player or code. Relay frames and lobby messages are counted per project in memory
  and written as one total each every 15 minutes.
- The one exception is Early Story Online. The online service keeps, for each account that hosted or joined an Early Story
  Online room, its online name, its account id, how many such rooms it took part in as host and as guest, and when it last
  did. It exists so the maintainer can see who uses the feature; it holds no address, endpoint, room or join code, only the
  maintainer sees it on the same private page, and merely turning the option on records nothing. The game sends nothing
  extra for it: it comes from the room requests the game already makes.
- Gameplay traffic still goes directly between the players' PCs (P2P), except for a pair that cannot connect directly: the lobby forwards that pair's packets unread and unstored. Saves, character names, levels, equipment, gold,
  progress, quests, Ping and FPS are not collected; a sign-in's character integrity (Character integrity, below) is kept only as a
  count per day for each of clean, cheat, editor, both and unknown. Apart from the optional party snapshot below and
  the host character's difficulty in the request that creates a room, kept only as a count per day, the game sends nothing
  extra for these statistics: they come from the sign-in and room requests it already makes.
- A few totals are public (`GET /stats`, server/lobby/README.md): players online, in rooms and in the Lobby, open rooms, the
  day's and the last 30 days' rooms, joins and sessions, the classes in reported parties, and the sessions and accounts
  since the start. The launcher's Home page reads them and GitHub's download count, also while Online Play is off, without
  an account or identifier. Everything else is seen only by the maintainer, on a private, password-protected page.

The online service itself still needs your account, Online name, friends and, while you are in a room, your address and
port to connect you to other players; that is described below and is not part of these statistics.

### Party statistics

The lobby can count which character classes appear in online parties. This is optional on both sides: a game build
sends nothing unless it implements it, a lobby that does not know the request answers `bad_request`, and a build that
never sends it signs in, hosts, joins, uses P2P and the relay and counts in every other statistic exactly as before.
Builds up to 0.9.1 do not send it and keep working unchanged; the lobby accepts it before any build does, so the
service can be updated first. Releases up to 0.9.1 never send it; the first build that does is the one that adds the
observer described below.

- When it is sent: only while Online Play is on and the game is signed in to the lobby, by the owner of a room that
  holds two or more players (a room of one is every online player's idle state, so it is not a party), once every
  player of the room has a live unit and the party has been the same for 3 seconds. The same party is not sent again in
  that room; a changed party is sent once it is stable, at most once a minute. Offline play, Online Play off, a missing
  link or an unrecognised game executable send nothing, and a refused or lost report changes nothing in the game.
- Where the classes come from: an observer at the entry of the game's per-tick update of player units, installed only
  while the game is online and found by signature in every supported build (`dcp_resolve_party`, the same site the
  Cheats hook, which stay off online). It reads each human player unit's slot and class and writes nothing. The slot of a
  room member is the game's own `(member id >> 4) - 1`; a report is made only when every member of the room has a unit
  in its slot, so computer-controlled allies are not part of it and a layout that does not fit sends nothing.
- The host's class is not sent: the report carries class numbers only.

- What is counted: one snapshot of the party, sent by the room's host on the lobby connection the game already has
  (no other connection, address or request exists for it): the class of each party member (Fighter, Amazon, Elf,
  Dwarf, Sorceress or Wizard; a class may repeat) and, when known, the host's class. The client sends class numbers
  only, never text, and the lobby derives everything it keeps from them.
- What is kept: daily counts of how often each class appeared, of host classes, of party sizes (1 to 4), of the
  party composition (the classes of a party in a fixed order, such as `Fighter+Elf`) and of parties with a repeated
  class. At most 227 different counts exist per day, whatever is sent. No player name, Online name, character name,
  Friend Code, account, address, room, session, installation or machine identifier, level, equipment, progress or
  free text is stored with them, and there is no per-player, per-account or per-room history or event log.
- How it is limited: the request passes the same sign-in and limits as every lobby request, then has its own budget per
  lobby, per account and per address, separate from creating and joining rooms. A party has at most as many classes as
  the room has seats and as it holds members. The room keeps a salted digest of the last party counted in it (gone with
  the room), so the same party is counted once per room, also after the host reconnects or resumes.
- Which client sent it: any client may report, under the same rules (Third-party clients). Each counted party also adds
  one to the sender's project (`dragon`, `opencrown`, `other`, `unknown`) and to the room's class (only this port's
  clients, only OpenCrown, mixed, other), both from the lobby's own records of the room's members, never from the
  request.
- The transport is the authenticated lobby connection, so the service sees the connection's account and address while
  it handles the request, as it does for every request; the statistics it retains are aggregate counts without them.
  Only the maintainer can see the counts, on the private dashboard ("Characters & parties").
- Statistics begin when builds that report parties are used. Earlier rooms have no character figures, and the dashboard
  shows "No data yet" for a range without a report rather than zero use.
- Offline play and Online play off send nothing. If the lobby is unreachable or refuses the request, play continues:
  the snapshot is only a best-effort report.

### Boss Battle statistics

Two sources feed the private dashboard's Boss Battle sections. They count different things and are never added together.

**Boss Battle Online counters (rooms).** Kept by the lobby from the room requests Boss Battle Online already makes; the
game sends nothing extra, and only players with Online Play on and in a Boss Battle room appear in them.

- *Parties created*: a Boss Battle room (`0x7f03` > 0) the first time it holds two connected players, once per room. It is
  counted when a guest joins, when an owner tags a room that already holds players (an Early Story room becoming a Boss
  Battle room) and when a seat comes back from its reconnect grace. Before 1.6.0 only the join counted, so a room tagged
  with its players already in it was never counted.
- *Boss plays* (shown as Boss Encounters Started): the host publishing a starting or fighting state (`0x7f04`) for a boss
  under a start number the room had not carried for that boss. Each Fight All boss is its own start. Before 1.6.0 the
  same boss started twice in a row counted once when the state between the two starts was not published. A start the
  host abandons before the arena still counts: this is encounters started, not completed.
- *Unique users*: accounts that were in such a party. Solo players are never in it.

These counters keep their history; 1.6.0 only adds the cases that were missed.

**Shared results (Share Boss Battle Statistics).** A launcher option on the Gameplay page, Off by default and
independent of Online Play and of Enable Boss Battle. With it on, the game reports each Boss Battle result, solo or
multiplayer, online or offline. It is consent to statistics only: these results are never shown publicly. Public
rankings come from Online Play (Leaderboards below), with their own consent per result.

- *Connection.* Results go on their own short WebSocket sign-in with the player's online identity
  (`user/online_identity.ini`, created if missing) and `presence: false`: the player is never shown online, joins no room,
  is not listed in the Lobby, is not counted as a session or an online player, and the cheats are not locked. The lobby
  keeps each result under the account that signed in on that socket; nothing in the payload names a player.
- *When.* An attempt exists from Playable, the point where `boss_battle.dat` records its Attempt; a start abandoned
  before that is not one. The outcome is the one `boss_battle.dat` records (Win, Death, Quit); the arena left without an
  outcome is `unknown`; the session ending with the fight open (title, or a crash found at the next start) is
  `interrupted`. A Fight All run also sends its end (`clear`, `death`, `quit`, or `unknown` after a technical stop).
  Results recorded before the option was turned on, and `boss_battle.dat`'s history, are never sent.
- *What one result holds.* Event id, attempt id, Fight All run id and position, the boss's stable id (`harpy` ...
  `demon_king`, never a translated name), class, level at the start, the character's difficulty (left out for an online
  guest, whose host decides), mode (`solo`, `solo_npc`, `local_coop`, `online_coop`, or `unknown` when the game cannot
  tell a local player from an NPC seat, which needs the cheat hooks), human players and NPC companions, role (host or
  guest), the online fight key, the outcome, fight ticks, fight time, wall-clock time, the save's integrity flags, what
  happened during the attempt, eligibility and its reasons, the port version and the format version. A value the game
  cannot read is sent as null, never guessed. No save, inventory, path, character or Online name, address, hardware
  identifier or secret is in it.
- *One fight, many players.* Online, every player reports the same key: the lobby's room id and the host's start number.
  The lobby counts the fight once (Online Fights Won) and each player's own win in Bosses Defeated, so four players beating
  one boss are one collective win and four individual wins. Solo and local results never share a key. A result without a
  key is counted only individually.
- *Integrity per attempt.* Player 1's character integrity (Character integrity) is read when the session opens, before
  the isolated copy is used, and the attempt adds its own: a gameplay cheat or multiplier on at the start or at any fight
  tick, or a cheat, multiplier or F10 action that changed a value during the session (the same sink that marks saves).
  A flag never clears, so turning a cheat off before the win does not make the attempt eligible. The Boss Battle copy is
  never marked and the campaign save is only marked by its own existing rule. Appearance, accessibility, frame rate,
  resolution, aspect ratio, Ultrawide, renderer and presentation options are not considered. Eligible means: save clean (0), nothing
  during the attempt, and for a win a time of the current timing version that the wall clock allows (a fight cannot
  take longer in game time than in real time, with 5% and 2 s of slack). Unknown integrity is never eligible. A
  cooperative fight is eligible only when every player reported it and every report was eligible. Ineligible results
  still count in the general statistics, apart from clean ones. This is a signal from official clients, not anti-cheat.
- *Time.* Fight time is the engine's simulation ticks from Playable to the outcome, at the 60 per second Boss Battle
  has always used (timing version 1). The engine runs a fixed tick rate and repeats or skips presents for other frame
  rates (Native high refresh rate draws a tick more than once; 30 FPS presents every other one), so by design the same
  fight has the same time at every frame rate. The runtime test was at 60 FPS; Native High Refresh Rate times are not
  ranked until confirmed in a real fight (Leaderboards). Slowdowns slow the game and its clock together, loading
  and transitions before Playable do not count, and in Fight All each boss's time is summed without the Inn checkpoints.
  Whether the engine still ticks while the pause menu is open is not verified; either way a pause can only add time.
  A future change of what time means gets a new timing version, and versions are never compared.
- *Delivery.* The game thread only hands a result to a queue; a background thread keeps it in
  `user/boss_battle_telemetry.dat` (replaced atomically, at most 200 results, results older than 13 days dropped) and sends
  up to 20 per `boss.report`. Accepted and duplicate results are forgotten; a refused one is dropped with its reason in the
  log. With no lobby, a lobby that refuses or a timeout, it retries after 30 s, doubling to at most 30 minutes; a lobby
  without the request keeps them for its 30-minute retry. Turning the option Off discards what is waiting at the next game
  start; a different online identity discards another account's results. Each result says how long ago it was recorded,
  and the lobby marks it late after 15 minutes but counts it on arrival.
- *Lobby side.* Event ids are kept 90 days, so a resent result is a duplicate across reconnects and Durable Object
  restarts; one older than 14 days is refused. Totals per boss, class, difficulty, mode, integrity, eligibility and outcome,
  unique players, Fight All, collective fights and best eligible times per account are kept incrementally and outlive the
  events. Limits: 20 results per request, then per account (burst 10, one per 30 s), per address group (burst 30, one per
  10 s) and for the whole lobby (burst 200, two per second). A storage failure answers `unavailable` and leaves the lobby
  running.
- *Log lines.* `Boss Battle Telemetry: attempt started`, `result queued`, `result ineligible reason=...`, `result
  accepted`, `delivery deferred` and `delivery failed`, with the first 8 hex digits of the attempt or event id only.

### Leaderboards

The launcher shows Players, Characters, Trophies, Combat, Boss Battle, Community and My Records. Boss Battle results
use `boss.report`. Combat uses the same account and persistent delivery code with a separate queue.

**Taking part.**

- *Online Play* plus *Leaderboard Participation* (Online page, Settings tab, under Online play, On by default) and the
  Leaderboards notice confirmed once (`leaderboards_notice = 3`; version 2 added stages, level, classes and the trophy
  collection, version 3 the characters' names, classes and levels and Gold Held, so a player who confirmed an earlier
  version is asked again).
- *Leaderboard Participation Off* is kept per account on the lobby (`lb_participation`), sent in every hello
  (`leaderboard_participation`) and changed live with `leaderboards.participation`. The lobby hides every published record
  of the account from every board, Friends, Show Me, search, the ranked-player count and the trophy percentages, refuses it
  the boards (`not_participating`, quietly: online play goes on), and stores nothing new from it. Nothing is deleted; turning
  it back On shows the earlier records again, never anything played while it was Off. Aggregate statistics already
  counted stay, without naming anyone.
- *Online Play Off* stops sending and reading, and hides nothing: only Participation changes visibility.
- The Online Play Off and Participation Off states show a yellow card on the page (Go to Online, Enable Participation);
  My Records keeps the local records.
- *Consent per result.* Each result carries `share` (Share Boss Battle Statistics) and `publish`, decided when it is
  recorded; a waiting result loses a consent withdrawn before delivery and is never widened. Lote 2's shared results never
  rank. Share Boss Battle Statistics stays independent and is only a Gameplay setting; the page never asks for it and
  never overrides an explicit choice.

**What is measured, and from where.**

| Board | Source | Recorded |
|---|---|---|
| Stages Cleared, Stages Played | The game's own stage-end act (`act 5`) and its kind (`scene+0xe8`): clear mask `0xf07`, game over 3, anything else left. The same signal Boss Battle uses for its Win. | When the stage-end act begins, outside Boss Battle and outside town (round 9); a stage left without it (title, crash) counts nothing. |
| Highest Level | The local player unit's own level and class (the player-unit tick, `dcp_party.h`) at that stage end. | With the stage. |
| Boss Battle and All 20 Bosses | Boss Battle's results (Boss Battle statistics above). | As before. |
| Top Trophy Hunters | The player's shared trophy collection. | At sync (below). |
| Clean Trophy Unlocks | `TrophyService::UnlockTrophy`, the game's own unlock call (the automatic Platinum included). | When the game earns it with a clean save. |
| Gold Held, Characters: Highest Level | The saves, read with the Editor's own `SaveModel` (Characters below). | At sync. |
| Favorite Class | The player's own Stages Played per class (`lb_player`, All Time). | With each stage. |

Not ranked, for lack of a reliable source: gold earned over time (the only gold hooks are spending paths on one build,
so Gold Held is a balance, never a total earned), enemies defeated, score, time played (per class too), quests,
experience, Labyrinth and Tower floors. Each stage is the player's own: co-op members count their own
stage ends. The stage tracker needs the Boss Battle scene hook, located on six builds (not Asia/Hong Kong 1.02 and Europe 1.03).

**Trophies.**

- *Trophy Collection.* The launcher reads `user/trophy/<NP id>/progress_user1.txt` (all unlocked ids and times, older
  than 1.6.0 included) and the list's grades when it is readable, and sends `leaderboards.collection` once per run when the
  collection differs from what the lobby last accepted (`user/leaderboards_trophy_sync.txt`, per account): `np`, `format`
  1, `total` (49 when the list cannot be read: no Trophy Key is needed), a 128-bit `mask` of the ids, known `grades` and
  `times`. Never the Trophy Key, the trophy files, icons or a save. The lobby merges it into what the account already shared
  (a union: an older or restored file never takes a trophy away), writes nothing when it is unchanged, and a new clean
  unlock from the game joins it. It is what the client reports, may include old or imported trophies, and is not proof of
  clean play.
- *Clean Trophy Unlocks.* New unlocks reported by the game with character integrity 0 and no cheat, one per account, set
  and trophy. Previews, Test Trophy Notification, All Four and loaded progress never reach the listener.
- *Popularity.* For one set, of the collections' most common size: accounts whose public collection holds the trophy /
  public collections synced (empty ones included). Never above the population; no rate without a population; players
  who never synced are not counted at all. Total Trophy Hunters (collections with a trophy), Platinum Players, Average
  Completion, the 10 most earned, the 5 rarest earned. The page says how many collections the shares are based on, and the
  rarest list waits ("Not enough data yet") while every earned trophy is held by as many collections; a trophy every
  collection holds is never listed as rare. Names and icons come from the local install; hidden trophies stay hidden.

**Characters and Gold Held.**

- *Source.* `launcher/character_sync.cpp` finds every SAVE0.DAT of a Pro title under `user/savedata` with the Save page's
  discovery, parses it with the Editor's `SaveModel` (no other parser) and asks the character integrity store
  (`CharacterIntegrityReader`) for each copy's marks. Per character: name, class, level (as shown, from its furthest copy),
  difficulty and its integrity over every copy. Never the save, inventory, equipment, stats or a path.
- *Identity.* The port assigns each character a persistent ID in `user/character_lineage.json`. The file records save
  origins, observed characters and the exact copies captured by backup and import. The game's native identity block can
  repeat even across DATA slots. Names, levels and roster order have no part in assigning IDs. Saving to another DATA slot
  gives each copied record an ID of its own, for its looks and stat overrides, linked to the character it was copied from
  (`copies`). Integrity, the Leaderboards and Combat Statistics use that character, so it counts once. A copy is confirmed
  by the same playthrough, by an identical record, by another identical character in the two DATA slots, or by a game
  identity that says it was created in another DATA slot. The AI companions name a playthrough (`slots`): a New Game draws
  28 of them at random and numbers its characters from 1 again, so its first character has the game identity of the one it
  replaces and still gets an ID of its own. An older save of the same playthrough, imported or put back by hand, keeps its
  IDs. The companions are replaced as the game goes on, so the file also keeps the ones each DATA slot had before. When a
  DATA slot holds a campaign that started over but has been played for more than two hours, it can be a New Game or an old
  save put back: the exact bytes the launcher archived keep their IDs, and anything else gets new IDs with a note of the
  character it may be (`doubts`). Such a character reads Unknown while the other one has marks. A replacement with uncertain
  origin starts a separate history. Copies made before this version are linked the first time the save is read. Keep this file with your save backups:
  without it the marks in `online_integrity.dat` no longer say which character they are for, so every character that save
  holds reads Unknown. Characters created later, and saves without marks, stay Clean.
- *Gold.* Gold belongs to a DATA slot of a save (`kDataSlotGoldOffset`, one balance shared by its 16 characters), never to
  a character, and is never multiplied by them. **Gold Held** is the largest balance among the DATA slots, holding at least
  one character, of the saves whose flags are 0 (clean). Without a clean save the largest balance is sent with its flags,
  so it never ranks and a previously ranked balance leaves the board. It is the account's current balance as last synced:
  spending lowers it, and the board follows. All Time only; no weekly or monthly history is invented. The lobby keeps
  one Gold Held record per account, and its cheat and Editor flags only grow, as a character's do: a later snapshot that
  reports the balance clean or unknown (every local integrity file lost or reset) never takes them back, and a snapshot
  without gold hides a flagged record without forgetting its flags. Unknown with no flags recorded becomes clean on a
  later clean report. These flags hold back the Gold Held record only, never the account's characters.
- *Body.* `leaderboards.characters`: `format` 2, `characters` (up to 64: `id`, `name`, `class`, `level`, `difficulty` when
  the game names it, `integrity` 0-3 or absent when unknown), `gold` `{amount 0-99,999,999, integrity}`. A snapshot with a
  save that cannot be read (the game may be writing it) is never sent; a PC with no character sends nothing, so it never
  erases what another install shared.
- *Lobby.* The snapshot sets which characters are active. Inactive and legacy records remain stored under their own IDs.
  An identical snapshot changes nothing. A character ranks with the highest level it had while its save was clean (`clean_level`): a later
  Editor change or cheat on that save freezes the ranked level and its difficulty. Older records with no confirmed
  clean difficulty keep their level in the unfiltered board. Unknown integrity never counts as clean. With several
  installs the last synced snapshot is the account's.
- *When.* The launcher (Online page, also when the Leaderboards page is never opened) checks the save files every minute
  while Online Play is on and reads them only after they changed; the game process does the same every minute, once the
  files stayed unchanged for a minute, so it also works with Show this launcher Off. Either sends only when the body
  differs from what the lobby last accepted (`user/leaderboards_character_sync.txt`, per account) and only with Online
  Play, Leaderboard Participation and the notice (version 3) confirmed.

**Favorite Class.** Each player's class with the most Stages Played (All Time), then the most cleared, then the game's
class order; never the highest-level character and never the community's popularity. A player without stages shows a
dash. It is shown on the Players boards and in My Records.

**Community classes.** Two breakdowns, never mixed, each a share of its own total: Most Played Classes (Stages Played per
class by public players) and Most Created Classes (characters in public synced saves, any integrity). Time per class is not
measured and not shown. Also Total Characters, Ranked Characters (with a clean level) and Most Played Class.

**Boards.** Players: Stages Cleared, Stages Played, Highest Level (period, class, scope, search), Gold Held (All Time,
scope, search). Characters: Highest Level (All Time, class, difficulty, scope, search by player or character name; several
characters per player). Boss Battle: Most
Bosses Defeated, Fastest Boss Kill, Boss Mastery and All 20 Bosses (Fight All): Fastest Clear, Most Clears, Best Progress.
Trophies: Top Trophy Hunters (collection: platinum, gold, silver, bronze, total, completion) and Clean Trophy Unlocks.
Periods are UTC weeks (from Monday) and months by the lobby's clock; All Time is never removed. Ties: the earlier result,
then a fixed order. Every competitive board is Clean Play Only; the collection board says it is not. Search matches the
saved Online name (case-insensitive) and shows real ranks.

**Integrity and time.** Unchanged from Boss Battle: cheats on, used or turned off before the end, multipliers, gameplay
Editor changes and unknown integrity keep a result off the competitive boards. This is decided by each result's own flags
on the lobby, whatever `CLEAN_ONLINE_REQUIRED` says (Character integrity below): a player with cheats or an edited save may still
play online where the lobby allows it and read the boards while taking part, and none of their results ranks. The shared
trophy collection stays apart from the clean competitive boards; cosmetic changes, graphics, accessibility,
Vulkan, resolution, aspect ratio, Ultrawide and Native 120 FPS do not. Native High Refresh Rate wins count but their Boss Battle times do
not rank until that timing is confirmed in a real fight. Integrity flags are a signal from official clients, not
tamper-proof anti-cheat.

**Combat.** Five boards per character: Total Damage, Highest Hit, Enemies Defeated, Critical Hits and Damage Taken. The
game process reads them from the game's own damage function on every supported build (by table on the six local
executables, by signature on CUSA10209 1.02 and CUSA10487 1.03). Total Damage and Highest Hit are the HP an enemy actually
lost to a hit by a human character, so overkill is not counted. Critical Hits is the game's own
critical flag on such a hit. Enemies Defeated counts the hits that take an enemy from alive to 0 HP, the game's own death
test; an enemy at 0 HP takes no further hits. Damage Taken is the
HP a locally controlled human character lost. Barrels, boxes, traps, captives and other objects are not enemies; AI allies
credit nobody. Healing Done is not tracked: the game restores HP on paths that do not say who
healed. Damage over time from status effects is not seen.
An adventure is one stage, solo, local co-op or online: it closes at the stage's end act (cleared, game over or left), or
on reaching town or the title without one. Each floor of the Labyrinth of Chaos and the Tower of Mirages is a stage. Combat counts what was done, not a win: a stage left or lost still records
its damage, hits and defeats, while Stages Cleared and Boss Battle wins keep needing their own results. The host applies
the enemies' damage for the whole online party: it counts the hits of its own seats itself and sends each guest's
cumulative totals to the guest through the room's private internal attribute `0x7f05` every 5 seconds and once more when
the stage ends. The guest keeps the newest values that never go backwards, accepts them only from the client that owned
the room when its adventure opened and only for a seat it controls with the same class and identity bytes, and then saves
and publishes that character as its own. The host never publishes a guest's totals. Projectiles, spells, summons and
mounts reach the same damage function, so their effective hits follow the same rule. Each PC counts only the HP a hit
really removed, and a cumulative snapshot replaces rather than adds, so a repeated, late or replayed update counts once.
An old host that does not send `0x7f05` leaves its guests' dealt totals at
zero; the guest's local record is kept, but its competitive result is not published (the log says the host's combat
results are unavailable). The lobby sends the attribute only to clients that declare `combat_room` support. The host starts a record for every remote seat, so a guest
that deals no damage still gets an authoritative zero; a guest whose own seat never appears in the snapshot is left
unpublished the same way. A character the save does not name yet, or whose identity cannot be told from another's for now,
keeps its totals aside until a save of its campaign names it (Character integrity, below). The other characters in the
adventure keep their local records and are ranked according to their own eligibility:
its totals are sent when publishing is on, no cheat was on or used during the adventure, and that character's own
integrity is clean. The batch id is the adventure's, so a retry, a reconnection or a recovered checkpoint is accepted
once. The character snapshot is sent before the batch, since the lobby judges a batch by the characters it last received.
The game log always carries `Combat Statistics:` lines: the start with the mode and whether this PC is host or
guest, a snapshot every 15 seconds while the totals change, the remote results sent or applied as they change, the end
with the outcome and each character's seat, integrity and verdict, and each batch queued, sent, accepted or refused.
Combat records publish under the same Leaderboards notice and Leaderboard Participation as every other board; there is no
separate confirmation. While an adventure is played its totals are checkpointed on this PC at most every 5 seconds, so a
game closed mid-stage loses at most those seconds: the next start saves the checkpoint locally, once, and sends the
characters that were eligible when it was written. A cheat used during the adventure rewrites the checkpoint at once so it
names no one to rank, a change of a character's integrity writes it again at once, and an adventure that becomes
incomplete removes it, so a game that dies afterwards never ranks a stale verdict. Saving locally, the send queue and the
Worker all key on the adventure id, so a checkpoint, a normal end, a recovery and a retry count once. The
admin dashboard's Combat Statistics section shows the stored totals, per class, and the batch answers by reason
(kept 30 days, counted from the first batch this Worker version received).
My Records shows local totals and competitive records side by side. The Worker assigns the week and month at first
acceptance, using UTC. Damage Taken lives in `lb_combat`, the other four in `lb_combat_stats` (sums, and the largest
hit), one receipt per batch and account in `lb_combat_receipts`. Every amount travels as a decimal string and is
compared as a 64-bit integer.

**Version.** The hello's `capabilities.leaderboards` is 5 for Combat. Format 4 added characters, Gold Held, Favorite Class
and Community classes. Format 3 added Participation and the collection. A tab or board needing more says "Unsupported server version" with both numbers,
and the launcher log has one line per sign-in (`Online: lobby <url> greeted (...): lobby protocol 1, online protocol 1,
leaderboards capability N, this launcher uses 6`) and one per mismatch (`Leaderboards: <tab> needs leaderboards capability
N; the lobby answered M`). A capability is read only from a greeting: a link greeted by an older lobby keeps its number,
so while a page or a sync needs more, the launcher signs in again after 0, 4, 8 ... up to 30 minutes, which picks up a
lobby updated in the meantime. A failed leaderboards request writes `Leaderboards: <op> answered <code>`.

**Failures on the lobby.** A read that throws answers `unavailable`, logs `lobby: <op> error: <stack>` and counts
`error:<op>:<message>` in the health keys, which the admin dashboard lists as Leaderboards Errors. Parts of an answer fail
alone: Summary's ranked totals and Community's class figures are left out (the launcher shows a dash, never a zero) while
the rest of the answer, and every other operation, still goes. The Durable Object's SQLite refuses a compound SELECT of
more than 5 terms; the local SQLite of the tests enforces the same limit (`server/lobby/local/host.js`).

**Lobby side.** `src/leaderboards.js`, `src/trophy_collection.js`, `src/character_snapshot.js`. Tables `lb_boss`, `lb_run`,
`lb_player` (stages and level per period, account and class), `lb_characters` (one row per account and character id:
name, class, level, difficulty, flags, clean level), `lb_gold` (one balance per account), `lb_trophy_sync` (one row per account and set: mask, grade counts, times),
`lb_trophy_grades`, `lb_trophies` and `lb_trophy_hunters` (clean unlocks), `lb_participation`, plus the earlier
`lb_events`, `lb_encounters`, `lb_pending` and `lb_notes`. A board is computed once per filter set and kept 5 to 60 s;
totals and trophy figures 30 s; a participation change clears them. The admin dashboard shows stored and public
collections, shared trophies, clean unlocks, platinum players, average completion, the top 10 and sync failures.

### Comms Wheel

A radial wheel of eight fixed cooperative messages, for online rooms of two or more players. It is not text chat: nothing
is typed and no text travels. Clockwise from the top: Ready, Hello, Need help, Let's go, Group up, Follow me, Good job,
Thanks. The message is shown through the game's own greeting balloon of the sender's player, so its place, font,
duration and Player 1 to 4 colour are the game's; only the text it carries is replaced. Each client looks the message id up
in its own Menu & Subtitles language (`src/comms_text.c`, the same ten languages as Boss Battle), so an English player
reads "Need help" while a Brazilian Portuguese player reads "Preciso de ajuda".

- **Controller.** Press the configured Controller Comms Wheel Shortcut (**View / Back + D-pad Up** by default; configurable
  in Controls > Controller shortcuts to `View / Back + D-pad Up`, `L1 + D-pad Up`, `R1 + D-pad Up`, legacy `D-pad Up`, or
  `Off`) once: the wheel opens and stays open. Bare D-pad directions pass to the game unchanged unless `D-pad Up` is
  explicitly selected. Move the right stick to pick a sector (the pick stays when the stick returns to the centre), press
  Cross (A) to send and close, or Circle (B) to close without sending. While the wheel is open the game sees no opener
  buttons, D-pad Up, right stick, Cross or Circle.
- **Keyboard and mouse.** Press the Comms Wheel key (T by default, rebindable in Controls) once: the wheel opens and stays
  open. Pick with the mouse or with the direction keys (the left and right stick keys, WASD and the arrows by default),
  send with the left mouse button or the Cross key, cancel with Escape or the right mouse button. While the wheel is open
  the mouse buttons, mouse motion, Escape and the direction keys do not reach the game.
- **When it opens.** Online Play on, a room of at least two players, and this player's unit running in the game.
- **Limits.** One message every 2 s from a player; a receiver accepts one every 1.5 s per sender slot.
- **Network.** Peer datagram type 9 (see Peer transport). Builds without the Comms Wheel ignore it and show nothing.
- **Native hook.** One hook at the text call inside the game's greeting balloon function, found by its bytes on every
  supported build (`src/comms_bridge.cpp`); the balloon is shown from the player unit's own per-tick update, the same
  site as the party snapshot. Located on the six builds with a local executable (the release matrix of
  `tools/test.ps1`); Asia/Hong Kong 1.02 and Europe 1.03 rely on the same structural search and are unproven.

### Comms Wheel statistics

The Comms Wheel (eight fixed cooperative messages) reports how often each message is sent, so the private dashboard can show
which ones are used. A client sends `comms.report` with eight counts, one per stable message id (0 Hello, 1 Thanks, 2 Good
job, 3 Follow me, 4 Group up, 5 Need help, 6 Ready, 7 Let's go), at most once every two minutes and not while it has nothing to
add. The lobby keeps one total per id and nothing else: no text (the messages are ids, never words), no player, account,
address, room, time of use or history. The dashboard's "Comms Wheel" section shows Total Uses, each message with its count
and share, and the most used message. Offline play, Online play off and a lobby that predates the request send or lose nothing
that matters: an older lobby answers `bad_request` and the client drops the counts.

### Custom appearance online

Each player's Editor look (character_appearance.dat) is drawn on every client of the room. Only a recipe travels: the
class, the colour preset the character is drawn with and the parts it changes, each by a stable network id with an
optional colour and a hidden bit. Every client builds the textures from its own game files with the same code as a saved
look (`launcher/appearance_runtime.cpp`), so builds that share the character files draw the same look. No texture, save
or file crosses the network.

- **Recipe, schema 1** (`src/appearance_net.h`): `[schema][class 0-5][preset 0-4][n]` then `n` parts `[id][flags]`
  (bit 0 hidden, bit 1 coloured) with `[r g b]` when coloured; ids per class are fixed in `PartTable`, labels are not ids.
  At most 16 parts, 84 bytes; a Fighter with four changed parts is 21 bytes. Unknown schema, class, preset or part,
  duplicates, bad flags, truncation or trailing bytes: the player is drawn native.
- **Lobby.** A client that declares `appearance` in hello publishes its look with `room.appearance` once its seat exists,
  and again only when the look the game draws for it changes (`null` = native). The lobby keeps it with the seat, answers
  create, join and resume with the other members' looks (`appearances`), relays each change as `room.appearance` to the
  members that declared `appearance`, and forgets it with the seat. It reads only the envelope (schema, hex size) and
  never logs or counts the look. Clients that did not declare `appearance` get nothing and are drawn native by the others.
- **Drawing.** A unit in another player's seat (seat owner 1) wears the look of the member whose Matching2 member id maps
  to that party slot, while its class and preset match the recipe; it never wears this client's saved looks. Textures are
  reserved at launch per class and preset (3 each, `PLAYER/<CLASS>0N_NETk.FTX` and its default weapons) and filled off
  the game thread; a look built after the game created the unit shows from the next time the unit is created. Default
  weapons follow the saved-look rule: replaced only while the game would draw the default one. With Online Play on, the
  Fighter model with helmet copies is always served so another player's hidden helmet draws as it does locally.

### Advanced Camera online

Camera Mode and Camera Zoom (docs/GRAPHICS.md) are each player's own and never sent: the host and every client choose
theirs, and nothing in the lobby, the room or the game's messages changes. The game's camera stays the host-replicated
one: its target and zoom still arrive from the host, the shared-camera clamp still keeps every player inside that view,
and enemies, map records and the off-screen tests still use it, so a player's camera choice cannot change what another
PC simulates. Follow Player follows the one character this PC controls (as host or client); Character integrity,
cheat detection, Combat Statistics, Boss Battle and the Leaderboards treat it as the visual setting it is, like True
Ultrawide. A wider zoom shows more of the stage than the game's own view, as True Ultrawide does at 21:9 and 32:9 and
True Aspect Ratio above and below at 16:10, 4:3 and 5:4.

### Character integrity

Competitive integrity belongs to each character, never to the account or the save: one account may hold clean and edited
characters, and an edited one never keeps the others off the Leaderboards. Clean Character means the system has proven no
gameplay change or cheat use for it; it is not a retroactive certification and not anti-cheat. Marks are kept per
character since version 2 of `online_integrity.dat`. An Editor Apply marks each character whose record changed beyond its
name and colour (Editor Used), and the shared scope for any other byte (gold, storage, shared progress). The
bit covers every gameplay control of the Editor, not only the Inventory page: the Character Editor's level, skill
points, gold, HP, stats and difficulty too. The
Appearance Editor is never a gameplay change: custom colours, hidden parts, Hide Helmet, Wizard Hood and Fighter Helmet
styles, weapon and shield looks, Randomize and Reset live in `character_appearance.dat`, and the native colour and name
are masked, so opening it, applying looks or syncing them online marks nothing.
A cheat marks only what gained from it, when it changed a value: the character of the human seat this PC controls that
the unit belongs to (Infinite Health, Mana, Lives, Arrows, Skill Uses, Durability, Movement Speed, Add Skill Points, Level
Up, the F10 health refill), the shared scope for gold (Infinite Gold, Add Gold), and the characters of this PC's human
seats for party-wide effects (damage and experience multipliers, one-hit kills, skill point protection and budget). An AI
ally's or an enemy's gain (Infinite Ally Health and Mana) marks no save; it still ends the session's eligibility. A cheat
whose character is not in the saved file yet (a new character, or a save being written) is kept under that character's game
identity, and becomes its own once the game saves it; no other character is touched. When the game cannot tell which
character gained, the shared scope is marked unresolved, and every character of that save without marks of its own reads
Unknown Character Integrity until the game writes that save with a character played since; from then on the mark is kept
on the characters played since, and no other one is reached by it. `user/online_integrity_pending.json` holds what the save
was before the cheat, to compare them. When the game closes without such a save, the next start keeps the cheat for the
save and drops it from the characters. Without that file the mark is kept on every character the save held. A cheat the file
could not take is tried again at the next save.
That comparison is only for a cheat used while the campaign in memory is not known. Otherwise the game's own working data
says which campaign is being played (its companions, DATA slot and play time), and each loaded game or New Game has an
identity of its own for as long as it runs. A cheat marks its character when it takes effect if that campaign's DATA slot
already holds the character. If not (a New Game before its first save, a character just created), the cheat waits in
`user/online_integrity_pending.json` with the campaign that earned it and goes to the character its first save, or Save As,
creates. It never marks the character the New Game replaces. Another campaign, or closing the game without saving, drops it.
When the campaign is known but the character is not, only the characters that can be the one read Unknown: the local players,
or the characters the campaign saves. Combat totals of a character with no save wait the same way in
`user/combat_statistics_waiting.json`, outside the local records. Neither file is ever sent: the lobby receives a batch only
once the save names its character, with one batch id however often the delivery is repeated. The stage's own result (the
Stages Cleared board) waits beside them in `user/stage_results_waiting.json`, at most 64, for the online account it was
played with, and is sent once, under the id it already had, with the integrity of the character the save names. Only a
result that no cheat touched is kept; a cheat during the stage already makes it unranked when it ends. A result is kept
once per id, per account (another account's results wait for it) and per campaign: it is never given to a character of a
campaign the save does not name it in. When no character can be told anymore it is sent with unknown integrity and does not
rank; results older than 13 days are dropped; with sharing or Leaderboard Participation off the file is discarded. The file
is written atomically under a lock; an unreadable file is moved to `stage_results_waiting.json.bad` (`.bad1`, ...) and a
newer one is left alone. `combat_statistics_waiting.json` follows the same file rules. A result leaves the file only after the delivery queue holds it on disk. A game killed in the middle of
a stage loses that stage's totals of a character that was never saved. Characters an unresolved mark of this version covers,
and their copies, stay
Unknown: the mark does not say which of them gained, so none is proven clean, and none is counted as a cheat. When the game identity names several characters of the save
that are not confirmed copies of one, only those characters are marked unresolved and read unknown; the save keeps the cheat.

*When marks are written.* The gameplay code that detects a cheat only records it in memory, where it counts at once in every
integrity this process reads; a thread of its own writes it to `online_integrity.dat`. While a mark is not in the file yet
no character snapshot is sent and no waiting result is resolved, so nothing goes out as Clean in between. A write that
fails is tried again, and once more when the game saves and when the process ends in an orderly way. A stage result that
`stage_results_waiting.json` cannot take because the file is busy or could not be written stays in memory, at most 16, and
is tried again; one that can never be kept is sent without a character, does not rank, and the log says why. A crash or a
killed process loses only what was recorded in the last moments before it.

*Recovery of earlier marks.* Up to version 2.1.0 a cheat whose character was not known was kept on the whole save, or on
every character it held, although at most one of them used it. Those files (versions 1 to 4) are recovered once, the first
time the launcher reads them or the game starts, without a connection: a character whose only mark is that collective one is
eligible again and reads Clean Character from then on. This is a product decision, not a proof that it never cheated, so
the technical history stays: the character and the save keep a recovered flag (`kIntegrityRecovered`), the save keeps the
cheat for Gold Held, and an older file (versions 1 to 4) is copied to `online_integrity.dat.v<version>.bak` before the new
one replaces it: the copy is written atomically, never replaces another file (a different earlier copy makes
`.v<version>.1.bak`, up to `.7`; a file this version itself wrote needs only its first copy), and when it cannot be made the file is not replaced: no new mark could be written
either, so every character reads Unknown until it can, and results waiting for their character keep waiting. The file version decides, never the bits alone, since this version records the same bits for a cheat it cannot
attribute now. Not recovered: a proven cheat or Editor mark, a cheat still waiting for the save, a cheat one of the
characters sharing a game identity received, marks whose character ledger was lost, a damaged or newer file, and any flag
the lobby was already sent. The recovery is written atomically under the file's lock; when the lock is held it is applied to
what is read and written by the next reader. A new cheat or Editor change marks the character as before, and the lobby
ranks what a recovered character does from its next snapshot on. Results the lobby received while the character was unknown
stay unranked: it keeps only their id and a count.

Every write of `online_integrity.dat` also writes `online_integrity.dat.last` first, the marks as last written; when the
main file then cannot be written, the previous `.last` is put back. The main file is always read together with it, whatever
its version. Marks that an older file put back by a restore, a manual copy of a backup or an old `.bak` lacks are added
back and the file is rewritten, so a character that got a cheat or Editor mark after the recovery is not recovered a second
time, and a later ambiguous cheat keeps the character unknown. A missing main file is read from `.last` the same way. A
damaged main file stays damaged: every character reads unknown. A `.last` that cannot be read, or that a newer version
wrote, also reads every character as unknown, and so does a damaged one without its main file; next to a good main file a
damaged `.last` is ignored. It cannot help when every local copy is gone, when the old file comes back together with an old
`.last`, or when `.last` is damaged; in those cases only the lobby still remembers the mark, and it never lowers one.

An unknown character says why in the launcher: undetermined history, an identity awaiting the next save, an integrity file
that is damaged, one that could not be read now, or one written by a newer version. The game log, and the session facts of a bug report, carry
`Character integrity: store` (version, proven, recovered, undetermined and waiting marks, and the migration),
`Leaderboards: character integrity:` and each character Combat Statistics could not identify yet or identified later.

A character with no marks whose game identity another character of the same save shares, and that character has marks,
reads unknown too: the two cannot be told apart. They can when their playthroughs differ, or when two DATA slots of one
playthrough were each played on and created characters with different names, and then each keeps its own integrity. Unknown is kept for these, for an integrity file that cannot be read or
is newer; never for a character only because it is older than this system.
A confirmed copy in another DATA slot is the same character: a mark on any copy is the character's, saving over a DATA slot
or deleting one copy clears nothing, and a cheat an earlier version kept on every copy because it could not tell them
apart becomes the character's. The Editor, the Saves and Online pages, the Leaderboards and the running game read it in one
place (`CharacterIntegrityReader`). A result whose character is not known yet is Clean only when nothing in the save is
marked; it never takes another character's marks. A New Game in the same DATA slot is another playthrough: its first
character repeats the identity of the one it replaced and inherits no mark, while copies of the old one keep theirs. When a
save has no companions to compare, a repeated identity within a DATA slot still names one character. The lobby never takes back a cheat or Editor flag it was sent for a
character ID: a later snapshot can add flags or prove an unknown character clean, not clear them.

A character's integrity is the union of its marks across saves with the same persistent ID, so an edit proven in one copy
is never hidden by another copy; it is Unknown
only when a copy cannot be read and no copy has marks. Two independent characters that happen to share the game's
identity bytes are never merged: one's marks never classify the other. The shared scope's integrity is Gold Held's, shown
as its own resource state.
Items carry no identity of their own, so an item edited into storage and later taken by another character is not
followed: that character stays clean. A version 1 save-wide mark is migrated when its save is next read: characters
character_overrides.dat proves edited (an entry that names their identity) become Editor Used, every other
character stays clean, and the shared scope keeps the old bits with an unattributed flag, and with the recovered flag when
no character is proven. That unattributed flag
on a character, left by an earlier build's migration, is history and makes no character unclean. Save backups are not
used as evidence: they are taken before Editor Applies, imports,
restores and on request, so a difference between two mixes play, imports and edits, and backups can be deleted.
The file stays version 1 until a scoped mark exists and version 2 until a mark is unresolved, waiting or recovered, which
makes it version 5; versions 3 and 4 are only read. Builds that do not know version 5 read it as unknown and never replace
it. The launcher and every
game process hold an OS lock on `online_integrity.dat.lock` while they read, mark and write the file, so no writer
replaces marks it did not read; the OS drops the lock with a process that dies. An Editor Apply that fails takes back only
the bits it added, never marks written meanwhile.

The hello's `integrity_flags` are those of the characters this PC plays in the party the game shows (the whole save's
before one is shown, never a reason to refuse the sign-in). Clients with the `integrity_update` capability send
`session.integrity` again whenever that value changes (a character chosen or switched, a local player joining or leaving,
a new mark, another save), at most once a second and always just before creating or joining a room, without reconnecting.
Under `CLEAN_ONLINE_REQUIRED` the lobby refuses only room create and join, by the latest value; a sign-in is always
accepted. Older clients keep their hello's value. My Records and Local Records carry no integrity of the account: the
characters list shows each one's own and how many are clean, edited or unknown, and the results not ranked are counted per
reason. The Leaderboards' Characters, Combat, stage and Boss Battle results use the character's own integrity, Gold Held
the shared scope's, and a player's boards add up the eligible results of their characters. A clean character in a room
with an edited one keeps its own records; the Boss Battle encounter rules for online fights are unchanged.

New looks and stat overrides store the persistent ID of their owner. The runtime checks the mounted save and uses a look
or override when it can identify the owner. If the running game presents the same native ID for several characters in
one save, it uses the native appearance and stats until the owner can be told apart. Legacy entries remain stored and
are only used while their original binding still matches.

## Third-party clients

Other programs may use this lobby and play with this port's players, as long as they speak the protocol below and behave
like a good neighbour. This section says what such a client sends, what it leaves alone and how the wire looks. The code is
the reference: `server/lobby/src/lobby.js` and `relay.js` for the lobby, `src/net/peer_socket.cpp` for the peer transport,
`src/net/relay_frame.cpp` for relay frames. Contributed by Nezara (OpenCrown) in PR #112 and adapted here.

### Signing in

Send one `hello` per connection:

| Field | What to send |
|---|---|
| `proto` | `1` |
| `game` | `DragonsCrownPro` to share rooms with this port's players. Rooms are only found and joined within one `game` value, so another value gives a separate room pool (friends still work across). |
| `account`, `secret` | A 64-bit account id as a decimal string and 64 lower-case hex characters, made once per install and kept. Use a secret made for this lobby, not one used elsewhere. |
| `name` | 1 to 16 letters, digits, `-` or `_`, like the launcher's Online name. |
| `online_protocol` | `1` (`src/net/online_version.h`). Rooms of another value are not offered and cannot be joined. |
| `client` | Your client's name, for example `OpenCrown`: 1 to 16 letters, digits, spaces, dots, underscores or dashes, starting with a letter or digit. This port sends `DCP-PC`; its builds before the field send none. Anything else, or a value that is not text, is kept as none; it never refuses the sign-in. |
| `version`, `platform` | Your own version and platform (below). |
| Feature flags | Only what you implement: `relay: true` only with a working relay path, and `story_session`, `boss_battle_session`, `appearance`, `combat_room` only with those features. `integrity_flags` only when it is true for your client (see Character integrity). |

Unknown fields are ignored, and so should be unknown fields and events the lobby sends you. A refused `hello` is final for
that connection: do not retry it in a loop.

**Projects.** The lobby maps `client` to a project with one registry (`PROJECTS` in `server/lobby/src/metrics.js`; the
launcher's `kClientProjects` in `launcher/online_view.h` mirrors it and a test keeps the two equal). Names are compared
without case, spaces, dots, underscores or dashes:

| `client` | Project | Shown as |
|---|---|---|
| `DCP-PC` | `dragon` | Dragon's Crown Pro PC |
| `OpenCrown` | `opencrown` | OpenCrown |
| any other valid name | `other` | Other client |
| none (every build of this port before the field, and any older client) | `unknown` | not named |

The launcher reads a row with no usable `client` through its version as well, for presentation only: the old Worker
omits the key and the new one sends `""`, and both read the same. An empty `client` with a strict `X.Y.Z` version (the
only form any official release of this port has ever reported, 1.7.0 and 2.0.0 included) is shown as Dragon's Crown Pro PC;
an explicit `OpenCrown` is never one, and an empty `client` with a blank or other-shaped version stays unidentified: a
neutral icon, no project name, listed under All only. This is never authentication or an integrity proof, and the admin
dashboard keeps its own historical `unknown` count.

A new project is one registry entry on each side. The project is what the client says about itself: it is shown to
players and counted on the dashboard, and it never grants, refuses or skips anything.

**Version and platform.** What other players see is normalised by the lobby; nothing is invented:
- `dragon` and `unknown`: `MAJOR.MINOR.PATCH` only (`2.1.0`). Anything else is shown empty with
  `version_unrecognized: true`, which the launcher reads as **Unrecognized version**. The one exception is an `unknown`
  client on Nintendo Switch, which may also report `MAJOR.MINOR` (`18.4`).
- `opencrown` and `other`: an optional `v`, then 2 to 4 dotted numbers and an optional pre-release of up to three
  dot-separated parts (`1.4`, `v1.4`, `1.4.0`, `1.9.6-beta`, `v1.9.6-beta`); a leading `<client> `, `OpenCrown ` or `OC `
  is dropped, so OpenCrown's `OpenCrown 1.4` reads `1.4`. The `v` is never kept: the launcher adds one, once.
- `platform`: `Windows`, `Linux`, `Steam Deck`, `Android` or `Nintendo Switch`, accepted in any case and with `win32`,
  `win64`, `steamdeck`, `steam_deck` or `steam-deck` style spellings (`nsw` and `switch` also read as Nintendo Switch).
  Anything else is shown empty (**Unknown platform**). Statistics that keep a fixed set of platforms count Nintendo Switch
  as `Other`.

**Nintendo Switch port (`NX_` names).** A third-party Nintendo Switch port of this project (PS4NX) puts `NX_` before the
player's name and, when its player chooses this lobby, signs in with `platform` `NSW`, a `MAJOR.MINOR` version and no
`client`. It is shown as `v18.4 · Nintendo Switch` with no project name, listed under All only. The name prefix is never
read: only the fields the client sends are.

**Unrecognized version · Unknown platform.** A Lobby row reads this way only for a client that sent no `client`, a
version that is not `MAJOR.MINOR.PATCH` and no platform this lobby knows. OpenCrown 1.4 cannot produce such a row: it
sends `client`, its version is accepted as above, it sends its platform, and it does not publish itself to the Lobby.

### Operations to leave alone

Unless agreed with the maintainers, do not send `incident.*` (bug reports and crash dumps go to this port's tracker),
`comms.report`, `boss.report`, `device.report` (they feed this port's statistics) or `leaderboards.*` (its boards).
Nothing in the lobby or in the official clients depends on them, so leaving them out breaks nothing: your rooms are
simply not counted there. `party.report` is accepted from any client under the contract in Party statistics; it is
attributed to the sender's project.

### Rate limits

The lobby is shared and runs on a quota. Keep well inside its limits:
- Keep the connection with a text `ping` every 20 s; after a drop, reconnect at most once a second and give up after about
  25 s. Send `room.resume` first after a reconnect.
- Stay far below 20 requests a second per connection, and below one room operation (`room.create/join/leave/search/
  resume`) a second.
- The game repeats `SetRoomDataExternal` and `SetRoomDataInternal` every few frames: answer repeats that change nothing
  locally instead of sending them. A real attribute change more than once a second for long is refused.
- Send `udp` after binding the game socket and after each reconnect; send `endpoint` only with a real STUN or UPnP result,
  and only when it changes.
- A `limit` answer, an unknown op or an oversized frame is a strike; 30 strikes close the connection. Back off on `limit`
  and honour `retry_ms`.
- Relay: under 300 frames and 96 KiB a second per connection, nothing while not seated, and stop when `relay.closed` arrives.

### Reserved 'DN' types

Peer datagram types `0x40` to `0x7f` are reserved for third-party extensions and are never assigned by this port. Official
clients from this version on drop them on receipt before looking at the link: they do not keep a link alive, do not move
its address and get no answer. Older official clients ignore their content too, but still count one on a connected link
as traffic of that link (liveness, and its address after 3 s). Use them for traffic only your own clients understand, and never reuse an assigned type
(1 to 9; type 7 always closes the link).

### Protocol overview

**Lobby envelope.** A WebSocket (`wss`) carrying one JSON object per text frame, at most 32768 characters. A request is
`{"op": name, "seq": n, ...}` with `seq` from 0 to 2^31-1; its reply is `{"re": n, "code": "ok", ...}` or
`{"re": n, "code": error, ...}`. An event is `{"ev": name, ...}`; events caused by a request come after its reply. A
connection gets 3 frames before it must have signed in, so send `hello` first. Binary frames are relay frames (below).

**Requests.** `hello`, `worlds`, `udp`, `room.create`, `room.search`, `room.join`, `room.leave`, `room.resume`,
`room.set_internal`, `room.set_external`, `room.kick`, `room.appearance`, `chat`, `presence.set`, `friends.list`,
`friends.requests`, `friends.add`, `friends.accept`, `friends.decline`, `friends.remove`, `lobby.publish`, `lobby.list`,
`session.integrity`, `party.report`, plus the ones to leave alone above. Rooms come back as a full room (create, join,
resume: members, attributes, the room `key`) or a brief one (search). Members, search owners, friend rows and Lobby rows
carry `version`, `platform` and `client` as described under Signing in.

**Events.** `room.member_joined`, `room.member_left`, `room.owner`, `room.internal`, `room.kicked`, `room.appearance`,
`peer` (a member's address and port, and LAN candidates when both sides share the observed address), `peer.gone`,
`relay.closed`, `chat`, `friend.online`, `friend.offline`, `friend.request`, `friend.added`, `friend.removed`. Events for a
member whose connection dropped are held for 30 s (at most 32) and delivered after `room.resume`.

**'DN' peer datagrams.** One UDP socket per game (port 3658 by default). Every datagram starts with 12 bytes, little
endian: `'D' 'N'`, version `1`, type, the receiver's link tag (u32) and the sender's link tag (u32). Types: 1 HELLO,
2 HELLO_ACK, 3 DATA, 4 ACK, 5 PING, 6 PONG, 7 CLOSE, 8 PUNCH, 9 COMMS; 0x40 to 0x7f reserved (above). Anything that is not
HELLO, HELLO_ACK or PUNCH is accepted only on a connected link whose two tags match.

**Handshake.** HELLO and HELLO_ACK are exactly 48 bytes: the header (a HELLO has receiver tag 0), the sender's account
(u64), the target's account (u64), the sender's link nonce (u32) and the first 16 bytes of HMAC-SHA-256 over bytes 0 to 31,
keyed with the 16 bytes of the room `key`. A receiver accepts it only for its own account, from an account the lobby
introduced with `peer`. Either side's valid HELLO or HELLO_ACK connects the link, at the address it came from; every valid
HELLO is answered with a HELLO_ACK. The caller sends HELLO to every candidate address every 100 ms (250 ms after 3 s), also
through the relay after 2.5 s, and gives up after 15 s.

**Reliable messages.** DATA carries `seq`, cumulative `ack`, a 32-bit `sack` and a first/last fragment flag byte, then up to
1150 bytes of payload; messages are up to 0x40000 bytes, delivered whole and in order. ACK is the header plus `ack` and
`sack`. PING carries 4 bytes that PONG echoes, once a second. A link that hears nothing for 10 s closes. CLOSE has one
reason byte (0 unspecified, 1 the game closed it, 2 the socket is closing, 3 protocol error) and is sent three times.
PUNCH is the bare header, sent to open a NAT and ignored. COMMS carries the Comms Wheel (below).

**Relay ('DR' frames).** A client that declared `relay: true` may send a peer datagram through the lobby as one binary
WebSocket message: 16 bytes, big endian, `'D' 'R'`, version `1`, type `1`, the room token (the first 4 bytes of the room
`key`), the member id (the destination when sending, the sender when receiving), a sequence number and the payload length
(1 to 1200), then one whole 'DN' datagram, unchanged. Both members must have declared `relay`.

## Shared Online

One lobby, one Lobby list and one room pool for every client that signs in with `game` `DragonsCrownPro` and online
protocol 1: this port on Windows, Linux, Steam Deck and Android, OpenCrown 1.4 (Windows, Linux, Steam Deck, Android
1.9.6) and any other client following Third-party clients. Earlier OpenCrown releases (1.0 to 1.3, Android 1.9.2) use
their own server and never meet this lobby. Nothing here changes the lobby protocol or the online protocol.

### What players see

- **Lobby** (launcher, Online > Lobby): one list with every listed player, whatever their client. Each row is the
  project's icon, the Online name and, under it, `Project · vX · Platform`:

  ```
  [pad]    Aldric
           Dragon's Crown Pro PC · v2.1.0 · Windows
  [crown]  Mira
           OpenCrown · v1.9.6-beta · Android
  [circle] Tomas
           Other client · v0.3 · Linux
  [circle] Old_Hand
           Unrecognized version · Unknown platform
  ```

  The icon has the project's name as its tooltip and every project's icon is the same size, so none stands out. The
  identity always comes from `client`, never from the name. Above the list, when the lobby lists clients, a filter
  (All, Dragon's Crown Pro, OpenCrown) with the count of each only hides rows; it sends no request.
  Unidentified and other clients appear under All only. A lobby that does not list clients shows the rows as before, without icon or filter.
- **Friends**: `Online · OpenCrown · Linux · v1.4.0`, with the project after the presence.
- **In game** (a room member's player card, System line): `Windows · v2.1.0` for this port and for legacy clients, as
  before; `OpenCrown · Android` for another project, whose version numbers are not this port's.
- The icons are embedded in the launcher and never fetched: each project's official icon, drawn in its own colours (this
  port's `packaging/icons/app-icon.svg` and OpenCrown's `assets/launcher/icons/opencrown.svg`, used with Nezara's permission:
  `assets/launcher/icons/SOURCES.md`), and the generic avatar for unidentified and other clients. They mark Lobby rows, friends,
  friend requests and the Lobby filter buttons, and the admin dashboard repeats them as fixed script data. A missing
  texture falls back to a drawn shape of the same kind.

### Compatibility

Checked against OpenCrown 1.4's source (its `saulob` dialect: hello with `client` `OpenCrown`, `relay: true`, no
`story_session`, `boss_battle_session`, `appearance`, `combat_room` or integrity flags, and no `lobby.publish`). Nothing
below was run between the two programs; each class says what the code does.

| Area | Class | Behaviour |
|---|---|---|
| Sign-in, Friends, friend requests, presence | Fully interoperable | Same requests and rows; the project shows beside the friend. |
| Normal rooms: create, search, join, leave, resume, kick, owner change | Fully interoperable | Same lobby operations and game attributes; online protocol 1 on both. |
| P2P link (DN 1 to 8), Ping display | Fully interoperable | Same handshake, reliable messages, PING/PONG and CLOSE. |
| Relay fallback | Fully interoperable | Both declare `relay`; same DR frames. |
| Lobby list | Graceful fallback | OpenCrown players do not publish themselves, so they are not listed; they can still be added by Friend Code. A client that lists the Lobby sees everyone listed. |
| Comms Wheel (DN 9) | Graceful fallback | Works between this port's players in a mixed room; OpenCrown ignores type 9 and shows nothing. See the contract below. |
| Custom appearance | Graceful fallback | OpenCrown does not declare `appearance`: it gets no looks and this port draws its players native; OpenCrown draws this port's players native. |
| Combat room state | Graceful fallback | A member without `combat_room` gets `room.internal` without combat state, as older builds do. |
| Text chat (`chat`) | Safely unavailable | This port has no chat; a `chat` event from OpenCrown is written to the game log (name and the first 120 characters, already cleaned by the lobby) and never shown. |
| Early Story Online rooms | Compatible peers only | Needs `story_session`: OpenCrown's join is refused (`incompatible`, `story_session_required`); the rooms are friends and join code only. |
| Boss Battle Online rooms | Compatible peers only | Needs `boss_battle_session`: left out of normal searches, and a join without it is refused. |
| Separate Cameras | Safely unavailable | OpenCrown's feature stays off in any room with a peer that does not answer it, so mixed rooms keep the game's shared camera. Not part of this port (see below). |
| Character integrity, Clean Online Required | Safely unavailable | OpenCrown sends no integrity flags: its characters are Unknown, never Clean (below). |
| Party statistics (`party.report`) | Fully interoperable | Accepted from any client, attributed to its project (below). |
| Leaderboards, Boss Battle and Comms statistics, bug reports | Safely unavailable | This port's own services; another client leaves them alone. |
| Reserved DN types 0x40 to 0x7f | Fully interoperable | Dropped by this port before the link state. |
| Real two-program sessions on each platform | Not verified | Needs the manual test plan in `server/lobby/README.md`. |

### Comms Wheel in mixed rooms

Type 9 is this port's own message and stays so: the sender sends it on every connected link, twice 120 ms apart; the body
is 4 bytes, `[1 wire version][slot 0-3][message id 0-7][sequence]`. A receiver accepts only that exact size and those
ranges, one message every 1.5 s per sender slot, drops repeated sequences and shows the text from its own language table;
nothing else is read. A client that does not implement it must ignore type 9 (OpenCrown does, keeping only the link's
liveness), so in a mixed room this port's players still see each other's messages and nobody else is affected. No
per-peer negotiation is needed: the message is small, bounded and harmless to a receiver that ignores it, and a hello
capability would add nothing a receiver does not already decide by ignoring it. Another project that wants to show these
messages implements the same body; one that wants its own messages uses a reserved type. Text chat is not part of it.

### Appearance between projects

Only clients that declare `appearance` exchange looks, so between projects every player is drawn with the game's own
look, both ways:

| Feature | Between projects |
|---|---|
| Native class, colour preset and costume of the game | Shown everywhere (game state) |
| Editor look: colours, hidden parts, Hide Helmet, Wizard Hood and Fighter Helmet styles, weapon and shield looks | This port only (`appearance`, recipe schema 1); others draw native |
| Summer Collection costume | This port only; others draw the native costume |
| Advanced Camera, True Ultrawide, True Aspect Ratio | Local view only; never sent |
| Custom Sprite, Transmogrify | Not part of this port |

A project that wants looks declares `appearance` and implements recipe schema 1 (Custom appearance online); a recipe it
cannot read must draw native.

### Separate Cameras

OpenCrown's own-camera feature is kept as a reference only, in `contrib/opencrown/separate_camera/` (OpenCrown source,
GPL-2.0-or-later, not built). On the shared server it stays off: OpenCrown turns it on only when every peer answers its
agreement message, which this port never does. Adopting it would need, at least: the game sites re-found on every
supported executable; the agreed wire slot (DN `0x40`) and a hello capability; a host decision that falls back to the
shared camera for any peer without it; checks with Camera Mode, Camera Zoom, Follow Player, True Ultrawide, Boss Battle and
Early Story; and tests for three and four players.

### Character integrity of other clients

Integrity is self-reported: each client reports its own characters' marks. A client that sends no `integrity_flags`
(OpenCrown, legacy builds) is Unknown, never Clean, whatever its `client` says, so under `CLEAN_ONLINE_REQUIRED` it is
refused from creating and joining rooms like any Unknown client, and the `client` name never lifts that. A client that
sends flags is trusted for them as this port's own builds are; this is not anti-cheat.
