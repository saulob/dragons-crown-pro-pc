#include "online_settings.h"

#include <cstdlib>
#include <string>

#include "settings.h"

namespace dcp {

bool IsOnlineSetting(std::string_view key) {
    for (const std::string_view online :
         {kOnlineEnabledKey, kOnlineNameKey, kOnlineUdpPortKey, kOnlineStunKey, kConnectionTestPortKey, kLeaderboardsNoticeKey,
          kLeaderboardParticipationKey}) {
        if (key == online) {
            return true;
        }
    }
    return false;
}

bool IsValidOnlineSetting(std::string_view key, std::string_view value) {
    if (key == kOnlineUdpPortKey || key == kConnectionTestPortKey || key == kLeaderboardsNoticeKey) {
        if (value.empty() || value.size() > 5 || value.find_first_not_of("0123456789") != std::string_view::npos) {
            return false;
        }
        return std::atoi(std::string(value).c_str()) <= 65535;
    }
    if (key == kOnlineNameKey) {
        return value.size() <= 64;
    }
    return true;
}

net::OnlineConfig ReadOnlineConfig(const std::filesystem::path& settings_file) {
    if (settings_file.empty()) {
        return {};
    }
    return OnlineConfigOf(LauncherSettings(settings_file));
}

net::OnlineConfig OnlineConfigOf(const trg::SettingsStore& settings) {
    net::OnlineConfig config;
    config.enabled = settings.GetBool(kOnlineEnabledKey, false);
    config.name = settings.Get(kOnlineNameKey, net::kDefaultOnlineName);
    config.udp_port = static_cast<uint16_t>(std::atoi(settings.Get(kOnlineUdpPortKey, "0").c_str()));
    config.stun = settings.Get(kOnlineStunKey, net::kDefaultStunServers);
    config.lobby_visible = settings.GetBool(kLobbyVisibleKey, false);
    config.leaderboard_participation = settings.GetBool(kLeaderboardParticipationKey, true);
    return config;
}

bool LeaderboardsConfirmed(const trg::SettingsStore& settings) {
    return std::atoi(settings.Get(kLeaderboardsNoticeKey, "0").c_str()) >= kLeaderboardsNoticeVersion;
}

bool LeaderboardsPublishing(const trg::SettingsStore& settings) {
    return LeaderboardsConfirmed(settings) && settings.GetBool(kLeaderboardParticipationKey, true);
}

bool ConfirmLeaderboards(LauncherSettings& settings) {
    const std::string version = std::to_string(kLeaderboardsNoticeVersion);
    settings.Set(kLeaderboardsNoticeKey, version);
    return settings.SaveNow({{kLeaderboardsNoticeKey, version}});
}

bool ConnectionTestNeeded(const trg::SettingsStore& settings, bool online_on, bool testing, uint16_t port) {
    if (!online_on) {
        return false;
    }
    return testing || std::atoi(settings.Get(kConnectionTestPortKey, "0").c_str()) != port;
}

bool RecordConnectionTest(LauncherSettings& settings, uint16_t port) {
    return settings.SaveNow({{kConnectionTestPortKey, std::to_string(port)}});
}

void ForgetConnectionTestWhenOff(trg::SettingsStore& settings, bool online_on) {
    if (!online_on && settings.Get(kConnectionTestPortKey, "0") != "0") {
        settings.Set(kConnectionTestPortKey, "0");
    }
}

} // namespace dcp
