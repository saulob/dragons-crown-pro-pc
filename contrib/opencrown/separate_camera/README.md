# Separate cameras in online adventures (from OpenCrown)

Offered by OpenCrown, an independent Dragon's Crown Pro PC port, for this project to adopt, adapt or ignore as it sees
fit. Nothing here is built or wired into this project. `own_camera.cpp` / `own_camera.h` are OpenCrown's source as
reference (GPL-2.0-or-later). **All game addresses below are for OpenCrown's patched 1.03 executable**; this project
supports other executables, so every address needs re-finding (the byte patterns are listed for that).

## What it does

In the stock game every machine in an online party shows the host's camera: one view that frames all players, so
nobody can walk further than the screen edge from the others. With separate cameras each machine's camera frames only
its own players (several couch players on one machine all count), so players can split up within a stage. Fights stay
shared: when a fight section starts, every machine is held at the same arena edge until it is over.

It applies only in adventure stages of an online party with at least one remote player. In town (round 9), offline,
alone in a room, or while this machine has no living player in the stage, every hook runs the original code with the
original result.

## How a room agrees, and the fallback

- The host decides. A host with the feature switched on (OpenCrown: launcher option, default on) turns it on for the
  room only while **every** peer it is linked to has said it runs the feature (a type 3 message, below, within the last
  3 s). A peer that joins and has not said so yet turns the room off only after 5 s, so a joiner that leaves at once does
  not flip the camera mid-fight.
- Guests follow the host's last word. No word for 3 s means off.
- Off = the shared camera on every machine, exactly the stock behaviour. A room with any client that does not speak the
  messages (an official build today, an older OpenCrown, OpenCrown's Android build) therefore stays on the shared camera.
- Each machine still sends every camera command the game makes, so a peer without the feature keeps receiving the
  host's view even while the feature's hooks are installed.

## How it works

1. **Own view.** The camera's player loops ask for players through `0x2c4a00(ObjMgr, i)`. Four call sites are
   redirected: the two "who is valid" loops of PlayerBounds `0x374be0` (only when called from camera code
   `0x370f00..0x377000`; event objects that also call it keep the full union) and the two edge-push / direction loops
   of camera AIUpdate `0x3721a0`. A player that is not local returns NULL there. "Local" is the game's own test
   `0x271a0` on the GameServer player record (`[gs+0x80] + 0xa8 + i*0x23b0`: control kind `+0x21e0 == 0` and not
   `+0x21e4 & [0xc15b20]`).
2. **Command stream.** The camera is host-owned and command-driven: SendDiffs `0x371ca0` builds commands (types 1, 2, 3,
   5, 6) from the AI's wanted values and sends them, and only OnObjectCommand `0x371a30` applies them, from the queue, on
   every machine the host's stream. So a guest's camera is a mirror of the host's whatever its AI computes. The feature
   applies each command SendDiffs sends to the local camera at once (through the original `0x371a30` body) and drops
   queued commands of those types. Type 4 (camera mode word) stays shared. Muting the sends instead freezes the camera
   on every machine; filtering the player loops alone changes nothing (both were tried).
3. **Shared fight lock.** Stage sections are `DcBSGItem_ScrollCheck` items (state `+0x5b`: 0 waiting, 1 running, 2 done;
   id `+0x1f8`, unique per stage file and the same on every machine). A waiting section starts when the **local** view
   overlaps its x range (`0x464b90`), and enemies spawn only on the host. With separate views that splits the party, so:
   - the host also starts a waiting section when a guest's reported view overlaps it (same overlap test, re-implemented
     for a foreign rectangle);
   - a guest starts a section only when the host lists it as running, and ends it (`vt+0xa8(2)`) when the host stops
     listing it; meanwhile its live-enemy count (`0x464e30`) reads INT_MAX so it never ends on its own;
   - the arena lease (scroll limits `+0xcc/+0xd0`, written by `0x464970` through `0x113f0/0x11410`) becomes one-sided:
     the forward edge (towards the less explored side of the stage, else the way the starting view was heading, else
     the edge farther from its centre) stays, the back edge is lifted, so players can walk back but nobody passes the
     forward edge. Sections the stage script ends itself (`+0x34e`, boss arenas) keep the two-sided lease;
   - live enemies hold the party: while a section the host started still has live enemies, every machine writes a lease
     at its forward edge each frame and the host wakes no section reaching past it. A hold whose enemy count has not
     changed for 120 s (10 s once the game ended the section) is released, for enemies nobody can reach.
4. **Lease readers.** The lifted edge (+/-10,000,000) is only for the clamps (camera AIUpdate, the move commits
   `0xf3b90 / 0xf55d0`, `0x2b1870`). Every other caller of the getters `0x11430 / 0x11440` (all 36 call sites were
   checked) uses the edges as arena geometry (Ancient Dragon, Gargoyle gate cannon, Kraken, Evil Wizard, pirate cannon,
   tutorial) and gets the game's own edge; without this the dragon appeared millions of units away.
5. **Remote players at a wall.** The move commit `0xf3b90` clamps an actor to the lease; with per-machine leases a
   remote player's replica stood at this machine's wall while its owner walked on. The two lease tests there answer
   "no lease" for a player that is not local, so only its owner walls it.

## Game addresses and behaviour it relies on (patched 1.03)

Every site is compared with the expected bytes before patching; any mismatch installs nothing.

