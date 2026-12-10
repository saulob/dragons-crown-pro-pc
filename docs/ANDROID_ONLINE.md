# Android online play

Status: **implemented in `-Gpu` packages; not tested on a device or against other players.** Online play is
documented in [ONLINE.md](ONLINE.md). This document covers only what differs for an Android client.

The Android client is the desktop one: `src/net/` and `runtime_online` with the same installers (platform report,
party, Early Story Online, Comms Wheel, Boss Battle Online and statistics, Combat Statistics, party pass guard),
configured from `dcp.ini` and the online imports checked before binding, as in `src/loader.c`. The adaptations are:
- `platform_name` returns `Android`;
- TLS trusts the system CA directory (the Conscrypt APEX copy, then `/system/etc/security/cacerts`), whose files
  `websocket_posix.cpp` loads one by one, since they are not named by OpenSSL hash;
- OpenSSL's `libssl` is linked statically next to `libcrypto`;
- the manifest asks for `INTERNET`.

Online Play, the player name, lobby and friends are set on the launcher's Online page, the desktop one.

## Principle

Android players join the same lobby, use the same `online_protocol`, the same relay and the same integrity rules as
Windows, Linux and Steam Deck players. There is no Android-only protocol, server, room type or rule. The lobby service
(the Worker under `server/lobby/`) is not changed or redeployed for the port.

## What already exists (confirmed by inspection)

- [ONLINE.md](ONLINE.md) ("Privacy and usage statistics") states that Android clients use the same lobby and
  `online_protocol`, that the reported platform is informational and never decides who can join, and that the service
  counts Android sessions and mixed PC and Android rooms.
- `server/lobby/src/metrics.js` lists `Android` among the known platforms.
- The client reports its platform from `platform_name` in `src/net/online_version.cpp` (`Windows`, `Steam Deck` or
  `Linux` today), sent by `src/net/lobby_link.cpp`.

The only required client change is that `platform_name` returns `Android` on Android. No other device information is
sent unless the player turns on Share Device Diagnostics (Gameplay page, Off by default): then one report per game run
goes to `device.report`, as [ONLINE.md](ONLINE.md) ("Share Device Diagnostics") describes. The game screen
(`GameActivity`, `SessionStats.java`) keeps the run's summary in `files/telemetry/runs/` while it runs; the launcher
(`LauncherActivity`, `DeviceReport.java`) turns it into a report when it records the run's outcome and queues it in
`files/telemetry/pending/`; `launcher/device_reports.cpp` sends the queue from the launcher's process, or discards it
when the option is off.

## Client components on Android

| Component | Files | Android work |
|---|---|---|
| Lobby link, rooms, capabilities | `src/net/lobby_link.cpp`, `src/runtime_online.cpp`, `src/runtime_matching2.cpp` | None expected (portable C++) |
| WebSocket over TLS | `src/net/websocket.cpp`, `src/net/websocket_posix.cpp` | Load the Android CA store or a pinned bundle (see [ANDROID_ARCHITECTURE.md](ANDROID_ARCHITECTURE.md), B) |
| Peer UDP, STUN, relay frames, IPv6 endpoints | `src/net/peer_socket.cpp`, `src/net/stun.cpp`, `src/net/relay_frame.cpp`, `src/net/relay_ends.cpp`, `src/net/addr.cpp` | None expected; behaviour on mobile networks measured in phase 11 |
| UPnP port mapping | `src/net/upnp.cpp` | SSDP multicast on Wi-Fi needs a multicast lock and its permission; on mobile data UPnP does not apply and the relay or a direct IPv6 path is used |
| Connection test | `src/net/connection_test.cpp` | Runs unchanged; its Windows Firewall prompt step has no Android counterpart |
| Game RUDP | `src/runtime_rudp.cpp` | None expected |
| Integrity, cheat lockout, character integrity | `src/runtime_integrity.c`, `src/runtime_cheats.cpp` and the rules in [ONLINE.md](ONLINE.md) ("Character integrity") | None: the same code and the same rules. Android must not weaken them. |
| Telemetry, leaderboards, bug reports | as on the desktop | Platform `Android` only |
| Share Device Diagnostics | `launcher/device_reports.cpp`, `SessionStats.java`, `DeviceReport.java` | Android only: device, driver and run reports (opt-in) |

Android permissions needed: `INTERNET`, `ACCESS_NETWORK_STATE`, and `CHANGE_WIFI_MULTICAST_STATE` for UPnP discovery.
Recent Android releases add local-network access controls for apps; whether UPnP discovery is affected on the target
Android version is checked in phase 11.

## Mobile network conditions

- Mobile data is usually behind carrier-grade NAT, often IPv6-only with NAT64. Direct IPv4 peer links will often be
  impossible; the existing relay fallback and IPv6 endpoint handling are the expected paths. Relay share for Android
  rooms is already measured by the service.
- Wi-Fi power saving can add latency; the existing link-quality and ping overlay diagnostics apply unchanged.
- Moving between Wi-Fi and mobile data changes the local address mid-session. The current client's behaviour when its
  address changes has not been examined for this case; it is a phase 11 test.

## Lifecycle

When the app goes to the background an online game is not paused: the session keeps its timeouts and only the picture
and the audio stop (see [ANDROID_VULKAN.md](ANDROID_VULKAN.md), surface lifecycle). Android may still stop the
process of a long-hidden app, which other players see as a stalled peer, as the existing session timeouts already handle on
the desktop when a game window freezes. A foreground
service to keep online sessions alive in the background is not proposed.

## Cross-architecture correctness

The port carries the game's own network messages unchanged; what each peer simulates is the PS4 game's design. If the
game kept peers consistent by lockstep simulation, identical results on x86-64 and ARM64 would be required. The
current understanding is that it synchronises state, so small floating-point differences would not diverge a session,
but this is an inference, not a verified fact.

The translator executes the guest's SSE and AVX arithmetic with IEEE semantics, so most guest results match x86-64
bit for bit. x87 arithmetic is exact only if the translator keeps 80-bit precision; FEX has a reduced-precision x87
option that must stay off unless phase 11 shows it harmless. Host code in the runtime is covered by the rules in
[ANDROID_ARM64.md](ANDROID_ARM64.md) ("Host code portability").

## Early Story Online on Android

The setting is the desktop's: Off by default, in the launcher's Online page, Settings tab (Online play On), saved to
`user/dcp.ini` and read by the game at its next start. Until it is On the game keeps its own behaviour: no online
question after the Inn, and the native Castle Gate help ("Network Status", "Press OPTIONS to open Network Menu").
With it On, Hydeland offers the online question and Triangle opens the Network Menu, with the hint "[Triangle] Open
Network Menu" on the game's top help dialog. The startup log's `Early Story Online:` line says which value the game read.

## Tests (phase 11)

1. Android host with PC guests, and PC host with Android guests, on Wi-Fi and on mobile data.
2. Relay-only and direct-IPv6 sessions.
3. Early Story Online, Boss Battle Online and the party pass guard across platforms.
4. Integrity rules: an Android client with cheats active is refused exactly as a PC client is.
5. A long session (an hour or more) with Android and PC players, checking for divergence or desynchronisation.

Production services are used only as players would use them; no test changes or redeploys the Worker.

## Phase 02 (historical)

No online code was added or changed: the Worker, Friends, Lobby, Leaderboards, P2P and relay paths and the character
integrity and cheat rules are untouched, and the development package has no network permission. Adaptations still
needed when the runtime is ported: the `Android` platform name in the client, the Android CA store for TLS, the
lifecycle rules above (background, network changes) and the cross-architecture checks.
