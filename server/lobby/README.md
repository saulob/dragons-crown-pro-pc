# Lobby server

Players meet here: accounts, friends, presence, rooms and the exchange of UDP endpoints. Game traffic goes directly
between players; only a pair that cannot reach each other uses the lobby's relay (`src/relay.js`, binary WebSocket
messages, no new binding or storage). The protocol is in [docs/ONLINE.md](../../docs/ONLINE.md).

`src/lobby.js` is the whole lobby. It runs in two hosts:

- `src/worker.js`: a Cloudflare Worker with one SQLite-backed Durable Object (WebSocket Hibernation, `ping`/`pong`
  answered without waking the object, the seat grace as a Durable Object alarm).
- `local/server.js`: the development server on Node.js 22.13 or later (`node:http` + `node:sqlite`), no account needed. The
  tests that load `src/worker.js` under a model of the Hibernation runtime (`test/worker.test.js`) need 22.15 or later and
  are skipped, visibly, on older versions.

No dependencies are installed for either the tests or the local server.

## Production

Players, the launcher and the admin all use the deployed Worker, whose address is `net::kDefaultLobbyUrl`
(`src/net/online_config.h`). A bug report travels the same way as the rest of the online service:

Player → launcher's Bug Report page → production Worker (`incident.file` on the lobby WebSocket) → Durable Object storage
(`incidents` table, log included) → `/admin` with the dashboard token → **Bugs** tab → view, copy or download the stored log.

`/admin` has two tabs: **Dashboard** (the metrics) and **Bugs** (the reports). Both use `DCP_DASHBOARD_TOKEN`, so the
Worker needs no new secret, binding or migration for bug reports: its tables are created when the object starts.

## Developer and testing only

The local server is for the automated tests and diagnostics; it is not part of any normal workflow.

```
node local/server.js                      # ws://127.0.0.1:8790/, data in memory
node local/server.js --db lobby.sqlite    # keeps accounts, friend codes and friends (rooms are removed at start)
node local/server.js --db lobby.sqlite --seed-friends a.ini --seed-friends b.ini   # also makes two identities friends
node local/server.js --host 0.0.0.0       # reachable from the home network
node --test "test/*.test.js"              # protocol tests
```

`tools\online-lobby.ps1` in the repository wraps the `--db` form with `user\online-test-lobby\lobby.sqlite`
(`-Reset` deletes it, `-SeedTestFriends`, `-Memory`).

## Cloudflare deployment (manual)

Nothing in the repository deploys or logs in. To publish a lobby:

1. Install the Wrangler CLI (`npm install -g wrangler`) and run `wrangler login` with your Cloudflare account.
2. In this folder, check `wrangler.toml` (name `dcp-lobby`, the `LOBBY` Durable Object with a SQLite migration, the
   `WS_UPGRADE_LIMITER` rate limit; its `namespace_id` must be unique in the account).
3. Optional, for `/admin` (Dashboard and Bugs): `wrangler secret put DCP_DASHBOARD_TOKEN` (a long random value, at least
   16 characters; without it the admin API answers 503). A Worker that already has the token needs nothing more.
4. `wrangler deploy --dry-run` bundles the Worker without uploading it; `wrangler deploy` publishes it. The lobby is
   then at `wss://dcp-lobby.<your subdomain>.workers.dev/`.
5. Check it: `curl https://dcp-lobby.<your subdomain>.workers.dev/` answers `{"service":"dcp-lobby","proto":1}`, and
   the Connection test of a test instance started with `DCP_LOBBY` set to its address says the lobby is reachable.
6. To make it the default for players, set `kDefaultLobbyUrl` in `src/net/online_config.h`.

Updating the deployed Worker is `.\tools\worker.ps1` from the repository root (`.\tools\worker.ps1 -DryRun` bundles without
uploading). It runs `npx wrangler deploy` in this folder, the same as `wrangler deploy` here or `npm run deploy`; run
`wrangler deploy --dry-run` first to bundle it without uploading. Reports are read in `/admin`, tab Bugs, or with the same
token from `/admin/api/incidents`, `/admin/api/incidents/<ticket>`, `/admin/api/incidents/<ticket>/log` and
`/admin/api/incidents/<ticket>/dump`. An older
deployment may still hold an empty `reports` table from before the Bug Report page; nothing reads, writes or deletes it.

The Worker uses `CF-Connecting-IP` as each player's address.

## Story sessions (Early Story Online)