| Site | Expected bytes | Purpose |
|---|---|---|
| `0x374c7a`, `0x374d7a` | `e8 81 fd f4 ff`, `e8 81 fc f4 ff` (call `0x2c4a00`) | PlayerBounds player loops (own view) |
| `0x372845`, `0x372b25` | `e8 b6 21 f5 ff`, `e8 d6 1e f5 ff` | AIUpdate player loops (own view) |
| `0x371a30` | `55 48 89 e5 48 85 f6` | OnObjectCommand entry: drop queued types 1, 2, 3, 5, 6 |
| `0x371d98 0x371e3c 0x371eeb 0x371f51 0x371fb8` | `ff 90 68 01 00 00` (call `[rax+0x168]`) | SendDiffs sends: send, then apply locally |
| `0x4648ea` | call `0x464b90` | section "in view" test (host: also guests' views; guest: the host's list) |
| `0x464ae2` | call `0x464e30` | live-enemy count (guest: INT_MAX while the host runs the section) |
| `0x464b53`, `0x464b65` | call `0x113f0`, jmp `0x11410` | lease setters: one-sided lease and the hold |
| `0xf3ed8`, `0xf3f5e` | call `0x11450` | move commit lease tests: owner-only clamp |
| `0x11430`, `0x11440` | `8b 87 cc 00 00 00 c3`, `8b 87 d0 00 00 00 c3` | lease getters: game's own edge for non-clamp callers |

Data read (offsets from the game-system object `[0xc1dc40]`): `+0x78` peer system (`+0x16908` connected bits, `+0x16918
+ 0x1c*i` slot table), `+0x80` GameServer (host test `0x26220`), `+0x88` Act (`+0x108` round, `+0xf0` stage index),
`+0x90` player manager (`+0x120 + 0x20*i`). Player: `+0x103` state, `+0x7e4` stage index, `+0x3f0` x. ViewCamera
(`sys+0xc0`): view rectangle `+0x9c/+0xa4/+0xb0/+0xb8`, lease `+0xcc/+0xd0`, lease timer `+0xd4`. Section: `+0x1f8` id,
`+0x344/+0x348` range (plus base x `vt+0x2b0`), `+0x34e` script-ended, `+0x360` always-in-view, `+0x5b` state.

## Peer messages

Three small unreliable datagrams, resent while the state lasts. All fields little endian; each starts with the magic
`OCW1` (`0x3157434f`) and a 32-bit type.

| Type | Sender | Rate | Body after magic and type |
|---|---|---|---|
| 3 room agreement | everyone, while online | every 30 frames | 1 byte flags: bit 0 = sender is host, bit 1 = on (the host's decision); padded to 12 bytes |
| 1 guest view | guests, while the feature is on | every 6 frames | round, stage, view left, right, top, bottom (6 x s32) |
| 2 host sections | host, while the feature is on | every 6 frames | round, stage, count (s32), count x {section id s32, forward dir s8 (+1 right, -1 left)}, hold left, hold right (s32; absent = no hold) |

Receivers ignore a message for another round or stage, and treat a host silent for 3 s as off. In OpenCrown these
travel as "side" datagrams of its own peer transport (at most 512 bytes, one per peer, no ordering or retry).

## Proposed wire slot for this project

So that both ports could later turn it on in mixed rooms, on this project's terms:
- **'DN' type `0x40`** (from the third-party range in docs/ONLINE.md) carries one camera message: the 12-byte 'DN'
  header with the link's tags (as for DATA), then the message above unchanged. Unreliable, at most 512 bytes of body,
  only on a connected link. Official builds already drop type `0x40` without effect, so sending it into a mixed room
  is harmless and the room stays on the shared camera.
- **hello capability `separate_camera: true`**, sent only by a client that implements the messages, so the dashboard
  can count it and the lobby could later tell members about it (for example in Member rows) before the P2P agreement
  runs. The on/off decision stays the host's, as above.
- If this project defines its own version instead, OpenCrown would follow it: the capability name and the type number
  are the only things both sides need to agree on.

## Known limits

- Addresses and byte patterns are for OpenCrown's patched 1.03 only.
- Tested by OpenCrown with scripted two-instance runs and human two-player play-tests, and in use by its players since
  its 1.0.8; three or four players and couch players together with a remote player were not tested online.
- A host without the feature and a guest with it: the guest never hears a host word, so it stays on the shared camera
  (by design; not run as a test).
- The camera mode word (type 4) stays shared; its effect on split views was never seen (it was not sent in the runs).
- Once, a host's replica of a far-ahead guest lagged up to ~1500 units behind its owner for a few seconds before
  catching up; the cause was not found.
- Unknown interaction with this project's own camera options (Camera Mode, Camera Zoom, Follow Player, True Ultrawide)
  and with Boss Battle and Early Story sessions; those would need their own checks.
- OpenCrown's switches: `DCP_OWN_CAMERA=0` (do not ask for it when hosting), `DCP_OWN_CAMERA_FILTER/_RX/_LOCAL=0`
  (leave one part out, for tests), `DCP_OWN_CAMERA_LOG=N`, `DCP_OWN_CAMERA_RXLOG=N`, `DCP_OWN_CAMERA_LOCKLOG=0`.

## OpenCrown helpers the source uses

- `DCP_SYSV`: `__attribute__((sysv_abi))`, the game's calling convention.
- `dcp::hle::vblank_count_public()`: the frame counter (vblanks waited).
- `dcp::net::rudp::side_broadcast(buf, len)` sends one message to every connected peer; `side_peers()` counts them;
  `set_side_handler(fn)` registers `fn(context, data, len)`, called on a network thread for each message received (the
  context id names the peer).
