// What the Online page shows, apart from drawing it: its tabs and sections, the Online play switch and the players the
// lobby lists.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "net/json.h"

namespace dcp {

enum class OnlineSection {
    kTabs,
    kCharacterIntegrity,
    kOnlinePlay,
    kParticipation,
    kFriendRequests,
    kOnlineName,
    kFriendCode,
    kConnectionTest,
    kPingDisplay,
    kEarlyStoryOnline,
    kFriends,
    kLobbyVisibility,
    kLobbyPlayers,
    kOnlineOff
};

enum class OnlineTab { kSettings, kFriends, kLobby };
inline constexpr OnlineTab kOnlineTabs[] = {OnlineTab::kSettings, OnlineTab::kFriends, OnlineTab::kLobby};
const char* OnlineTabLabel(OnlineTab tab);

// The tabs come first. With online play off Settings holds only its switch and the other tabs say it is off.
std::vector<OnlineSection> OnlinePageSections(bool on, OnlineTab tab, size_t friend_requests, bool lobby_visible);

// `on` is the effective state: DCP_ONLINE, when set, wins over the saved switch and locks it.
struct OnlinePlaySwitch {
    bool on = false;
    bool locked = false;
};
OnlinePlaySwitch ResolveOnlinePlay(bool saved);

inline constexpr char kConnectionTestRequired[] = "Run the Connection test on the Online page before playing online.";
// Under the running Connection test on Windows, whose firewall may ask about the multiplayer port's first use; none
// elsewhere.
const char* ConnectionTestRunningNote(bool windows);

// How the Connection test section is drawn: while PLAY waits for the test it is a gold panel with the Run test button as
// the primary action; otherwise the plain row.
struct ConnectionTestLook {
    bool panel = false;
    bool primary_button = false;
    const char* required_text = nullptr;
};
ConnectionTestLook ConnectionTestLookOf(bool required);

// The panel's border and tint, 0 to 1, for the seconds since a blocked PLAY pointed at it: a few soft pulses that fade
// out; 0 before and after.
inline constexpr double kConnectionTestEmphasisSeconds = 2.5;
float ConnectionTestEmphasis(double seconds_since_blocked);

// The launcher asks whether PLAY may start every frame to grey its button, and once more when PLAY is pressed.
class PlayAttemptDetector {
public:
    bool Pressed(int frame) {
        const bool again = frame == last_frame_;
        last_frame_ = frame;
        return again;
    }

private:
    int last_frame_ = -1;
};

// The projects that share the lobby, as the lobby's own PROJECTS registry (server/lobby) names them: what a
// client's hello `client` says, never a proof of identity. kUnknown is a client that names none, such as every build of
// this project before the field.
enum class ClientProject { kDragon, kOpenCrown, kOther, kUnknown };

struct ClientProjectInfo {
    ClientProject project;
    const char* id;     // the lobby's project id
    const char* name;   // shown beside the icon
    const char* icon;   // an embedded launcher icon file
    const char* client; // the hello `client` it sends; null for kOther and kUnknown
    bool artwork;       // the icon is the project's official artwork, drawn in its own colours
};
inline constexpr std::array<ClientProjectInfo, 4> kClientProjects{{
    {ClientProject::kDragon, "dragon", "Dragon's Crown Pro PC", "app-icon.svg", "DCP-PC", true},
    {ClientProject::kOpenCrown, "opencrown", "OpenCrown", "opencrown.svg", "OpenCrown", true},
    {ClientProject::kOther, "other", "Other client", "avatar.svg", nullptr, false},
    {ClientProject::kUnknown, "unknown", "Unidentified client", "avatar.svg", nullptr, false},
}};
const ClientProjectInfo& ClientProjectOf(ClientProject project);
// Letters compared without case, spaces, dots, underscores or dashes; empty is kUnknown, anything unlisted kOther.
ClientProject ProjectOfClient(std::string_view client);
// The project to present: the hello `client` when it names one; otherwise an official release's MAJOR.MINOR.PATCH version
// (every build before the field existed sent exactly that) is this project, and anything else stays kUnknown. Presentation
// only: never a proof of identity.
ClientProject ProjectOfPlayer(std::string_view client, std::string_view version);
// "v1.4" for "1.4" or "v1.4"; empty for empty.
std::string VersionLabel(std::string_view version);

struct OnlinePlayer {
    std::string account; // names the player in lobby requests; never shown
    std::string name;
    bool online = false;
    bool in_room = false;
    // What the friend's own client advertised while online; empty or 0 when it did not say.
    std::string platform;
    std::string version;
    int online_protocol = 0;
    std::string client;
    bool client_listed = false; // false from a lobby that does not list clients
    ClientProject project = ClientProject::kUnknown;
};

// The in-game player card's System line for a room member: "Windows · v2.1.0" for this project and for clients that name
// none, as before; "OpenCrown · Android" for another project, whose version would read as one of this project's.
std::string MemberSystemType(const std::string& client, const std::string& platform, const std::string& version);

// The rows of friends.list "friends" or friends.requests "incoming"/"outgoing".
std::vector<OnlinePlayer> ReadOnlinePlayers(const net::Json& rows);
const char* FriendPresence(const OnlinePlayer& player);

// The line under a friend's name: "Online, in a room · OpenCrown · Android · v1.9.6", and whether to add "Incompatible" (a
// room of another online protocol). The project is left out when the lobby lists no clients.
struct FriendStatus {
    std::string text;
    bool incompatible = false;
};
FriendStatus FriendStatusOf(const OnlinePlayer& player);
std::string FriendRequestText(const OnlinePlayer& sender);

// What the lobby says this player is to the one reading the list.
enum class LobbyRelation { kNone, kPending, kFriend, kIncoming };

struct LobbyPlayer {
    std::string player; // the handle of this listing; never shown
    std::string name;
    std::string version; // empty from a client that did not say
    std::string platform;
    bool version_unrecognized = false; // the client sent a version that is not in its project's form
    bool platform_listed = false;      // false from a lobby that does not list platforms
    LobbyRelation relation = LobbyRelation::kNone;
    bool client_listed = false; // false from a lobby that does not list clients
    ClientProject project = ClientProject::kUnknown;
};

// Requests to answer first, then pending, friends and everyone else, by name within each.
void SortLobbyPlayers(std::vector<LobbyPlayer>& players);
// The rows of lobby.list "players", sorted.
std::vector<LobbyPlayer> ReadLobbyPlayers(const net::Json& rows);
std::string LobbyVersionLabel(const LobbyPlayer& player);
// The platform as the player's client reported it; empty when the lobby lists no platforms.
std::string LobbyPlatformLabel(const LobbyPlayer& player);
// The parts of the line under a Lobby name: "OpenCrown", "v1.4", "Android"; no project from a lobby that lists none.
std::vector<std::string> LobbyClientParts(const LobbyPlayer& player);

// A view of the Lobby by project; it reads nothing new from the lobby. Unidentified clients are in All only.
enum class LobbyFilter { kAll, kDragon, kOpenCrown };
inline constexpr LobbyFilter kLobbyFilters[] = {LobbyFilter::kAll, LobbyFilter::kDragon, LobbyFilter::kOpenCrown};
const char* LobbyFilterLabel(LobbyFilter filter);
bool LobbyFilterMatches(LobbyFilter filter, const LobbyPlayer& player);
size_t LobbyFilterCount(LobbyFilter filter, const std::vector<LobbyPlayer>& players);
// Only a Lobby with a Dragon's Crown Pro or OpenCrown player can be filtered.
bool LobbyListsClients(const std::vector<LobbyPlayer>& players);
std::string LobbyUpdatedText(int minutes);

struct LobbyAction {
    const char* text = nullptr;
    bool enabled = false;
    bool primary = false;
    bool decline = false; // Decline sits beside it
};
LobbyAction LobbyActionOf(LobbyRelation relation);

// When the Lobby list is read: rarely by itself, at once for a friend event or the button, one read at a time.
class LobbyRefresh {
public:
    static constexpr double kAutoSeconds = 300.0;
    // The lobby gives back one read every 5 s.
    static constexpr double kManualGapSeconds = 5.0;
    static constexpr double kRetrySeconds = 30.0;

    bool active() const { return active_; }
    bool Due(double now) const { return !active_ && now >= next_; }
    void Start(double now) {
        active_ = true;
        started_ = now;
        next_ = now + kAutoSeconds;
    }
    void Finish() { active_ = false; }
    void Fail(double now) {
        active_ = false;
        next_ = next_ < now + kRetrySeconds ? next_ : now + kRetrySeconds;
    }
    void Soon(double now) { next_ = now; }
    bool Manual(double now) {
        if (active_ || now - started_ < kManualGapSeconds) return false;
        next_ = now;
        return true;
    }
    void Reset() {
        active_ = false;
        next_ = 0;
    }

private:
    bool active_ = false;
    double next_ = 0;
    double started_ = -1e9;
};

} // namespace dcp
