#include "online_view.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <tuple>

#include "net/online_config.h"
#include "net/online_version.h"

namespace dcp {

const char* OnlineTabLabel(OnlineTab tab) {
    switch (tab) {
    case OnlineTab::kSettings: return "Settings";
    case OnlineTab::kFriends: return "Friends";
    case OnlineTab::kLobby: return "Lobby";
    }
    return "";
}

std::vector<OnlineSection> OnlinePageSections(bool on, OnlineTab tab, size_t friend_requests, bool lobby_visible) {
    if (!on) {
        return {OnlineSection::kTabs, tab == OnlineTab::kSettings ? OnlineSection::kOnlinePlay : OnlineSection::kOnlineOff};
    }
    std::vector<OnlineSection> sections{OnlineSection::kTabs};
    switch (tab) {
    case OnlineTab::kSettings:
        for (const OnlineSection section : {OnlineSection::kCharacterIntegrity, OnlineSection::kOnlinePlay,
                                            OnlineSection::kParticipation, OnlineSection::kOnlineName, OnlineSection::kFriendCode,
                                            OnlineSection::kConnectionTest, OnlineSection::kPingDisplay,
                                            OnlineSection::kEarlyStoryOnline}) {
            sections.push_back(section);
        }
        break;
    case OnlineTab::kFriends:
        if (friend_requests > 0) {
            sections.push_back(OnlineSection::kFriendRequests);
        }
        sections.push_back(OnlineSection::kFriends);
        break;
    case OnlineTab::kLobby:
        sections.push_back(OnlineSection::kLobbyVisibility);
        if (lobby_visible) {
            sections.push_back(OnlineSection::kLobbyPlayers);
        }
        break;
    }
    return sections;
}

OnlinePlaySwitch ResolveOnlinePlay(bool saved) {
    const char* forced = std::getenv("DCP_ONLINE");
    if (!forced || !*forced) {
        return {saved, false};
    }
    return {net::parse_bool(forced, saved), true};
}

const char* ConnectionTestRunningNote(bool windows) {
    return windows ? "If Windows asks whether to allow network access, choose Allow access so other players can connect "
                     "to you."
                   : nullptr;
}

ConnectionTestLook ConnectionTestLookOf(bool required) {
    return required ? ConnectionTestLook{true, true, "Connection test required"} : ConnectionTestLook{};
}

float ConnectionTestEmphasis(double seconds_since_blocked) {
    if (seconds_since_blocked < 0.0 || seconds_since_blocked >= kConnectionTestEmphasisSeconds) return 0.0f;
    const double progress = seconds_since_blocked / kConnectionTestEmphasisSeconds;
    const double pulse = 0.5 * (1.0 - std::cos(2.0 * 3.14159265358979 * 3.0 * progress));
    return static_cast<float>(pulse * (1.0 - 0.5 * progress));
}

const ClientProjectInfo& ClientProjectOf(ClientProject project) {
    for (const ClientProjectInfo& info : kClientProjects) {
        if (info.project == project) return info;
    }
    return kClientProjects.back();
}

namespace {

std::string FoldedClient(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == ' ' || c == '.' || c == '_' || c == '-') continue;
        out.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

std::string VersionLabel(std::string_view version) {
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) version.remove_prefix(1);
    return version.empty() ? std::string() : "v" + std::string(version);
}

ClientProject ProjectOfClient(std::string_view client) {
    if (client.empty()) return ClientProject::kUnknown;
    const std::string folded = FoldedClient(client);
    for (const ClientProjectInfo& info : kClientProjects) {
        if (info.client && FoldedClient(info.client) == folded) return info.project;
    }
    return ClientProject::kOther;
}

ClientProject ProjectOfPlayer(std::string_view client, std::string_view version) {
    if (!client.empty()) return ProjectOfClient(client);
    int parts = 1;
    size_t digits = 0;
    for (const char c : version) {
        if (c == '.') {
            if (digits == 0 || ++parts > 3) return ClientProject::kUnknown;
            digits = 0;
        } else if (c >= '0' && c <= '9' && ++digits <= 3) {
            continue;
        } else {
            return ClientProject::kUnknown;
        }
    }
    return parts == 3 && digits > 0 ? ClientProject::kDragon : ClientProject::kUnknown;
}

std::string MemberSystemType(const std::string& client, const std::string& platform, const std::string& version) {
    const ClientProject project = ProjectOfClient(client);
    if (project == ClientProject::kDragon || project == ClientProject::kUnknown) {
        const std::string label = VersionLabel(version);
        return net::system_type_text(platform, label.empty() ? label : label.substr(1));
    }
    return std::string(ClientProjectOf(project).name) + " \xC2\xB7 " + platform;
}

std::vector<OnlinePlayer> ReadOnlinePlayers(const net::Json& rows) {
    std::vector<OnlinePlayer> players;
    for (const net::Json& row : rows.items()) {
        const std::string& shown = row["display_name"].as_string();
        OnlinePlayer player{row["account"].as_string(), shown.empty() ? row["name"].as_string() : shown, row["online"].as_bool(),
                            row["room"].as_u64() != 0, row["platform"].as_string(), row["version"].as_string(),
                            int(row["online_protocol"].as_int()), row["client"].as_string()};
        player.project = ProjectOfPlayer(player.client, player.version);
        player.client_listed = row.has("client") || player.project == ClientProject::kDragon;
        if (player.name.empty()) {
            player.name = net::kDefaultOnlineName;
        }
        players.push_back(std::move(player));
    }
    return players;
}

const char* FriendPresence(const OnlinePlayer& player) {
    return player.in_room ? "Online, in a room" : player.online ? "Online" : "Offline";
}

FriendStatus FriendStatusOf(const OnlinePlayer& player) {
    FriendStatus status{FriendPresence(player)};
    if (!player.online) {
        return status;
    }
    if (player.client_listed && player.project != ClientProject::kUnknown) {
        status.text += std::string(" \xC2\xB7 ") + ClientProjectOf(player.project).name;
    }
    if (!player.platform.empty()) {
        status.text += " \xC2\xB7 " + player.platform;
    }
    if (const std::string version = VersionLabel(player.version); !version.empty()) {
        status.text += " \xC2\xB7 " + version;
    }
    status.incompatible = player.in_room && !net::online_compatible(player.online_protocol);
    return status;
}

std::string FriendRequestText(const OnlinePlayer& sender) {
    return sender.name + " wants to be your friend";
}

void SortLobbyPlayers(std::vector<LobbyPlayer>& players) {
    const auto rank = [](LobbyRelation relation) {
        switch (relation) {
        case LobbyRelation::kIncoming: return 0;
        case LobbyRelation::kPending: return 1;
        case LobbyRelation::kFriend: return 2;
        case LobbyRelation::kNone: break;
        }
        return 3;
    };
    const auto folded = [](std::string text) {
        for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    std::stable_sort(players.begin(), players.end(), [&](const LobbyPlayer& a, const LobbyPlayer& b) {
        return std::tuple(rank(a.relation), folded(a.name), a.player) < std::tuple(rank(b.relation), folded(b.name), b.player);
    });
}

std::vector<LobbyPlayer> ReadLobbyPlayers(const net::Json& rows) {
    std::vector<LobbyPlayer> players;
    for (const net::Json& row : rows.items()) {
        const std::string state = row["state"].as_string();
        LobbyPlayer player{row["player"].as_string(), row["name"].as_string(), row["version"].as_string(),
                           row["platform"].as_string(), row["version_unrecognized"].as_bool(), row.has("platform")};
        player.project = ProjectOfPlayer(row["client"].as_string(), player.version);
        player.client_listed = row.has("client") || player.project == ClientProject::kDragon;
        if (player.player.empty() || player.name.empty()) {
            continue;
        }
        player.relation = state == "friend"     ? LobbyRelation::kFriend
                          : state == "pending"  ? LobbyRelation::kPending
                          : state == "incoming" ? LobbyRelation::kIncoming
                                                : LobbyRelation::kNone;
        players.push_back(std::move(player));
    }
    SortLobbyPlayers(players);
    return players;
}

std::string LobbyVersionLabel(const LobbyPlayer& player) {
    if (std::string version = VersionLabel(player.version); !version.empty()) return version;
    return player.version_unrecognized ? "Unrecognized version" : "Version unknown";
}

std::string LobbyPlatformLabel(const LobbyPlayer& player) {
    if (!player.platform_listed) return {};
    return player.platform.empty() ? "Unknown platform" : player.platform;
}

std::vector<std::string> LobbyClientParts(const LobbyPlayer& player) {
    std::vector<std::string> parts;
    if (player.client_listed && player.project != ClientProject::kUnknown) parts.emplace_back(ClientProjectOf(player.project).name);
    parts.push_back(LobbyVersionLabel(player));
    if (std::string platform = LobbyPlatformLabel(player); !platform.empty()) parts.push_back(std::move(platform));
    return parts;
}

const char* LobbyFilterLabel(LobbyFilter filter) {
    switch (filter) {
    case LobbyFilter::kAll: return "All";
    case LobbyFilter::kDragon: return "Dragon's Crown Pro";
    case LobbyFilter::kOpenCrown: return ClientProjectOf(ClientProject::kOpenCrown).name;
    }
    return "";
}

bool LobbyFilterMatches(LobbyFilter filter, const LobbyPlayer& player) {
    switch (filter) {
    case LobbyFilter::kAll: return true;
    case LobbyFilter::kDragon: return player.project == ClientProject::kDragon;
    case LobbyFilter::kOpenCrown: return player.project == ClientProject::kOpenCrown;
    }
    return false;
}

size_t LobbyFilterCount(LobbyFilter filter, const std::vector<LobbyPlayer>& players) {
    return size_t(std::count_if(players.begin(), players.end(),
                                [filter](const LobbyPlayer& p) { return LobbyFilterMatches(filter, p); }));
}

bool LobbyListsClients(const std::vector<LobbyPlayer>& players) {
    return std::any_of(players.begin(), players.end(), [](const LobbyPlayer& p) {
        return p.project == ClientProject::kDragon || p.project == ClientProject::kOpenCrown;
    });
}

std::string LobbyUpdatedText(int minutes) {
    return minutes < 1 ? "Updated just now" : "Updated " + std::to_string(minutes) + " min ago";
}

LobbyAction LobbyActionOf(LobbyRelation relation) {
    switch (relation) {
    case LobbyRelation::kNone: return {"Send friend request", true, false};
    case LobbyRelation::kPending: return {"Pending", false, false};
    case LobbyRelation::kFriend: return {"Friend", false, false};
    case LobbyRelation::kIncoming: return {"Accept", true, true, true};
    }
    return {};
}

} // namespace dcp
