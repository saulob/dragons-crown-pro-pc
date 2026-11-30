// Online play (docs/ONLINE.md): the console services the game's own multiplayer code calls, over the lobby and the
// direct peer link. Everything here is used only when online play is on for a build that supports it; otherwise the
// imports keep their offline behaviour (runtime_services.c) and the bundled NpToolkit2 module.
#ifndef DCP_RUNTIME_ONLINE_H
#define DCP_RUNTIME_ONLINE_H
#include <stddef.h>
#include <stdint.h>

#include "runtime_online_overlay.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Reads the online settings (dcp.ini in user_dir, DCP_* overrides) before the imports are bound. build names the
 * supported game build for the log ("CUSA10454-1.00"); NULL for an unknown build, which stays offline. */
void runtime_online_configure(const char *settings_file, const char *user_dir, const char *build);
/* The online implementation of an import (NID#library), or 0: offline play, or not an online import. */
uintptr_t runtime_online_resolve(const char *name);
/* 1 for an import (NID#library) of an NP, network or Rudp library. */
int runtime_online_library(const char *name);
/* Before binding: every online-library import the game itself binds (game_imports[i] set) must resolve through
 * `resolve`, and every NpToolkit2 one through the online layer, since the bundled module is not initialized for
 * online play. Otherwise online play stays off and the missing imports are logged; returns 0. */
int runtime_online_check_imports(const char (*names)[128], const unsigned char *game_imports, uint64_t count,
                                 uintptr_t (*resolve)(const char *name, int is_data));
/* 1 when the game goes online: Online Play on, a supported build whose online imports resolve, and an identity. */
int runtime_online_active(void);
/* What the lobby hello reports as integrity_flags (runtime_integrity_session_flags); -1 or no source leaves it out.
 * `online` starts the background snapshot the multiplayer reads; nothing on the game or link thread scans the saves. */
void runtime_online_set_integrity_source(int (*flags)(void), int online);
/* Sends a private combat attribute to the room's members (Combat Statistics). The room owner only; the payload is
 * whatever combat_remote_encode produced. 0 when nothing was sent. */
int combat_remote_publish(const uint8_t *data, size_t size);
/* The System type line of the game's player card for an online id ("Windows · v0.8.0"); valid until the next call on
 * the same thread. */
const char *runtime_online_system_type(const char *online_id);

#ifdef __cplusplus
}

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "net/identity.h"
#include "net/online_config.h"
#include "net/peer_socket.h"
#include "net/session_watch.h"
#include "online_view.h"

namespace dcp::online {

struct Settings {
    bool enabled = false;
    net::OnlineConfig config;
    net::Identity identity;
    std::string name; // the in-game online id
    std::string game;
    std::string join_code; // DCP_JOIN_CODE: the game's room search finds only this room
};

const Settings& settings();

// Per-frame work: lobby messages, endpoint exchange and every Matching2 callback (sceNpCheckCallback).
void pump();
uintptr_t matching2_export(const std::string& symbol);
uintptr_t rudp_export(const std::string& symbol);

// The game's peer-to-peer socket (sceNetBind of the "RUDP_NetId" socket), when one is open.
std::shared_ptr<net::PeerSocket> peer_socket();
// The game's peer links now, after the last view of each link it released since the previous call.
std::vector<net::WatchLink> peer_links();
int peer_ping_ms();
struct UpnpView {
    bool working = false;
    bool mapped = false;
    net::Endpoint external;
};
UpnpView upnp_view();

// Toolkit2 presence and friends over the game's lobby connection.
struct FriendRoom {
    uint64_t account = 0;
    std::string name;
    std::vector<uint8_t> data, status;
};
void presence_publish(const uint8_t *data, size_t size, const uint8_t *status, size_t status_size);
void presence_clear();
void friends_fetch();
bool friends_busy();
std::vector<FriendRoom> friends_result(uint64_t *generation);

// What the Online page reads of the game's own lobby connection (the Matching2 link): its state, the account's friend
// code and the full friend list as the lobby last sent it.
struct PageLink {
    int link = RUNTIME_ONLINE_LINK_OFF;
    std::string friend_code;
    bool friends_known = false;
    std::vector<OnlinePlayer> friends;
};
// A copy of that state, taken under the port lock for the moment. Read only: the link, the requests and the lists are
// the game's own to start, serve and refresh.
PageLink page_link();
// This PC's player in an online room: its party slot (-1: unknown) and how many players the room has.
// Outside a room: {0, 0}.
struct RoomView {
    int slot = 0;
    int members = 0;
    uint16_t me = 0;
    uint16_t owner = 0;
};
RoomView room_view();

// Comms Wheel (comms_session.cpp): this player's room as the session rules read it, and the lobby's usage report.
struct CommsPeer {
    uint64_t account = 0;
    int slot = -1;
};
struct CommsRoom {
    int slot = -1;
    int members = 0;
    std::vector<CommsPeer> peers;
};
CommsRoom comms_room();
// The lobby link can take a report now; comms_report_send puts the counts (index = message id) on it.
bool comms_report_open();
bool comms_report_send(const std::array<uint64_t, 8>& counts);
// The lobby's answer to the last report, once: accepted, or failed with its error code.
struct CommsReportResult {
    bool accepted = false, failed = false;
    std::string code;
};
CommsReportResult comms_report_result();
// Called once per game frame after the lobby messages were handled, outside the port lock.
void set_pump_hook(void (*hook)());

// The player card's System type for an online id: this PC's, or what the lobby reported for that player.
std::string system_type(const std::string& online_id);
// A message for the player (an incompatible room was left out or refused), once; empty when there is none.
std::string take_notice();

} // namespace dcp::online
#endif
#endif
