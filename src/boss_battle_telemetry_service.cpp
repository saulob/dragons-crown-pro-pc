// Share Boss Battle Statistics in the game process: the sender over the lobby (boss_battle_telemetry_sender.h) and the
// game's answers to the telemetry probes. Independent of Online Play: the same identity, a sign-in that is never online.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>

#include "boss_battle_online.h"
#include "boss_battle_telemetry.h"
#include "boss_battle_telemetry_sender.h"
#include "dcp_cheats.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "runtime_cheats.h"
#include "runtime_integrity.h"
#include "utf8.h"

namespace {

using namespace dcp;
using boss_telemetry::Delivery;

int CheatsActive() {
    for (size_t cheat = 0; cheat < cheats::kCheatCount; ++cheat)
        if (runtime_cheat_enabled(int(cheat))) return 1;
    return runtime_cheat_experience_multiplier() != cheats::kExperienceMultiplierOff ||
           runtime_cheat_damage_multiplier() != cheats::kDamageMultiplierOff ||
           runtime_cheat_damage_taken() != cheats::kDamageTakenOff ||
           runtime_cheat_movement_speed() != cheats::kMovementSpeedOff;
}

// Only the cheat hooks see which local seat a player holds; without them a seat beyond Player 1 cannot be told apart.
int SeatHuman(int slot) {
    if (slot == 0) return 1;
    return runtime_cheats_available() ? runtime_cheat_slot_human(slot) : -1;
}

Delivery Send(const std::string& url, const net::Json& hello, const std::vector<net::Json>& events) {
    Delivery out;
    net::LobbySession session;
    net::Json reply;
    if (!session.open(url, hello, &reply, &out.error)) return out;
    if (reply["capabilities"]["boss_telemetry"].as_int() < 1) {
        out.kind = Delivery::Kind::kUnsupported;
        return out;
    }
    net::Json list = net::Json::Array();
    for (const net::Json& event : events) list.push(event);
    net::Json body = net::Json::Object();
    body.set("events", std::move(list));
    std::string code;
    const std::optional<net::Json> answer = session.call("boss.report", std::move(body), &code);
    session.close();
    if (!answer) {
        out.kind = code == "limit" ? Delivery::Kind::kLimited : Delivery::Kind::kFailed;
        out.error = "the lobby answered " + code;
        return out;
    }
    out.kind = Delivery::Kind::kAnswered;
    for (const net::Json& result : (*answer)["results"].items())
        if (result["id"].is_string())
            out.results.push_back({result["id"].as_string(), result["status"].as_string(), result["reason"].as_string()});
    return out;
}

} // namespace

extern "C" void boss_battle_telemetry_service_start(const char* settings_file, const char* user_dir, int share) {
    const std::filesystem::path dir = PathFromUtf8(user_dir && *user_dir ? user_dir : "user");
    const std::filesystem::path file = dir / boss_telemetry::kQueueFile;
    const BossBattleTelemetryProbes probes = {CheatsActive, runtime_integrity_hello_flags, SeatHuman};
    boss_battle_telemetry_set_probes(&probes);
    boss_battle_telemetry_set_online_source(boss_battle_online_telemetry_view);
    std::error_code error;
    if (!share) {
        if (std::filesystem::remove(file, error))
            std::printf("Boss Battle Telemetry: sharing is off; results waiting for delivery were discarded\n");
        boss_telemetry::Install(nullptr);
        return;
    }
    net::OnlineConfig config = ReadOnlineConfig(PathFromUtf8(settings_file ? settings_file : ""));
    net::apply_environment(config);
    const net::Identity identity = net::load_identity(dir);
    if (!identity.ok() || config.lobby.empty()) {
        std::printf("Boss Battle Telemetry: sharing is on but unavailable (%s)\n",
                    identity.ok() ? "no lobby address" : identity.error.c_str());
        boss_telemetry::Install(nullptr);
        return;
    }
    boss_telemetry::Queue queue(file, identity.account);
    const size_t dropped = queue.Load(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::system_clock::now().time_since_epoch()).count()));
    if (dropped) std::printf("Boss Battle Telemetry: %zu stored result(s) dropped (expired, unreadable or another account)\n", dropped);
    queue.Save();
    const net::Json hello = net::hello_body(identity, net::online_name(config.name), net::kOnlineGame, false);
    const std::string url = config.lobby;
    auto sender = std::make_shared<boss_telemetry::Sender>(
        std::move(queue), [url, hello](const std::vector<net::Json>& events) { return Send(url, hello, events); },
        net::port_version(), nullptr);
    std::printf("Boss Battle Telemetry: sharing on, %zu result(s) waiting for delivery\n", sender->pending());
    sender->StartThread();
    // Never released: joining at process exit could wait for a delivery in flight.
    new std::shared_ptr<boss_telemetry::Sender>(sender);
    boss_telemetry::Install(std::move(sender));
}
