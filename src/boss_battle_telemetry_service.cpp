// Share Boss Battle Statistics and the Leaderboards in the game process: the sender over the lobby
// (boss_battle_telemetry_sender.h) and the game's answers to the telemetry probes. The same identity as Online Play, on a
// sign-in that is never online.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <thread>

#include "boss_battle_online.h"
#include "boss_battle_telemetry.h"
#include "boss_battle_telemetry_sender.h"
#include "character_sync.h"
#include "dcp_cheats.h"
#include "dcp_party.h"
#include "net/identity.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "online_settings.h"
#include "runtime_cheats.h"
#include "runtime_integrity.h"
#include "runtime_online.h"
#include "trophies/trophy_runtime.h"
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

// The local player is party slot 0 offline and the room's own slot online, as the Discord presence reads it.
int LocalPlayer(int* class_index, int* level) {
    const int slot = runtime_online_active() ? online::room_view().slot : 0;
    const int64_t now = party::NowMs();
    const party::UnitTable& units = party::SharedUnits();
    const std::optional<uint8_t> klass = units.ClassAt(slot, now);
    if (!klass) return 0;
    *class_index = *klass;
    *level = units.LevelAt(slot, now).value_or(0);
    return 1;
}

std::weak_ptr<boss_telemetry::Sender> g_trophy_sender;

void OnTrophyEarned(const char* np, int32_t id, int32_t grade) {
    const std::shared_ptr<boss_telemetry::Sender> sender = g_trophy_sender.lock();
    if (!sender || !np) return;
    const unsigned flags = CheatsActive() ? BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE : 0;
    sender->Publish(boss_telemetry::TrophyJson(boss_telemetry::NewEventId(), np, id, grade, runtime_integrity_hello_flags(), flags,
                                               sender->version()));
    std::printf("Boss Battle Telemetry: trophy %d queued for the Leaderboards\n", id);
}

// The characters and Gold Held of the saves, sent while the game runs (also with the launcher hidden): every minute the
// save files are checked, read once they have stayed unchanged for a minute, and sent when the body differs from what
// the lobby last accepted.
void SyncCharactersForever(std::filesystem::path dir, std::string url, net::Json hello, std::string account) {
    std::string seen, done;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        const std::string stamp = character_sync::SavesStamp(dir);
        if (stamp != seen) {
            seen = stamp;
            continue;
        }
        if (stamp == done) continue;
        const character_sync::Snapshot snapshot = character_sync::ReadSnapshot(dir);
        if (!snapshot.complete) continue;
        if (snapshot.characters.empty()) {
            done = stamp;
            continue;
        }
        const net::Json body = character_sync::BodyOf(snapshot);
        const std::string signature = character_sync::Signature(body);
        if (character_sync::ReadSent(dir, account) == signature) {
            done = stamp;
            continue;
        }
        net::LobbySession session;
        net::Json reply;
        std::string error, code;
        if (!session.open(url, hello, &reply, &error)) {
            std::printf("Leaderboards: characters not synced (%s)\n", error.c_str());
            continue;
        }
        const int64_t format = reply["capabilities"]["leaderboards"].as_int();
        const std::optional<net::Json> answer = format >= 4 ? session.call("leaderboards.characters", body, &code) : std::nullopt;
        session.close();
        if (format < 4) {
            std::printf("Leaderboards: characters not synced (lobby %s has leaderboards capability %lld, needs 4)\n", url.c_str(),
                        (long long)format);
            done = stamp;
            continue;
        }
        if (answer) {
            character_sync::WriteSent(dir, account, signature);
            std::printf("Leaderboards: characters synced from the game, %lld character(s)\n", (long long)(*answer)["characters"].as_int());
        } else {
            std::printf("Leaderboards: characters not synced (%s)\n", code.c_str());
        }
        if (answer || code == "bad_request" || code == "not_participating") done = stamp;
    }
}

Delivery Send(const std::string& url, const net::Json& hello, const std::vector<net::Json>& events) {
    Delivery out;
    net::LobbySession session;
    net::Json reply;
    if (!session.open(url, hello, &reply, &out.error)) return out;
    // A lobby without leaderboards would count a leaderboards-only result as a shared statistic: it waits instead.
    const bool leaderboards = reply["capabilities"]["leaderboards"].as_int() >= 1;
    net::Json list = net::Json::Array();
    for (const net::Json& event : events)
        if (leaderboards || event["share"].as_bool()) list.push(event);
    if (reply["capabilities"]["boss_telemetry"].as_int() < 1 || list.items().empty()) {
        session.close();
        out.kind = Delivery::Kind::kUnsupported;
        return out;
    }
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

extern "C" void boss_battle_telemetry_service_start(const char* settings_file, const char* user_dir, int share, int publish) {
    const std::filesystem::path dir = PathFromUtf8(user_dir && *user_dir ? user_dir : "user");
    const std::filesystem::path file = dir / boss_telemetry::kQueueFile;
    const BossBattleTelemetryProbes probes = {CheatsActive, runtime_integrity_hello_flags, SeatHuman, LocalPlayer};
    boss_battle_telemetry_set_probes(&probes);
    boss_battle_telemetry_set_online_source(boss_battle_online_telemetry_view);
    std::error_code error;
    trophy_runtime_set_unlock_listener(nullptr);
    if (!share && !publish) {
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
    const boss_telemetry::Consent consent{share != 0, publish != 0};
    boss_telemetry::Queue queue(file, identity.account);
    const size_t dropped = queue.Load(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::system_clock::now().time_since_epoch()).count()),
                                      consent);
    if (dropped) std::printf("Boss Battle Telemetry: %zu stored result(s) dropped (expired, unreadable or another account)\n", dropped);
    queue.Save();
    const net::Json hello = net::hello_body(identity, net::online_name(config.name), net::kOnlineGame, false);
    const std::string url = config.lobby;
    auto sender = std::make_shared<boss_telemetry::Sender>(
        std::move(queue), [url, hello](const std::vector<net::Json>& events) { return Send(url, hello, events); },
        net::port_version(), nullptr, consent);
    std::printf("Boss Battle Telemetry: statistics %s, leaderboards %s, %zu result(s) waiting for delivery\n",
                share ? "on" : "off", publish ? "on" : "off", sender->pending());
    sender->StartThread();
    if (publish) {
        char np[16];
        int32_t trophies = 0;
        if (trophy_runtime_set_info(np, sizeof(np), &trophies)) {
            sender->Publish(boss_telemetry::TrophySetJson(boss_telemetry::NewEventId(), np, trophies,
                                                         runtime_integrity_hello_flags(), sender->version()));
            g_trophy_sender = sender;
            trophy_runtime_set_unlock_listener(OnTrophyEarned);
        }
        std::thread(SyncCharactersForever, dir, url, hello, std::to_string(identity.account)).detach();
    }
    // Never released: joining at process exit could wait for a delivery in flight.
    new std::shared_ptr<boss_telemetry::Sender>(sender);
    boss_telemetry::Install(std::move(sender));
}