A host still in the opening story can host a story session room. The client marks it with the room int attribute
`0x7f01` (`STORY_SESSION_ATTR`, the host's story step plus one; `0` means not a story session) and the server keeps the room
hidden. Old clients would desync inside such a room, so the server enforces a client capability:

- `hello` accepts `story_session: true` (kept on the connection's attachment) and its reply `capabilities` carries
  `story_session: true` beside `relay_supported` and `relay_max_payload`. A client sends it when it supports story
  sessions, whatever its player's Early Story Online setting is; the setting only decides who hosts.
- `room.create` with the attribute above 0 needs that capability (`bad_request`, `story_session`) and always stores
  `FLAG_HIDDEN` (`0x10000000`), so the room stays out of random `room.search`; `room.search` with `code` still finds it.
  `room.set_internal` and `room.set_external` keep `FLAG_HIDDEN` on a story room, also when the game reopens its room.
- `room.set_external` by an owner without the capability cannot add the attribute (same error).
- `room.join`, by id or by code, refuses a client without the capability before it becomes a member: `incompatible`
  with `story_session_required: true`, `online_protocol` and the owner's `version`/`platform`. It is counted as a
  reject with reason `story_session`.

Rooms without the attribute behave as before. The protocol versions are unchanged. The host's live story step travels
as an ordinary room internal binary attribute (`room.set_internal` / `room.internal`); the server does not interpret it. Deploying this needs a Worker
redeploy (`.\tools\worker.ps1`); nothing in the repository deploys it.

### Save integrity

`hello` takes an optional `integrity_flags`: an integer 0 to 3, bit 0 gameplay cheats used, bit 1 gameplay Editor
changes (labelled Editor Used; it covers every gameplay Editor control), 0 clean
([docs/ONLINE.md](../../docs/ONLINE.md#save-integrity)). Any other value is `bad_request`
(`integrity_flags`); a hello without it is unknown (`null` on the attachment), never clean. The value lives only on the
connection's attachment and is never sent to another player.

- The hello answer's `capabilities` carry `save_integrity: true` and `clean_online_required`, the Worker variable
  `CLEAN_ONLINE_REQUIRED` (`"true"`; anything else is off; `wrangler.toml` deploys `"false"`, the local server takes
  `--clean-online-required`).
- With it on, a `presence: true` hello is refused before any account row is written: `save_integrity_marked` for 1, 2 or
  3, `save_integrity_unknown` without the field. Both count as rejects with that reason. A `presence: false` hello (the
  Connection test) is never refused for it.
- `/admin/api/summary` carries `live.integrity` (players online now per `clean`, `cheat`, `editor`, `both`, `unknown`) and
  `clean_online_required`; `/admin/api/history` the `integrity` dimension, sessions started per category, one row write
  per counted session beside the platform one. `/stats` has none of it.
- `/admin/api/summary` carries `clients`: `format` (2; an earlier revision sent a bare list of rows), `connections`, `accounts` and `online` totals and `rows`, the signed-in
  connections grouped by their hello as sent (version, platform and `client` verbatim, its `project`, `online_protocol`, `game`, `kind`
  `game`/`launcher`/`background`/`not stated`, `listed`, `in_room`, and the hello `flags` `story_session`,
  `boss_battle_session`, `appearance_sync`, `combat_room`, `integrity_flags`), each with `connections`, `accounts` and
  `online`, the accounts it adds to the live figures, so a version's rows add up to its Port version count. A field an
  older connection never stored is empty or `null`, never guessed. A failed breakdown is `{ "error": "..." }`, not an
  empty list. Nothing else about the players. The dashboard shows it under Connected clients as reported.

This only reads what official clients report; it is not anti-cheat.

### Early Story Online on the dashboard

`/admin/api/summary` carries a `story` section; the game sends nothing for it. A room is a story room by the one test the
lobby already uses (`isStorySession`: the `0x7f01` room attribute above 0), checked on the live room, so a room whose new
owner cleared the attribute stops counting.

- **Live** (from the `rooms` and `members` tables, never stored): `rooms` story rooms; `parties` those with two or more
  connected members; `waiting` those with exactly one; `players` connected members in them. A held seat (reconnect grace)
  is not connected, as for `in_rooms`, so a room whose seats are all held is a room but neither a party nor waiting.
- **Totals** since `since` (the first start after this was deployed; earlier use is unknown): `rooms_created` and
  `guest_joins` are the daily counters `story_rooms` and `story_guest_joins` in `metrics_daily` summed; `sessions` and
  `users` come from `story_users`.
- **`story_users`** is the one table that names a player: `account`, the latest `name`, `hosted` and `guested` counts,
  `first_used`, `last_used`. An account is recorded when it creates a story room or successfully joins one, once per room
  (the room remembers up to 64 accounts in `rooms.story_seen`, which disappears with it), so reconnects, resumes, leaving
  and rejoining the same room, presence, search and room updates add nothing. `guest_joins` still counts each successful
  join. Nothing records an address, endpoint, room id or join code, and a failed join records nothing. The summary lists
  the 10 playing-now-first, then most recent users, with a live `active` entry (`role`, connected `members`, room
  `age_ms`).

### Boss Battle on the dashboard

`/admin/api/summary` carries `boss`: the Boss Battle Online room counters (`since`, `live`, `totals`, `top`, unchanged in
meaning; docs/ONLINE.md, Boss Battle statistics) plus `telemetry` and `stats_write_failures` (statistics writes that
failed since the object last started; each is also logged as `lobby: metrics error` and counted as the
`stats_write_failed` diagnostic).

**`boss.report`** (any signed-in socket, `presence: false` included; hello advertises `capabilities.boss_telemetry: 1`):

```
{"op": "boss.report", "seq": 3, "events": [{"id": "<32 hex>", "kind": "attempt", "format": 1, "boss": "kraken", ...}]}
```

Each event is checked on its own and answered `accepted`, `duplicate` (already stored: the client forgets it) or
`rejected` with a reason (`bad_id`, `format`, `malformed`, `unknown_boss`, `expired`). The account is always the
socket's. The lobby only lowers eligibility: it adds `integrity_unknown`, `save_cheats`, `save_editor`, `timing_unknown`,
`timing_implausible` or `other` from the event's own fields, never removes a reason. A lobby without this request answers
`bad_request`; the game then keeps its results for a later retry.

**Tables** (all `CREATE TABLE IF NOT EXISTS`, so no Wrangler migration; `boss_plays`, `boss_parties` and `boss_users` are
untouched):

| Table | Holds | Kept |
|---|---|---|
| `boss_events` | one row per accepted result: account, server receive time, boss, class, difficulty, mode, players, role, outcome, time, timing version, integrity, eligibility and reasons, run, encounter key, late, version | 90 days (deduplication window and period figures) |
| `boss_totals` | counts per kind, boss, class, difficulty, mode, integrity, eligibility and outcome; Fight All progress | always |
| `boss_reason_totals` | ineligible attempts per reason | always |
| `boss_players`, `boss_player_bosses` | first and last result per account, solo and multiplayer flags; which bosses each account played | always |
| `boss_encounters`, `boss_encounter_members` | online fights by key: boss, players, reporters, won; each reporter's eligibility | 90 days |
| `boss_encounter_totals` | online fights started and won per boss | always |
| `boss_records`, `boss_run_records` | best eligible boss time and wins per account, boss, solo or multiplayer, class, difficulty and timing version; Fight All best progress and clear time | always |
| `boss_telemetry_health` | received, accepted, duplicate, rejected (per reason), late and per client version, per UTC day | 30 days |

Indexes cover the period queries (`received`), an account's results and ranked lookups (boss, eligibility, outcome,
timing, time). Old rows go in passes of 500 at most, once an hour, on the alarm the lobby already runs.

**Cost.** An accepted result is about a dozen row writes (the event and its three indexes, the totals, the player, the
player's boss, a record for an eligible win, the encounter rows online) plus a few health rows per request; a duplicate
is one read. Nothing is written per frame or heartbeat. A dashboard load runs a handful of aggregate reads over at most
90 days of events.

**`telemetry`** in the summary: `since` (first start of a lobby with these tables; nothing before it exists), `now`,
`timing`, `hardest_min_sample` (20) and `periods.day`, `.week`, `.month` (from `boss_events`) and `.all` (from the totals),
each with `players` (`unique`, `solo` = solo or solo with NPCs, `multi` = local or online co-op; an account in both counts
once in `unique`), `attempts`, `wins`, `deaths`, `quits`, `interrupted`, `unknown`, `win_rate` = wins / (wins + deaths)
(`null` without any), `eligible`, `ineligible`, `integrity`, `reasons`, `encounters`, `fight_all`, `most_played`,
`most_defeated`, `hardest` (only bosses with at least 20 wins + deaths), `classes`, `modes`; and `health`. The dashboard's
"Boss Battle Results" section shows them with a period selector (Last 24 Hours, 7 Days, 30 Days, All Time) and says when
a period starts before `since`.

**Is it used or is delivery failing?** Telemetry Health: nothing received means no client sends (option off, older
builds); received with nothing accepted means clients reach the lobby and are refused (see the reasons); accepted with
an old Last Event means clients stopped. Read-only checks against production, without changing anything:

```
curl -s https://dcp-lobby.saulobenigno.workers.dev/                          # {"service":"dcp-lobby","proto":1}
curl -s -H "Authorization: Bearer $DCP_DASHBOARD_TOKEN" https://dcp-lobby.saulobenigno.workers.dev/admin/api/summary | jq '.boss | {since, totals, telemetry: .telemetry.health, failures: .stats_write_failures}'
wrangler deployments list                                                    # which version is live
wrangler tail dcp-lobby --format pretty --search "Boss Battle telemetry error"   # live errors, read only
```

### Android devices on the dashboard

**`device.report`** (Share Device Diagnostics, Android only; any signed-in socket, `presence: false` included; hello
advertises `capabilities.device_diagnostics: 1`):

```
{"op": "device.report", "seq": 3, "reports": [{"id": "<32 hex>", "format": 1, "age_ms": 2500, "version": "1.7.0", "share": true,
  "device": {...}, "graphics": {...}, "game": {...}, "session": {"outcome": "normal", "duration_s": 660, ...}}]}
```

Up to 10 reports per request, each answered `accepted`, `duplicate` (its id was already stored: the client forgets it) or
`rejected` with a reason (`bad_id`, `format`, `malformed`, `expired` after 14 days, `no_consent`, `daily_cap`). Field
names, ranges and outcome names are in `src/device_diagnostics.js` (`readDeviceReport`); every text is printable ASCII up
to 64 characters, and a missing value is stored empty and shown as unavailable. Rate limits are their own
(`device_report_limited`, answered `limit`): per account a burst of 4 requests then one a minute, per address a burst of 12
then one every 20 s, and for the whole lobby a burst of 100 then one a second. Older desktop and
Android clients never send it and see the same protocol.

**Tables** (`CREATE TABLE IF NOT EXISTS`, no Wrangler migration; nothing existing changes):

| Table | Holds | Kept |
|---|---|---|
| `device_sessions` | one row per accepted report: the day (never the time), versions, device, RAM range, GPU and driver, render size, outcome, crash signal, lengths, frames, the 14 frame-time buckets, freezes, memory pressure, RSS and PSS; no account, address or report id | 90 days, at most 5000 rows a day |
| `device_reports` | report ids, for deduplication only | 30 days |
| `device_diagnostics_health` | received, accepted, duplicate, rejected (per reason) per day | 30 days |

**`/admin/api/android`** (dashboard token only; `days` 1 to 90, default 30; filters `version`, `android`, `gpu`,
`driver`, `model`) serves the **Android Devices** section: runs, devices, crash, abnormal and graphics start failure
counts; outcomes; distributions by model, manufacturer, Android version, API level, SoC, GPU, Vulkan device, driver,
Turnip version, Vulkan version, RAM range, run length, crash signal and Online Play; and tables by device, GPU and driver
with crash and abnormal rates, average FPS (frames over time on screen), frame-time p50, p95 and p99, severe stalls
(frames over 250 ms) per hour of play and memory. Every group shows its run count; a rate, average or percentile of a group
with fewer than 5 runs is withheld. Frame times and stalls count only runs that sent a histogram, and memory pressure only
runs that measured memory; each card shows how many of the selected runs its figure comes from. Nothing of it is in
`/stats` or any public answer.

### Leaderboards

Public rankings of the whole game (`src/leaderboards.js`, `src/trophy_collection.js`; rules in docs/ONLINE.md,
Leaderboards). Fed by the same `boss.report` as the statistics (event kinds `stage`, `trophy`, `trophy_set` besides the Boss
Battle ones, all needing `publish`) and by `leaderboards.collection` and `leaderboards.characters` from the launcher (and
the game). Hello advertises `capabilities.leaderboards: 4`.

**Operations** (any signed-in socket): `leaderboards.summary`, `.rankings`, `.trophies`, `.community`, `.me`,
`.participation`, `.collection` and `.characters`; field by field in docs/ONLINE.md, Lobby protocol. Rows carry a rank, the display name
(`Player-XXXX` for the default name) and the result: never an account, secret, address or friend code. A `limit` answer
carries `retry_ms` and, like `not_participating`, is not counted as a refused request, so a busy reader never loses its
socket.

**Leaderboard Participation** is stored per account (`lb_participation`, no row = taking part), set by the hello's
`leaderboard_participation` or `leaderboards.participation`. Off hides the account from every board, Friends, Show Me,
search, Ranked Players, class counts and trophy percentages, refuses it `rankings` and `trophies`, and stores nothing new
from it; its rows stay and come back when it is turned on.

**Tables** (all `CREATE TABLE IF NOT EXISTS`; `boss_events` gained `stats` and `publish`; nothing is dropped):

| Table | Holds | Kept |
|---|---|---|
| `lb_boss`, `lb_run` | Boss Battle and All 20 Bosses per period, account, class, difficulty and mode | `all` always; weeks 12 weeks, months 13 months |
| `lb_player` | stages played and cleared, best level, per period, account and class | as above |
| `lb_trophy_sync` | one row per account and trophy set: total, 128-bit mask, grade counts, unlock times, last change | always |
| `lb_trophy_grades` | the grade of each trophy id as clients reported it | always |
| `lb_trophies`, `lb_trophy_hunters` | clean unlocks, once per account, set and trophy; per period | as above |
| `lb_participation` | Leaderboard Participation per account | always |
| `lb_characters` | one row per account and character id: name, class, level, difficulty, flags, the level reached clean | replaced by each snapshot |
| `lb_gold` | Gold Held: one balance per account with its flags, which only grow; `present` 0 hides a flagged balance a snapshot no longer holds (column added on start, no Wrangler migration) | replaced by each snapshot, flags kept |
| `lb_events` | ids of stage and trophy events, for deduplication | 90 days |
| `lb_encounters`, `lb_encounter_members`, `lb_pending`, `lb_notes` | online fight verdicts, waiting results, reasons a result did not rank | 30 days / 7 days / always |

**Integrity.** Every competitive board takes only results and snapshots whose own flags are 0; a missing value is unknown,
never clean. `CLEAN_ONLINE_REQUIRED` (`wrangler.toml`, `"false"`) only refuses presence sign-ins of saves not reported
clean; it changes nothing on the boards (`test/characters.test.js`).

**Failures.** A read that throws answers `unavailable` and is logged and counted by operation (`error:<op>:<message>`,
dashboard: Leaderboards Errors); Summary's totals and Community's class figures fail alone and are left out. The Durable
Object's SQLite refuses a compound SELECT of more than 5 terms (seen with `wrangler dev --local`); `local/host.js` holds
the tests to the same limit.

**Cache.** A board per filter set is kept 5 s, or 60 s while nothing ranked changed; totals, classes and trophy figures 30 s;
Community 60 s. A participation change or a collection write clears them.

**Admin.** `/admin/api/summary` carries `boss.trophies` (stored and public collections, participating players, shared
trophies, clean unlocks, platinum players, average completion, top 10, last sync, sync failures from
`boss_telemetry_health` keys `reject:trophy_sync_*`); the dashboard shows it as the Trophies section.

**Cost (estimates, not measured on production).**

- *Writes.* A stage end: the dedup row and 3 period upserts (about 5 rows with indexes). A clean trophy: about 6. A
  collection sync: 0 when unchanged, otherwise 1 row plus new grades (at most 49). A character snapshot: 0 when unchanged,
  otherwise one row per changed or removed character plus the gold row (clients send only after the saves changed). A
  participation change: 1. Nothing per
  frame or heartbeat; the launcher syncs the collection at most once per run.
- *Reads.* A board computation scans the period's rows matching its filters (about one per player and class for Players),
  then 20 account rows for the names; the cache absorbs pages, Show Me and repeated reads. Trophy figures read every public
  collection row of the set once per 30 s. The launcher sends one request at a time and only while the page is shown.
- *Growth.* One collection row per account and set; `lb_player` one row per account, class and period.

**Limits.** Reads per account: burst 40, one per second; per address group: burst 90, two per second; whole lobby: burst
400, 20 per second (`leaderboard_limited` diagnostic).

**Validation without deploying:**

```
cd server\lobby
npm test                                   # node --test, in-process lobby, no network
wrangler deploy --dry-run --outdir <temp>  # bundles the Worker; uploads nothing
```

Deploying is a separate, manual `wrangler deploy` from this folder after review.

### Shared Online on the dashboard

The lobby is shared by this port (hello `client` `DCP-PC`), OpenCrown (`OpenCrown`), other clients and legacy clients that
send no `client` (docs/ONLINE.md, Third-party clients and Shared Online). The project is the registry's reading of what
each client says about itself: it is shown and counted, and it never decides anything. Counting begins when this Worker
starts (`shared_online_since` in `meta`); nothing earlier is attributed to a project.

- **Schema.** Migration 9 adds `members.client` (text, default `''`) and migration 10 adds `rooms.clients` (a bitmask of the
  project and platform pairs that ever sat in the room, 0 for a room created before) and `rooms.party_report` (the digest
  of the last party counted in the room). `meta` `schema` becomes `10`. Two tables are created with
  `CREATE TABLE IF NOT EXISTS`: `client_days (day, project, account_key)`, one row per day, project and account, where
  `account_key` is the first 32 hex digits of SHA-256 of the lobby's secret salt and the account, and `client_peaks (day,
  project, peak)`, the most accounts of each project online at once. Both keep 90 days and are pruned 500 rows at a time.
- **Dimensions** (in `metrics_daily_dimensions`, at most 64 values each per day, then `Other`): `client_session`,
  `client_platform` and `client_version` (sessions started per project, `project|platform` and `project|version`),
  `client_connection` (`project|kind`, every successful hello), `client_traffic` (`project|text`, lobby text messages;
  `project|relay` and `project|relay_bytes`, relay frames and their bytes), `room_host_project`, `join_projects`
  (`host>joiner`), `room_projects` and `room_projects_relayed` (ended rooms of two or more players by their projects,
  `dragon+opencrown`), `mixed_room_lifetime` (the lifetime buckets of mixed rooms), `project_platform_mix`
  (`dragon:Windows+opencrown:Android`), `party_report_project` and `party_report_room`. `client_connection` and
  `client_traffic` are counted in memory and written with the 15-minute alarm, one upsert per value; the rest are one
  upsert per event that already writes (sign-in session, create, join, room end, party report).
- **`/admin/api/summary`** carries `shared_online`: `since`; `projects` (per project `id`, `name`, `online`, `accounts`,
  `connections`, and `kinds`, `platforms`, `versions` as `{ value, count }` lists) and `rooms` (`total`, `classes`
  `dragon_only` / `opencrown_only` / `mixed` / `other`, `hosts`, and `shown`, the 50 newest rooms with `age_ms`, `slots`,
  `members`, `connected`, `class`, `host_project`, `projects`, `platforms`, `relayed`, `kind`). No room id, code, name,
  account or address. A failure is `{ "error": "..." }`.
- **`/admin/api/history`** carries `shared_online`: `since`, `accounts` (per day and project), `unique` (different
  accounts per project in the range), `peaks`, beside the dimensions above. A failure is `{ "error": "..." }`.
- **Dashboard.** The "Shared Online" section shows the live figures, room classes, host projects and the active rooms, and
  under History the projects, daily accounts, room compositions, cross-project joins, mixed room lifetimes, party reports,
  platform mixes and versions. Each project has its official icon beside its name (this port's, OpenCrown's, and a
  neutral circle with a question mark for unidentified and other clients) as well as its text, so nothing depends on colour. The
  artwork is fixed script data built element by element (`assets/launcher/icons/SOURCES.md` for its origin and permission),
  never markup from a client; a test compares it with the files. Every value is written with `textContent`; every SQL statement is
  parameterised, and the only dimension names in SQL text are the fixed batched ones.
- The Connected clients table shows the raw `client` and its project.

**Load.** Per sign-in with presence: three more upserts beside the existing session dimensions when a session is counted
(once per account per 10 minutes) and at most one `client_days` insert per account, project and day (remembered in memory
until the day changes). Per create one upsert; per join one `UPDATE` and one upsert; per ended room of two or more at most
four upserts; per counted party two upserts and one `UPDATE`. Lobby and relay messages add no write: at most 16
`client_connection` and 12 `client_traffic` values are written every 15 minutes while anyone is connected. Values that the
object holds in memory when it is evicted before the alarm are lost, as the abuse diagnostics are. The tests bound the
writes of a reconnect and of a room's life (`test/write_budget.test.js`, `test/shared_online.test.js`).

**Deploy and rollback** (manual; nothing in the repository deploys):

```
cd server/lobby
npm test
npx wrangler deploy --dry-run
npx wrangler deployments list
npx wrangler deploy
npx wrangler rollback <previous-version-id>
```

A rollback to the previous Worker is safe: it never reads `members.client`, `rooms.clients`, `rooms.party_report`,
`client_days` or `client_peaks`, finds `schema` 10 above its own and runs no migration, and the new dimension rows are
ignored by its dashboard. A later redeploy continues from the kept rows.

**Manual test plan** (before telling players):
1. Two PCs of this port in one room: the Lobby shows both with the Dragon's Crown Pro PC icon and `Dragon's Crown Pro PC ·
   v2.1.0 · Windows`; the Comms Wheel shows on both; the dashboard lists a `dragon_only` room.
2. This port hosting, OpenCrown 1.4 joining (Windows, Linux, Steam Deck, Android 1.9.6), and the reverse: the room links
   directly and through the relay, the stage plays to the end, the Comms Wheel of this port's player shows nothing on
   OpenCrown and breaks nothing, looks are native on both sides, Friends shows `Online · OpenCrown · ...`, the in-game
   card shows `OpenCrown · Android`, and the dashboard lists a `mixed` room with both projects, the cross-project join,
   and after the room ends its lifetime and platform mix.
3. Three players, two of this port and one OpenCrown: the Comms Wheel works between the two.
4. OpenCrown trying an Early Story or Boss Battle room: refused, nothing else changes.
5. With `CLEAN_ONLINE_REQUIRED` on a test Worker: OpenCrown is refused like any Unknown client.
6. Lobby filter in the launcher at 100%, 150% and 225% and on a phone (touch and controller): counts add up, nothing
   scrolls sideways.

## Abuse and quota protection

Every protection below is invisible to a client that behaves, and none changes the protocol or needs a client update.

- **Edge** (`src/edge.js`): a WebSocket upgrade is counted against `WS_UPGRADE_LIMITER` (30 per address group per 60 s, IPv6
  per /64) before the Durable Object is reached. Over the limit the Worker answers 429 with `Retry-After`; the object is
  not invoked and nothing is written. The service answer at `/` and `/admin` are not upgrades and are not
  counted. The binding is per Cloudflare location and eventually consistent, so the limit is approximate. Without the
  binding (development) or when it fails, upgrades pass.
- **Sign-in** (`src/abuse.js`): after the secret matched, one account may sign in 12 times in a burst and then once per
  15 s. A wrong secret never counts, so nobody can lock another account out. The existing account row is rewritten only
  when the name changed or its `seen` is 15 minutes old; `accounts.session` (added by a migration) holds the last
  counted session, so a reconnect within 10 minutes is neither a new session nor a write, even after the object was
  evicted.
- **Rooms**: `room.create` is limited per account (burst 6, then one per 20 s) and per address group (burst 20, then one
  per 6 s); `room.join` per account (burst 20, then one per 5 s, failed joins are free). `room.search` and `room.leave`
  are not limited beyond the existing per-socket buckets. These limits live in the object's memory.
- **Refusals** counted for the dashboard (`lobby_protocol`, `online_protocol`) are written once per reason and
  account or address per 10 minutes.
- **Party snapshots** (`party.report`, see Usage statistics): over the lobby's one WebSocket like every other request,
  so they pass the same edge, sign-in and per-socket limits first. They then have budgets of their own, separate from
  `room.create` and `room.join`: the whole lobby (burst 30, then one per 30 s), one account (burst 3, then one per 2
  minutes) and one address group (burst 12, then one per 30 s). A refusal spends none of the three and is counted as
  `party_report_limited`; a repeat of the last snapshot counted in the same room, from any connection, is answered
  without counting and without spending a token. At most 227 rows can exist per day (see below) however many are sent.
- **Public Lobby** (`lobby.publish`, `lobby.list`, `friends.add` by handle): nothing is written, presence lives in the
  socket attachment. Publishing is limited per account (burst 6, then one per 10 s), reading per account (burst 6, then
  one per 5 s) and per address group (burst 60, then 3 per second; a refusal spends neither), and a request by handle per
  account (burst 10, then one per 15 s) on top of the usual friend limits. Answers hold at most 100 rows and an unchanged
  list is not sent again. Refusals are counted as `public_lobby_limited`. A row holds the handle, the name, the relation and
  the client as reported: `client` (the hello name when it is 1 to 16 letters, digits, spaces, dots, underscores or dashes
  starting with a letter or digit, otherwise empty), `version` in the form its project uses (`MAJOR.MINOR.PATCH` for this
  port and legacy clients, also `MAJOR.MINOR` from the Nintendo Switch port, 2 to 4 numbers with an optional pre-release
  for OpenCrown and other clients; otherwise empty, with `version_unrecognized: true` when something else was sent) and
  `platform` only when it is Windows, Linux, Steam Deck, Android or Nintendo Switch (`NSW`) in any common spelling
  (otherwise empty). Friend rows, room members and search owners apply the same rule.
  See `docs/ONLINE.md`, Third-party clients.
- **Established sockets**: a frame costs an invocation before any code can refuse it, so the lobby bounds how many an abusive
  socket gets and keeps that state in the socket's attachment, which a rebuilt object still has. Before sign-in a socket
  is handled for 3 frames, text and binary together (the client sends one), and the 4th closes it with 1008 (`sign in first`).
  Unknown operations, malformed envelopes, oversized frames and `limit` answers are strikes (see Refusals). Once closed for
  abuse a socket is ignored without a read or a write. A text frame over 160 Ki characters is closed with 1009 by the Worker.
- **Relay**: a sender of malformed frames (bad magic, version or type, truncated, oversized, bad length, relay not negotiated)
  is allowed 16 and then one per minute; frames a client only sends around leaving a room (stale seat, wrong token, no room,
  unknown member, relay suspended) 200 and then one per second; past either its connection is closed with 1008. A sender over
  its connection budget (400 frames/s, 128 KiB/s, bursts 800 and 256 KiB) is allowed 256 such frames and then 4 per second;
  past that the relay is suspended for it in that room (`relay.closed`) and its next frames there count as stale. The room
  budget (four members at the client's cap: 1200 frames/s, 384 KiB/s, bursts 2400 and 768 KiB) and a destination with more
  than 256 KiB buffered only drop the frame: neither is the sender's doing. A destination that is offline or still resuming
  is not a fault.
- **Writes**: unchanged `udp`, `room.set_internal` and `room.set_external` updates write nothing and send no event, and a
  woken object reads its stored alarm instead of setting it again. A request that would change a row spends a budget of
  its socket (kept in the attachment, so hibernation does not refill it), its account and its address group (IPv6 per
  /64): room data and endpoints in a room 40 burst then 1/s, 160 then 4/s per address; friend changes 20 burst then 1 per
  3 s, 60 then 1/s per address. A refusal answers `limit` with `retry_ms`, spends nothing, writes nothing and is counted
  in memory as `write_limited`. `room.resume` spends none of it.
- **Refusals**: more than 30 `limit`, unknown-operation, oversized or malformed requests on one socket, refilled 1 per 2 s,
  close it with 1008, counted as `lobby_abuse_closed`. Its seat gets the usual grace.
- **Diagnostics** are counted in memory and written together at the next 15-minute alarm as `abuse` rows of
  `metrics_daily_dimensions` (no address, no account): `ws_upgrade_accepted`, `ws_upgrade_limited` (reported by the
  Worker on the next upgrade it forwards), `ws_upgrade_ip_cap`, `hello_accepted`, `hello_reconnect_deduped`,
  `hello_limited`, `room_create_accepted`, `room_create_limited`, `room_join_limited`, `relay_abuse_closed`,
  `party_report_limited`, `comms_report_limited`, `boss_report_limited`, `stats_write_failed`, `public_lobby_limited`, `write_limited`, `lobby_abuse_closed`, `ws_text_messages`, `ws_binary_messages`,
  `ws_control_limited`, `ws_preauth_closed`, `relay_overrun`, `relay_invalid`, `relay_suspended`, and for reports `incident_filed`, `incident_limited`,
  `incident_hourly_limited`, `incident_daily_limited`. They
  are in `/admin/api/history` under `dimensions.abuse` and on the dashboard. Counts of the last interval are lost if
  the object is evicted first. Rooms, members, accounts, friends, requests and reports
are SQLite tables in the Durable Object; per-connection state (presence blob, rate buckets) lives in each socket's
attachment and disappears with the socket.

## Bug reports

`src/incidents.js` holds the launcher's reports in two tables of the same Durable Object. `incidents` has one row per report
with only the fields the player previewed; `incident_quota` has salted hashes of the account and address per report, deleted
after 24 hours. A request is refused on an unknown field, a malformed one, or a size the Worker measured itself: 500 characters
of description and 64 KiB of log in UTF-8. Refused attempts spend only the in-memory limits in `src/abuse.js`; the quota is
counted in SQL because it must survive the object's hibernation. The largest log `incident.file` can carry, with JSON
escaping, fits its 160 KiB frame.

An account may file 2 accepted reports per rolling hour (`incident_hourly_limit`) and 10 per rolling 24 hours
(`incident_daily_limit`), counted from the timestamps in `incident_quota`; the hourly code is answered when both are reached.
The check, the report and its quota row are one transaction, so a failed write stores neither row and costs no quota.
The per-address and service-wide ceilings in `INCIDENT` are infrastructure protection, not a player quota: they answer `limit`,
and the per-address one stays above the account limit so one player cannot lock out others on a shared address. The counters
`incident_hourly_limited`, `incident_daily_limited` and `incident_limited` tell the refusals apart in `metrics_daily_dimensions`.

A report is stored as received or refused: the Worker removes and rewrites nothing, so the stored log is the one the player
previewed. The log itself is in the `incidents` row (`log_text`), not a path or a link, so a report stays viewable and
downloadable after the player deletes the local file. The newest 500 reports are kept: filing a report deletes any older
one beyond that in the same step, and nothing else is deleted. At most 500 x about 66 KiB is about 32 MiB, against a
SQLite-backed Durable Object's 10 GB of storage (Cloudflare's FAQ states 1 GB on the Free plan) and 2 MB per row.

In `/admin`, Bugs lists reports newest first (report ID, date, launcher version, game build, CUSA, operating system,
description preview) with filters for launcher version, game build and date. A report's detail shows the description, the
metadata, the original log file name, whether only the end of the log was sent, and the stored log. **Close report**, or the
selected report ID, closes it. The report ID comes from the stored report, never from the log: a log is the snapshot taken
when the report was built, so it can hold earlier report IDs but never its own. **Download log** saves
that stored text as `<ticket>-<log file>.log` (`text/plain; charset=utf-8`, `Content-Disposition: attachment`; the name is
built from the validated ticket and log file name only). **Copy log** copies the same text. Both go through the token; there
is no public or permanent link.

A Windows crash dump travels with its report (docs/ONLINE.md, Crash dumps in bug reports). `incident.file` may announce
`dump_file` (the Worker derives the name from the log's and refuses any other) and `dump_bytes` (32 bytes to 8 MiB); `incident_dumps`
holds the announcement and `incident_dump_chunks` the 64 KiB BLOB rows, both created with `CREATE TABLE IF NOT EXISTS`, so a
deployment from before them keeps every report and shows `No crash report` for it. `incident.dump` and `incident.dump_end` need the
report's receipt and no `hello`; the bytes arrive as `DI` binary frames that go only to the report the same socket's
`incident.dump` opened, at the offset the Worker already holds, and the first must begin with `MDMP`. A finished dump is complete
only when exactly the announced size arrived. The worker binds BLOBs as an `ArrayBuffer` (`worker.js`). Uploads have an address limit
of their own (`incidentDumpAddress`) and cost no report quota. The newest 100 dumps are kept, an unfinished one is dropped a day
after its report, and deleting a report deletes its dump and chunks. In `/admin`, a report's detail shows **Crash report** as
`Stored` (name and size), `Announced, upload not finished` or `No crash report`, separate from its status and player
feedback, and **Download minidump** (stored dumps only) saves it as `<ticket>-<dump name>` through the token. When the
log itself records a crash (an `[outcome]` native crash line, as Android writes), **Crash report** reads `No separate crash
file; the log records the crash` and the detail lists the crash category, signal, crash thread and the logged backtrace
frames; no attachment is implied.

**Report status** is set in the detail: a status, a fixed version (Fixed only; leaving Fixed clears it) and an optional message of
500 characters, stored and shown as plain text. **Save status** posts to `/admin/api/incidents/<ticket>/status`; nothing is
saved until then, and a save that changes nothing keeps `status_updated_at`. The list has a Status column and filter.

**Awaiting player test** asks the player to confirm a fix; the message to the player is the one typed with the status. The player's
answer (`pending`, `fixed`, `not_fixed`) is kept apart from the status and belongs to the request it answers, identified by
`status_updated_at`, so a newer request starts as `pending`. The list has a Player feedback column beside the Status (Awaiting
response, Player confirmed fixed, Still happening) and a filter on the same value; the detail has a Player feedback section with
the time, launcher version and game build of the answer. The Bugs tab carries the count of reports whose status is New. The answer is written only by the owner's
`incident.feedback` (receipt required); `/admin` cannot write it. See [docs/ONLINE.md](../../docs/ONLINE.md#player-test-feedback).
The list reads Report ID, Status, Submitted, Launcher, Game build, Operating system, Description, so the status sits next to the
ID; CUSA is only in the detail. The description takes the remaining width and wraps. On narrower windows Operating system hides
below 1000 px and Launcher below 760 px; the detail still shows both.

**Delete report**, at the bottom of an open report and apart from the status form, permanently removes a test or unwanted
report. It asks first ("Delete DCP-XXXXXX permanently? This removes the stored report and log and cannot be undone."), then calls
`DELETE /admin/api/incidents/<ticket>` with the dashboard token (401 without it, 400 for a malformed id, 404 for an unknown
report, otherwise `{"deleted": "<ticket>"}`). It deletes the `incidents` row (fields and log) and the `incident_tracking` row
(status, message, fixed version, receipt hash) in one transaction. The player operations cannot delete, the quota rows are left
alone, and the newest-500 limit is unchanged. The owner's `incident.status` then leaves the report out and `incident.read`
answers `not_found`.

`incident_tracking` holds what a report's owner may read: the ticket, a salted SHA-256 of the receipt, the submission time, the
status, its time, the fixed version, the message and the player's latest test answer with its request time, answer time, launcher
version and game build (columns added in place when the object starts, with defaults that read as no answer). It has no account and no address, and the newest 5000 rows are kept,
apart from the 500 logs, so a status outlives its log. A report from before this table has no row and counts as New; saving
its status adds a row with an empty hash, which no receipt matches. See [docs/ONLINE.md](../../docs/ONLINE.md#report-status-and-my-reports).

## Usage statistics and the dashboard

`src/metrics.js` keeps anonymous aggregate service statistics in three tables of the same Durable Object. Everything
comes from the sign-in and room requests clients already make, except the optional party snapshot described below;
nothing else is collected (docs/ONLINE.md, Privacy and usage statistics).

| Table | Row | Columns |
|---|---|---|
| `metrics_daily` | one per day | `sessions`, `rooms_created`, `room_joins`, `incompatible_rejects`, `peak_online`, `peak_in_rooms`, `peak_rooms`, `rooms_closed`, `rooms_with_guest`, `rooms_relayed`, `party_total` and the six platform room counters below |
| `metrics_daily_dimensions` | day, dimension, value | `count`: sessions started per `platform`, `version`, `country` and `integrity` (`clean`, `cheat`, `editor`, `both`, `unknown`); `reject` counts rejects by reason; `abuse` counts protection events; `occupancy` (`1` to `4`) and `lifetime` (`under_1m`, `1_5m`, `5_15m`, `15_60m`, `over_1h`) count ended rooms; `difficulty` (`normal`, `hard`, `infernal`, `ultimate`) counts ended rooms with a guest once each by the difficulty the host reported at `room.create` (raw 1 and 2 are `hard`, 3 and 4 `infernal`, 99 `ultimate`; a missing or unknown value adds no row, so the dashboard's unknown is the rooms with a guest minus these); `character`, `host_character`, `party_size`, `party_composition` and `party_duplicate` count party snapshots (below); the Shared Online dimensions are listed under Shared Online on the dashboard |
| `metrics_samples` | one per 15 minutes (UTC ms) | the highest `online`, `in_rooms` and `rooms` in the interval; 90 days kept |

- Days are America/Sao_Paulo calendar days (`YYYY-MM-DD`); samples are UTC timestamps.
- A **session** is a `hello` with `presence: true` that succeeded for an account with no counted session in the last
  10 minutes. A reconnect (or the launcher and the game opening in turn) inside that window is the same session; the
  Connection test (`presence: false`) and refused sign-ins are none. Sessions are not players: there is no unique-player, DAU or MAU
  count, and the daily platform, version and country counts are sessions started, not players. The one exception is
  Early Story Online (below), which keeps a table of its users.
- **Live** numbers are never stored: they come from the open sockets and the `rooms`/`members` tables when asked.
  Online now and the live breakdowns count accounts with an open presence connection (one per account), in rooms
  counts accounts seated with a connection, open rooms counts rooms. A socket that disappears without a close callback,
  or a Durable Object restart, leaves nothing stale.
- Peaks and samples are written only when a value grows (after `hello`, `room.create`, `room.join`, `room.resume`)
  and at each 15-minute alarm while someone is connected, never per message. Old samples go 500 at a time.
- **Rejects** count only explicit protocol refusals: `hello` with another lobby protocol (once per connection) and
  `room.join` of a room with another online protocol. Rooms only left out of a search are not counted.
- **Room lifecycle** is counted once per room, when its last seat is gone (the last player left, or the 30 s seat grace
  ended). `rooms_closed` counts those rooms; `rooms_with_guest` the ones whose largest party was 2 or more (the rest
  never had a guest); `party_total` is the sum of largest parties, so the average largest party is
  `party_total / rooms_closed`. `occupancy` is the largest party (seats taken at once, 1 to 4) and `lifetime` the time
  from creation to that moment, in five fixed buckets. The room table carries two counters for this, `peak_members`
  and `relayed`, which disappear with the room; nothing in the metrics names a room. Rooms already open when this was
  deployed (`peak_members` 0) are not counted. Failed or malformed requests never reach these counters.
- **Platform mixes**: a room keeps a bitmask of the platform categories (`platformCategory`) that ever sat in it, and at close a
  multiplayer room (largest party above 1) adds `rooms_cross_platform` (two or more categories), `rooms_android`,
  `rooms_android_cross`, `rooms_android_pc` (Android with Windows, Linux or Steam Deck), `rooms_android_relayed` and
  `rooms_android_cross_relayed`, and one value of the `platform_mix` dimension: the categories in the fixed order Windows, Linux,
  Steam Deck, Android, Other joined by `+` (at most 31 values). Single-player rooms, rooms open when this was deployed and
  reconnects add nothing, and a room is counted once when its last seat goes. `platform_mix_first_day` in the history says
  when it began, and the dashboard shows it under Multiplayer activity. Used relay is the `relayed` flag below: the relay
  carried at least one frame, so a room can be both direct and relayed.
- **Relay rooms** (`rooms_relayed`) are ended rooms in which the relay forwarded at least one frame; the room is marked
  with one write, never per packet. Peer-to-peer traffic is invisible to the lobby, so direct success is not measured.
- **History** (`/admin/api/history`) also returns `totals` for the range, `previous` for the same number of days
  before it, and `comparison` (current, previous and percent change; `null` when the previous value is 0) for sessions,
  rooms created, joins, rooms with a guest and the peaks.
- **Country** is Cloudflare's `request.cf.country`, set by the Worker in `X-DCP-Edge-Country` (replacing any value the
  client sent) and kept in the socket's attachment while it is open. Missing, `XX` or `T1` is `Unknown`. The local
  server counts every client as `Unknown`. Platforms other than Windows, Linux, Steam Deck and Android are `Other` (Android sessions
  before this was added were counted as `Other` and are not rewritten); versions that are not
  a dotted number such as `0.8.0` are `Other`, and after 64 values in a day new ones are `Other` too.

**Party snapshots.** `party.report` is an optional request: a client that never sends it signs in, creates and joins
rooms, uses P2P and the relay and appears in every other figure exactly as before, and the sign-in answer, the lobby
protocol and the online protocol are unchanged (an object from before this operation answers it `bad_request`, which a
client treats as "not collected"). It carries only numbers:

```
{"op": "party.report", "seq": 7, "classes": [0, 2, 3], "host": 0}
```

- `classes`: 1 to 4 class indexes of the game (0 Fighter, 1 Amazon, 2 Elf, 3 Dwarf, 4 Sorceress, 5 Wizard), in any
  order; a class may repeat. `host` (optional): the class index of the room's owner, which must be one of `classes`.
  Anything else is `bad_request`: a missing or non-array `classes`, another size, an index outside 0 to 5 or not an
  integer, a `host` that is not in the party, any other field, and any repeated key. The server never reads a name,
  a string or a count from the request.
- Only the room's owner may send it, on a connection with `presence: true` that is in a room, and no more classes than
  the room has slots or members (`not_found`, `not_owner`, `bad_request`). The Connection test never qualifies. The owner, not
  every member, reports, so a party is counted once. Any client may send it; its `client` changes nothing in these rules.
- It is answered `{"counted": true}`, or `{"counted": false}` for an exact repeat of the last party counted in the same
  room. The room keeps a salted digest of that party (`rooms.party_report`, gone with the room), so a reconnect or
  `room.resume` of the host does not count it again.
- Accepted snapshots are added to today's rows of `metrics_daily_dimensions`, in at most eight upserts, with values the
  server builds from the class indexes: `character` (each class in the party, so a repeated class counts twice),
  `host_character`, `party_size` (`1` to `4`), `party_composition` (the classes in the game's index order joined with `+`,
  such as `Fighter+Elf+Elf`; 209 possible values) and `party_duplicate` (`yes` or `no`). The dimensions hold 6, 6, 4, 209
  and 2 values, 227 rows per day at most, and a value outside those sets cannot be written. Guest classes are not stored
  separately: they are `character` minus `host_character`. Seat order is not kept. The 64-value cap of the other
  dimensions does not apply to them.
- Each counted snapshot also adds `party_report_project` (the sender's project) and `party_report_room` (the room's
  class from its members' projects: `dragon_only`, `opencrown_only`, `mixed`, `other`), at most 4 values each.
- Nothing else about the sender or the room is stored with the counts, and no event log exists. `/admin/api/history` returns
  the dimensions and `party_first_day`, the first day any snapshot was counted (`null` before the first one), so the
  dashboard can tell "nothing reported yet" from "nothing in this range". Rooms from before the first snapshot have no
  character figures at all.
- A failure to write the counts never fails the request.

**Comms Wheel statistics.** `comms.report` is optional and needs a sign-in (any connection, not only a room's). It carries
only numbers:

```
{"op": "comms.report", "seq": 8, "counts": [0, 2, 0, 0, 1, 7, 0, 3]}
```

- `counts`: exactly eight integers, index = the stable Comms Wheel message id (0 `hello`, 1 `thanks`, 2 `good_job`,
  3 `follow_me`, 4 `group_up`, 5 `need_help`, 6 `ready`, 7 `lets_go`). Anything else is `bad_request`: another length, a
  negative or non-integer value, all zeros, any other field, and any repeated key. A count above 50 is taken as 50, so one
  report cannot move a total by more than 400. The answer is `{}`.
- Limits, separate from every other request: the whole lobby (burst 30, then one per 30 s), one account (burst 3, then one
  per 2 minutes) and one address group (burst 12, then one per 30 s); a refusal answers `limit`, spends none of them and is
  counted as `comms_report_limited`.
- Stored in `comms_usage` (`message` 0-7, `uses`), eight rows at most, with `comms_since` in `meta`. No account, name,
  address, room, text, time or per-report record is kept. `/admin/api/summary` returns it as `comms`:
  `{ since, total, most_used, messages: [{ id, key, name, uses, percent }] }` (messages in id order, `percent` to one decimal,
  `most_used` the key of the highest count, the lowest id on a tie, `null` while the total is 0). The dashboard's "Comms
  Wheel" section shows Total Uses, the most used message and a table of every message with its count and share. Counts begin
  when the lobby first starts with this table; earlier use is not known.
- The table is created with `CREATE TABLE IF NOT EXISTS` when the object starts, so no Wrangler migration is needed. The
  Worker must be redeployed for the request to exist; until then clients get `bad_request` and drop their counts.

The tables are created with `CREATE TABLE IF NOT EXISTS` when the Durable Object starts, after the existing schema and
migrations; the four room columns are added to `metrics_daily` (and `peak_members`, `relayed` to `rooms` by migration
3) only when missing, with default 0, so no existing row is changed or emptied, and no Wrangler migration is needed. They are plain tables, so
Cloudflare's Durable Object data browser shows them too.

**Dashboard**: `https://dcp-lobby.<subdomain>.workers.dev/admin` (the production lobby: `/admin` on
`https://dcp-lobby.saulobenigno.workers.dev`). The page and its script and stylesheet are public static files; the
numbers come from `GET /admin/api/summary` and `GET /admin/api/history?days=N` (1 to 365, 30 by default), which need
`Authorization: Bearer <DCP_DASHBOARD_TOKEN>`. The page asks for the token in a password field, keeps it in memory
(in `sessionStorage` only with "Keep for this tab") and never puts it in a URL. With **Keep for this tab** a reload of the same tab
signs in again from `sessionStorage` and returns to the same Dashboard or Bugs tab; another tab, a new window or a browser restart
asks again, and without it a reload always asks again. A refused token is removed at once. Once signed in the login panel gives way
to a menu button at the top right (Dashboard session, Sign out); **Sign out** clears the token and the saved tab. Nothing is
stored in `localStorage` or a cookie. Every `/admin` answer is `no-store`
with a restrictive Content-Security-Policy (own script and style only, no inline code, no framing), `nosniff` and
`no-referrer`, and no CORS headers.

**Public statistics**: `GET /stats` (no token) is what the launcher's Home page reads (docs/LAUNCHER.md, Home). It returns only
anonymous totals, with the dashboard's own technical names, from the same state and formulas as the dashboard. The launcher
chooses the wording players see.

```json
{ "generated": "2026-11-23T03:00:00.000Z",
  "live": { "online": 14, "lobby": 7, "in_rooms": 5, "open_rooms": 3, "peak_today": 22 },
  "today": { "sessions": 23, "rooms_created": 44, "joins": 19 },
  "last_30_days": { "rooms_created": 10860, "successful_joins": 4060, "parties_reported": 2364, "average_party_size": 2.24,
                    "rooms_with_guest": 1961, "classes": [{ "class": "Sorceress", "count": 1397 }] },
  "lifetime": { "sessions": 11349, "players": 3842, "since": "2026-09-01" } }
```

| Field | Dashboard value |
|---|---|
| `live.online`, `live.in_rooms`, `live.open_rooms` | Online now, In rooms, Open rooms |
| `live.lobby` | Players listed in the public Lobby |
| `live.peak_today` | Peak today (`today.peak_online`, raised by the live count) |
| `today.sessions`, `today.rooms_created`, `today.joins` | Sessions today, Rooms today, Joins today (not unique players) |
| `last_30_days.rooms_created`, `successful_joins`, `parties_reported`, `average_party_size` | History for 30 days |
| `last_30_days.rooms_with_guest` | Rooms with a guest: rooms that ended with at least one guest |
| `lifetime.sessions` | Sessions summed over every retained day of `metrics_daily` (never pruned): the same Sessions as the dashboard, reconnect window included |
| `lifetime.since` | First day with a recorded session: where the total starts, and the only date it can claim to cover |
| `lifetime.players` | Distinct accounts (rows of `accounts`, never deleted), one per account however many sessions; includes accounts that only ran the Connection test |
| `last_30_days.classes` | Characters in parties, most played first; class appearances in reported parties, not players |

- `lifetime` is additive and always optional: it has no core field, a missing or unreadable value is `null`, and it can
  never fail the answer. The object keeps a complete lifetime answer and a complete 30 day answer for 10 minutes, and the Worker keeps the last good
  lifetime values for an hour.
- Within a section the core fields (`online`, `lobby`, `open_rooms`; `rooms_created`; the three 30-day counts) must be valid
  or the section is `null`. The newer fields (`in_rooms`, `peak_today`, `sessions`, `joins`, `rooms_with_guest`, `classes`)
  are `null` when they cannot be read and never take the rest down; an answer that has only the core fields is still served.
- The 30 days are today and the 29 days before it, America/Sao_Paulo days. Nothing about a player, account, address, room,
  platform, version or country is in it, and reading it creates no session, presence or row. Only GET and HEAD are
  accepted (405 otherwise); `/admin` is unchanged.
- Each Worker isolate asks the object at most every 30 seconds (every 5 seconds after a core section failed) and keeps
  the last good value of every field: 3 minutes for the live and today fields, 30 minutes for the 30-day ones. A value
  that cannot be refreshed keeps its last good one until then, then becomes `null`. When no section is available the
  answer is `503 {"error":"unavailable"}` (`no-store`); a complete answer is `Cache-Control: public, max-age=30`, a
  partial one `no-store`. The object is reached by a stub call, never by an HTTP request to the public address.

```
curl -H "Authorization: Bearer <token>" https://dcp-lobby.<subdomain>.workers.dev/admin/api/summary
curl -H "Authorization: Bearer <token>" "https://dcp-lobby.<subdomain>.workers.dev/admin/api/history?days=90"
```
