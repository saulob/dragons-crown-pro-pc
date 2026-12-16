// Focused tests of the online layer (src/net): JSON, hashes, identity, settings, STUN, lobby URLs and the peer
// transport over loopback (including a lossy relay). With DCP_TEST_LOBBY=ws://127.0.0.1:<port>/ set to a running
// development lobby (server/lobby/local/server.js) the lobby link and two-player room flow are exercised too.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "net/addr.h"
#include "net/connection_test.h"
#include "net/crypto.h"
#include "net/identity.h"
#include "net/json.h"
#include "net/lobby_link.h"
#include "net/online_config.h"
#include "net/online_version.h"
#include "net/peer_socket.h"
#include "net/relay_ends.h"
#include "net/relay_frame.h"
#include "net/session_watch.h"
#include "net/stun.h"
#include "early_story_online.h"
#include "fake_stun.h"
#include "transport_sim.h"
#include "net/websocket.h"

namespace fs = std::filesystem;
using namespace dcp::net;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

bool WaitFor(const std::function<bool()>& done, int timeout_ms) {
    const uint64_t deadline = now_ms() + uint64_t(timeout_ms);
    while (now_ms() < deadline) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return done();
}

void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// `dcp-net-tests <group>...` runs those groups alone (the transport simulator needs no sockets).
std::vector<std::string> g_only;

void Group(const char* name, const std::function<void()>& run) {
    if (!g_only.empty() && std::find(g_only.begin(), g_only.end(), name) == g_only.end()) return;
    const int before = g_failures;
    run();
    std::printf("GROUP|%s|%s\n", name, g_failures == before ? "PASS" : "FAIL");
    std::fflush(stdout);
}

std::string ReadSource(const char* relative) {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / relative, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void TestJson() {
    auto parsed = Json::parse(R"({"op":"hello","seq":7,"big":"18446744073709551615","neg":-5,"f":1.5,"ok":true,
        "list":[1,"two",null,{"x":[]}],"esc":"a\"b\\c\n\u00e9\ud83d\ude00"})");
    CHECK(parsed && parsed->is_object());
    const Json& j = *parsed;
    CHECK(j["op"].as_string() == "hello" && j["seq"].as_int() == 7);
    CHECK(j["big"].as_u64() == UINT64_MAX && j["neg"].as_int() == -5 && j["neg"].as_u64() == 0);
    CHECK(j["f"].as_int() == 1 && j["ok"].as_bool() && j["missing"].is_null() && j["missing"]["deeper"].is_null());
    CHECK(j["list"].size() == 4 && j["list"].items()[1].as_string() == "two" && j["list"].items()[3]["x"].is_array());
    CHECK(j["esc"].as_string() == "a\"b\\c\n\xc3\xa9\xf0\x9f\x98\x80");
    const auto again = Json::parse(j.dump());
    CHECK(again && again->dump() == j.dump());
    for (const char* bad : {"", "{", "[1,]", "{\"a\":}", "nul", "\"unterminated", "{\"a\" 1}", "01x", "[1] 2", "\"\x01\"",
                            "{\"a\":\"\\q\"}", "1e999"}) {
        CHECK(!Json::parse(bad));
    }
    std::string deep(40, '[');
    deep += std::string(40, ']');
    CHECK(!Json::parse(deep));
    CHECK(Json::parse("[[[1]]]"));
    Json o = Json::Object();
    o.set("b", 1);
    o.set("a", "x\x01");
    o.set("b", 2);
    CHECK(o.dump() == R"({"b":2,"a":"x\u0001"})");
    CHECK(Json("12345678901234567890").as_u64() == 12345678901234567890ull);
    CHECK(Json("123456789012345678901").as_u64() == 0 && Json("12a").as_u64() == 0);

    std::vector<uint8_t> bytes;
    CHECK(hex_decode("00ff10Ab", bytes) && bytes.size() == 4 && bytes[1] == 0xff && bytes[3] == 0xab);
    CHECK(hex_encode(bytes.data(), bytes.size()) == "00ff10ab");
    CHECK(!hex_decode("abc", bytes) && !hex_decode("zz", bytes));
}

void TestCrypto() {
    const Digest abc = sha256("abc", 3);
    CHECK(hex_encode(abc.data(), abc.size()) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string long_text(1000, 'a');
    const Digest longer = sha256(long_text.data(), long_text.size());
    CHECK(hex_encode(longer.data(), longer.size()) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
    // RFC 4231 test case 2.
    const Digest mac = hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28);
    CHECK(hex_encode(mac.data(), mac.size()) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    uint8_t a[16] = {}, b[16] = {};
    CHECK(random_bytes(a, sizeof(a)) && random_bytes(b, sizeof(b)) && std::memcmp(a, b, sizeof(a)) != 0);
}

void TestIdentity(const fs::path& base) {
    const fs::path a = base / "test-client-a", b = base / "test-client-b";
    fs::remove_all(a);
    fs::remove_all(b);
    CHECK(!load_identity(a, false).ok());
    const Identity first = load_identity(a);
    CHECK(first.ok() && first.account != 0 && first.account < (UINT64_C(1) << 63) && first.secret.size() == 64);
    CHECK(fs::exists(a / kIdentityFileName));
    const Identity same = load_identity(a);
    CHECK(same.ok() && same.account == first.account && same.secret == first.secret);
    const Identity other = load_identity(b);
    CHECK(other.ok() && other.account != first.account && other.secret != first.secret);
    std::ofstream(b / kIdentityFileName) << "account=12\nsecret=nothex\n";
    const Identity damaged = load_identity(b);
    CHECK(!damaged.ok() && !damaged.error.empty());
    std::ofstream(b / kIdentityFileName) << "account=12\nsecret=" << std::string(64, 'a') << "\n";
    CHECK(load_identity(b).ok() && load_identity(b).account == 12);

    // Each test instance keeps its own identity file: the script copies only settings and saves, once.
    std::ifstream script(fs::path(DCP_SOURCE_DIR) / "tools" / "online-instance.ps1", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    CHECK(!text.empty() && text.find("online_identity") == std::string::npos);
    CHECK(text.find("\"user\\test-client-$Name\"") != std::string::npos);
    size_t copies = 0;
    for (size_t at = text.find("Copy-Item"); at != std::string::npos; at = text.find("Copy-Item", at + 1)) ++copies;
    CHECK(copies == 2 && text.find("$settings -Destination") != std::string::npos && text.find("$saves -Destination") != std::string::npos);
    CHECK(text.find("if (-not (Test-Path -LiteralPath $user))") != std::string::npos);

    CHECK(online_name("Saulo B.") == "Saulo_B");
    CHECK(online_name("  ") == "Player" && online_name("", "Guest") == "Guest");
    CHECK(online_name("abcdefghijklmnopqrstu") == "abcdefghijklmnop");
    CHECK(online_name("Jo\xc3\xa3o-99") == "Jo_o-99");
}

void TestConfig() {
    const auto servers = stun_servers(" stun.example.org:3479, plain.example.org ,bad:0,:5");
    CHECK(servers.size() == 3);
    CHECK(servers[0].first == "stun.example.org" && servers[0].second == 3479);
    CHECK(servers[1].first == "plain.example.org" && servers[1].second == 3478);
    CHECK(stun_servers("off").empty() && stun_servers("").empty());
    CHECK(stun_servers(kDefaultStunServers).size() == 2);

    OnlineConfig config;
    SetEnv("DCP_ONLINE", "1");
    SetEnv("DCP_LOBBY", "ws://127.0.0.1:8790/");
    SetEnv("DCP_ONLINE_NAME", "ClientB");
    SetEnv("DCP_UDP_PORT", "40002");
    SetEnv("DCP_UPNP", "off");
    apply_environment(config);
    CHECK(config.enabled && config.lobby == "ws://127.0.0.1:8790/" && config.name == "ClientB" && config.udp_port == 40002 &&
          !config.upnp);
    for (const char* name : {"DCP_ONLINE", "DCP_LOBBY", "DCP_ONLINE_NAME", "DCP_UDP_PORT", "DCP_UPNP"}) SetEnv(name, nullptr);
    OnlineConfig untouched;
    apply_environment(untouched);
    CHECK(!untouched.enabled && untouched.lobby == kDefaultLobbyUrl && untouched.upnp && untouched.udp_port == 0);
    CHECK(std::string(kDefaultLobbyUrl) == "wss://dcp-lobby.saulobenigno.workers.dev" && untouched.name == "Player");

    WsUrl url;
    CHECK(parse_ws_url("wss://lobby.example.workers.dev/", url, nullptr) && url.tls && url.port == 443 && url.path == "/");
    CHECK(parse_ws_url("ws://127.0.0.1:8790", url, nullptr) && !url.tls && url.port == 8790 && url.host == "127.0.0.1");
    std::string error;
    CHECK(!parse_ws_url("http://x/", url, &error) && !error.empty());
    CHECK(!parse_ws_url("ws://host:99999/", url, nullptr) && !parse_ws_url("ws:///", url, nullptr));
    CHECK(!parse_ws_url("ws://bad host/", url, nullptr));
    CHECK(parse_ws_url(kDefaultLobbyUrl, url, nullptr) && url.tls && url.port == 443 &&
          url.host == "dcp-lobby.saulobenigno.workers.dev");
}

// The Connection test's verdict: UPnP is one way among others; a usable network shows only what makes it usable, and
// router or NAT details stay in the log unless they are why it is not.
void TestConnectionSummary() {
    using Mark = ConnectionReport::Mark;
    using Router = ConnectionFacts::Router;
    const auto labels = [](const ConnectionReport& r) {
        std::vector<std::string> out;
        for (const auto& line : r.lines) out.push_back(line.label);
        return out;
    };
    const auto mark_of = [](const ConnectionReport& r, const std::string& label) {
        for (const auto& line : r.lines) {
            if (line.label == label) return line.mark;
        }
        return Mark::kNote;
    };
    const auto logged = [](const ConnectionReport& r, const std::string& text) {
        for (const std::string& detail : r.details) {
            if (detail.find(text) != std::string::npos) return true;
        }
        return false;
    };
    ConnectionFacts cone;
    cone.lobby_ok = cone.udp_ok = cone.second_answer = cone.same_mapping = true;
    for (const Router router : {Router::kNone, Router::kMapped, Router::kMappedBehindNat}) {
        ConnectionFacts facts = cone;
        facts.router = router;
        const ConnectionReport ready = summarize_connection(facts);
        CHECK(ready.ready && ready.verdict == "Ready for online play");
        CHECK(labels(ready) == (std::vector<std::string>{"Online service", "Direct connections"}));
        CHECK(mark_of(ready, "Online service") == Mark::kOk && mark_of(ready, "Direct connections") == Mark::kOk);
        for (const auto& line : ready.lines) {
            for (const char* hidden : {"stun", "STUN", "UPnP", "NAT", "router", "Router", "ws://", "wss://", "Cloudflare",
                                       "Worker"}) {
                CHECK(line.text.find(hidden) == std::string::npos && line.label.find(hidden) == std::string::npos);
            }
        }
    }
    ConnectionFacts double_nat = cone;
    double_nat.router = Router::kMappedBehindNat;
    CHECK(logged(summarize_connection(double_nat), "double NAT or carrier-grade NAT"));
    CHECK(logged(summarize_connection(cone), "no UPnP mapping"));

    ConnectionFacts one_server = cone;
    one_server.second_answer = one_server.same_mapping = false;
    CHECK(summarize_connection(one_server).ready && logged(summarize_connection(one_server), "only one STUN server"));
    ConnectionFacts public_pc = cone;
    public_pc.same_mapping = false;
    public_pc.public_address = true;
    CHECK(summarize_connection(public_pc).ready);

    ConnectionFacts symmetric = cone;
    symmetric.same_mapping = false;
    const ConnectionReport limited = summarize_connection(symmetric);
    CHECK(!limited.ready && limited.verdict == "Limited: some players may not be able to connect to you");
    CHECK(mark_of(limited, "Direct connections") == Mark::kProblem && mark_of(limited, "Router configuration") == Mark::kProblem);
    CHECK(logged(limited, "symmetric NAT"));
    symmetric.router = Router::kMapped;
    const ConnectionReport mapped = summarize_connection(symmetric);
    CHECK(mapped.ready && labels(mapped) == (std::vector<std::string>{"Online service", "Direct connections"}));
    symmetric.router = Router::kMappedBehindNat;
    const ConnectionReport behind = summarize_connection(symmetric);
    CHECK(!behind.ready);
    for (const auto& line : behind.lines) {
        if (line.label == "Router configuration") CHECK(line.text.find("Another router is in front") != std::string::npos);
    }

    ConnectionFacts blocked = cone;
    blocked.udp_ok = blocked.second_answer = blocked.same_mapping = false;
    const ConnectionReport no_udp = summarize_connection(blocked);
    CHECK(!no_udp.ready && no_udp.verdict == "Limited: direct connections may be blocked by your network");
    CHECK(mark_of(no_udp, "Direct connections") == Mark::kProblem);

    ConnectionFacts offline = cone;
    offline.lobby_ok = false;
    const ConnectionReport unreachable = summarize_connection(offline);
    CHECK(!unreachable.ready && unreachable.verdict == "Not ready: cannot reach the online service");
    CHECK(mark_of(unreachable, "Online service") == Mark::kProblem);
    ConnectionFacts no_identity = cone;
    no_identity.identity_ok = false;
    CHECK(!summarize_connection(no_identity).ready);

    // The service latency is the sign-in round trip the test already makes, shown on the service line only.
    const auto text_of = [](const ConnectionReport& r, const std::string& label) {
        for (const auto& line : r.lines) {
            if (line.label == label) return line.text;
        }
        return std::string();
    };
    CHECK(text_of(summarize_connection(cone), "Online service") == "Connected.");
    ConnectionFacts timed = cone;
    timed.lobby_latency_ms = 32;
    const ConnectionReport timed_report = summarize_connection(timed);
    CHECK(timed_report.verdict == "Ready for online play");
    CHECK(text_of(timed_report, "Online service") == "Connected \xC2\xB7 32 ms");
    CHECK(text_of(timed_report, "Direct connections") ==
          "UDP endpoint available. Direct peer connectivity will be verified when joining a match");
    for (const auto& line : timed_report.lines) CHECK(line.label.find("Ping") == std::string::npos);
    timed.lobby_ok = false;
    CHECK(text_of(summarize_connection(timed), "Online service") ==
          "Cannot reach the online service. Check your internet connection.");

    // The launcher's test names the port it opened, and one it could not open is the reason, not a free one instead.
    ConnectionFacts on_port = cone;
    on_port.udp_port = 3658;
    const ConnectionReport port_report = summarize_connection(on_port);
    CHECK(port_report.ready &&
          text_of(port_report, "Direct connections") ==
              "UDP endpoint available on UDP port 3658. Direct peer connectivity will be verified when joining a match");
    CHECK(labels(port_report) == (std::vector<std::string>{"Online service", "Direct connections"}));
    CHECK(logged(port_report, "relay: not offered by the online service"));

    // The relay line says the service offers its relay and the UDP port opened; it proves no peer path.
    ConnectionFacts relayed = on_port;
    relayed.udp_ok = relayed.second_answer = relayed.same_mapping = false;
    relayed.relay_ok = true;
    const ConnectionReport relay_report = summarize_connection(relayed);
    CHECK(relay_report.ready && relay_report.verdict == "Ready for online play through the relay");
    CHECK(mark_of(relay_report, "Direct connections") == Mark::kNote && mark_of(relay_report, "Relay fallback") == Mark::kOk);
    CHECK(text_of(relay_report, "Relay fallback") ==
          "Available. A match that cannot connect directly connects through the online service");
    CHECK(logged(relay_report, "relay: advertised by the online service"));
    ConnectionFacts relay_and_direct = cone;
    relay_and_direct.udp_port = 3658;
    relay_and_direct.relay_ok = true;
    const ConnectionReport both = summarize_connection(relay_and_direct);
    CHECK(labels(both) == (std::vector<std::string>{"Online service", "Direct connections", "Relay fallback"}));
    CHECK(mark_of(both, "Direct connections") == Mark::kOk);
    ConnectionFacts relay_port_taken = relayed;
    relay_port_taken.port_open = false;
    const ConnectionReport no_port = summarize_connection(relay_port_taken);
    CHECK(!no_port.ready && text_of(no_port, "Relay fallback").empty() && logged(no_port, "relay: needs the UDP port"));
    ConnectionFacts relay_service_down = relayed;
    relay_service_down.lobby_ok = false;
    CHECK(!summarize_connection(relay_service_down).ready && text_of(summarize_connection(relay_service_down), "Relay fallback").empty());
    on_port.udp_ok = on_port.second_answer = on_port.same_mapping = false;
    CHECK(text_of(summarize_connection(on_port), "Direct connections") ==
          "May be blocked by your network or firewall on UDP port 3658.");
    ConnectionFacts taken = cone;
    taken.udp_port = 3658;
    taken.port_open = false;
    taken.udp_ok = taken.second_answer = taken.same_mapping = false;
    taken.router = Router::kMapped;
    const ConnectionReport taken_report = summarize_connection(taken);
    CHECK(!taken_report.ready && taken_report.verdict == "Limited: the multiplayer UDP port could not be opened");
    CHECK(mark_of(taken_report, "Direct connections") == Mark::kProblem &&
          text_of(taken_report, "Direct connections") ==
              "Cannot open UDP port 3658. Another program may already be using it, or network security may be blocking it.");
    CHECK(labels(taken_report) == (std::vector<std::string>{"Online service", "Direct connections"}));

    // Issue #75: through a proxy or VPN, ready says nothing about the path, and it is no symmetric NAT.
    ConnectionFacts other_path = cone;
    other_path.udp_port = 3658;
    other_path.relay_ok = true;
    other_path.router = Router::kMappedBehindNat;
    other_path.other_path = true;
    const ConnectionReport other_report = summarize_connection(other_path);
    CHECK(other_report.ready && other_report.verdict == "Ready for online play; direct depends on your network");
    CHECK(mark_of(other_report, "Direct connections") == Mark::kNote && mark_of(other_report, "Relay fallback") == Mark::kOk);
    CHECK(text_of(other_report, "Direct connections").find("different public addresses") != std::string::npos);
    CHECK(!logged(other_report, "symmetric NAT"));
    other_path.endpoint_shared = false;
    const ConnectionReport unshared = summarize_connection(other_path);
    CHECK(unshared.ready && unshared.verdict == "Ready for online play through the relay");
    CHECK(text_of(unshared, "Direct connections").find("Unlikely: ") == 0 && mark_of(unshared, "Direct connections") == Mark::kNote);
    CHECK(labels(unshared) == (std::vector<std::string>{"Online service", "Direct connections", "Relay fallback"}));
    other_path.relay_ok = false;
    const ConnectionReport stuck = summarize_connection(other_path);
    CHECK(!stuck.ready && stuck.verdict == "Limited: some players may not be able to connect to you");
    for (const ConnectionReport* r : {&other_report, &unshared, &stuck}) {
        for (const auto& line : r->lines) CHECK(line.text.size() < 160); // RuntimeOnlineTestLine::text
        CHECK(r->verdict.size() < 60);
    }
    ConnectionFacts symmetric_relay = cone;
    symmetric_relay.same_mapping = false;
    symmetric_relay.relay_ok = true;
    CHECK(summarize_connection(symmetric_relay).verdict == "Ready for online play through the relay");

    OnlineConfig config;
    CHECK(connection_test_port(config) == kGameUdpPort && kGameUdpPort == 3658);
    config.udp_port = 40001;
    CHECK(connection_test_port(config) == 40001);

    const std::string test = ReadSource("src/net/connection_test.cpp");
    size_t opens = 0;
    for (size_t at = test.find("session.open("); at != std::string::npos; at = test.find("session.open(", at + 1)) ++opens;
    CHECK(opens == 1 && test.find("facts.lobby_latency_ms = int64_t(now_ms() - start);") != std::string::npos);
    CHECK(test.find("send_binary") == std::string::npos && test.find("enable_relay") == std::string::npos &&
          test.find("deliver_relay") == std::string::npos);
    CHECK(test.find("facts.relay_ok = capability.usable();") != std::string::npos);
    const std::string page = ReadSource("launcher/online_page.cpp");
    size_t runs = 0;
    for (size_t at = page.find("RunTest("); at != std::string::npos; at = page.find("RunTest(", at + 1)) ++runs;
    CHECK(runs == 2 && page.find("ui.ButtonRow(\"Connection test\"") < page.find("RunTest(ui);"));
    const size_t tick = page.find("void OnlinePage::Tick(");
    CHECK(tick != std::string::npos && page.find("run_connection_test", tick) > page.find("void OnlinePage::RunTest(", tick));
}

// The in-game Ping is the worst smoothed round trip among connected links that measured one.
void TestWorstRtt() {
    const auto view = [](LinkState state, bool sampled, uint32_t rtt) {
        LinkView v;
        v.state = state;
        v.stats.rtt_sampled = sampled;
        v.stats.rtt_ms = rtt;
        return v;
    };
    CHECK(worst_rtt_ms({}) == -1);
    CHECK(worst_rtt_ms({view(LinkState::kConnected, false, 0)}) == -1);
    CHECK(worst_rtt_ms({view(LinkState::kConnected, true, 0)}) == 0); // one PC: under a millisecond
    CHECK(worst_rtt_ms({view(LinkState::kConnected, true, 22), view(LinkState::kConnected, true, 41),
                        view(LinkState::kConnected, true, 30)}) == 41);
    CHECK(worst_rtt_ms({view(LinkState::kConnected, true, 22), view(LinkState::kClosed, true, 90),
                        view(LinkState::kConnecting, true, 70)}) == 22);
    CHECK(worst_rtt_ms({view(LinkState::kClosed, true, 90)}) == -1);

    // The game's Ping reads the P2P links of its Rudp peers, never the lobby.
    const std::string rudp = ReadSource("src/runtime_rudp.cpp");
    const size_t begin = rudp.find("int peer_ping_ms() {");
    const size_t end = rudp.find("\n}\n", begin);
    CHECK(begin != std::string::npos && end != std::string::npos);
    const std::string body = rudp.substr(begin, end - begin);
    CHECK(body.find("g_peer->stats(c.link)") != std::string::npos && body.find("net::worst_rtt_ms(links)") != std::string::npos);
    for (const char* service : {"lobby", "Lobby", "LobbySession", "request(", "connection_test"}) {
        CHECK(body.find(service) == std::string::npos);
    }
    const std::string online = ReadSource("src/runtime_online.cpp");
    CHECK(online.find("return online::g_settings.enabled ? online::peer_ping_ms() : -1;") != std::string::npos);
    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(overlay.find("runtime_online_peer_ping_ms()") != std::string::npos && overlay.find("lobby") == std::string::npos);
}

// The player card's System type: platform and port version (the CMake project VERSION), never a PlayStation; and the
// one online protocol every client advertises in its hello.
void TestOnlineVersion() {
    CHECK(platform_name(true, "", "") == "Windows" && platform_name(true, "Valve", "Jupiter") == "Windows");
    CHECK(platform_name(false, "Valve", "Jupiter") == "Steam Deck" && platform_name(false, "Valve", "Galileo") == "Steam Deck");
    CHECK(platform_name(false, "", "") == "Linux" && platform_name(false, "Valve", "Steam Machine") == "Linux");
    CHECK(platform_name(false, "LENOVO", "Jupiter") == "Linux" && platform_name(false, "valve", "jupiter") == "Linux");
    // The Android package reports the lobby's Android category.
    CHECK(ReadSource("src/net/online_version.cpp").find("static const std::string platform = \"Android\";") !=
          std::string::npos);
#ifdef _WIN32
    CHECK(host_platform() == "Windows");
#else
    CHECK(host_platform() == "Linux" || host_platform() == "Steam Deck");
#endif

    const std::string cmake = ReadSource("CMakeLists.txt");
    const size_t at = cmake.find(" VERSION ", cmake.find("project(dragons_crown_pro_pc"));
    const size_t end = cmake.find_first_of(" )", at + 9);
    const std::string version = at == std::string::npos ? std::string() : cmake.substr(at + 9, end - at - 9);
    CHECK(!version.empty() && port_version() == version);
    // The lobby shows only this form as a version; server/lobby/test/shared_online.test.js feeds it this project's VERSION.
    CHECK(std::regex_match(port_version(), std::regex(R"(\d{1,3}\.\d{1,3}\.\d{1,3})")));
    CHECK(system_type_text("Windows", port_version()) == "Windows \xC2\xB7 v" + version);
    CHECK(system_type_text("Linux", "0.8.0") == "Linux \xC2\xB7 v0.8.0");
    CHECK(system_type_text("Steam Deck", "0.8.0") == "Steam Deck \xC2\xB7 v0.8.0");
    CHECK(system_type_text("Linux", "") == "Linux");
    CHECK(system_type_text(host_platform(), port_version()).find("PlayStation") == std::string::npos);

    CHECK(online_compatible(kOnlineProtocolVersion));
    CHECK(!online_compatible(0) && !online_compatible(kOnlineProtocolVersion + 1) && !online_compatible(-1));

    Identity id;
    id.account = 42;
    id.secret = std::string(64, 'a');
    const Json hello = hello_body(id, "A", "TEST-1.00", true);
    CHECK(hello["online_protocol"].as_int() == kOnlineProtocolVersion && hello["version"].as_string() == port_version() &&
          hello["platform"].as_string() == host_platform() && hello["client"].as_string() == "DCP-PC");
    // Only a player who chose it asks to be listed; the game passes the saved choice on every socket.
    CHECK(!hello.has("lobby") && !hello_body(id, "A", "TEST-1.00", true, true).has("lobby"));
    CHECK(hello_body(id, "A", "TEST-1.00", true, true, true)["lobby"].as_bool());
    CHECK(!hello.has("story_session"));
    CHECK(ReadSource("src/runtime_matching2.cpp").find("s.game, true, true, s.config.lobby_visible)") != std::string::npos);

    // The number lives in net/online_version.h only; the lobby compares, it never names one.
    for (const char* file : {"src/net/online_version.cpp", "src/net/lobby_link.cpp", "src/runtime_matching2.cpp",
                             "src/runtime_online.cpp", "launcher/online_client.cpp"}) {
        const std::string source = ReadSource(file);
        CHECK(source.find("kOnlineProtocolVersion =") == std::string::npos);
        CHECK(source.find('"' + version + '"') == std::string::npos);
    }
    CHECK(ReadSource("src/net/online_version.h").find("inline constexpr int kOnlineProtocolVersion = ") != std::string::npos);
    const std::string lobby = ReadSource("server/lobby/src/lobby.js");
    CHECK(lobby.find("(att.online_protocol ?? 0) === room.online_protocol") != std::string::npos);
    CHECK(lobby.find("online_protocol === 1") == std::string::npos && lobby.find("ONLINE_PROTOCOL") == std::string::npos);
}

void TestAddresses() {
    CHECK(parse_ip("192.168.1.20") == 0xc0a80114 && parse_ip("1.2.3") == 0 && parse_ip("256.0.0.1") == 0);
    CHECK(ip_text(0x7f000001) == "127.0.0.1" && endpoint_text({0x0a000001, 3658}) == "10.0.0.1:3658");
    CHECK(classify(parse_ip("127.0.0.1")) == AddressKind::kLoopback && classify(parse_ip("10.1.2.3")) == AddressKind::kPrivate);
    CHECK(classify(parse_ip("100.64.0.13")) == AddressKind::kCarrierNat && classify(parse_ip("203.0.113.9")) == AddressKind::kPublic);
    CHECK(is_lan(parse_ip("169.254.0.1")) && !is_lan(parse_ip("8.8.8.8")));
}

void TestAddressText() {
    struct Case {
        const char* text;
        AddressKind kind;
        bool lan;
    };
    const Case cases[] = {
        {"127.0.0.1", AddressKind::kLoopback, true},
        {"10.1.2.3", AddressKind::kPrivate, true},
        {"172.16.0.1", AddressKind::kPrivate, true},
        {"192.168.1.20", AddressKind::kPrivate, true},
        {"169.254.0.1", AddressKind::kLinkLocal, true},
        {"203.0.113.9", AddressKind::kPublic, false},
        {"100.64.0.13", AddressKind::kCarrierNat, false},
        {"::1", AddressKind::kLoopback, true},
        {"fe80::1", AddressKind::kLinkLocal, true},
        {"febf::1", AddressKind::kLinkLocal, true},
        {"fe80::1%eth0", AddressKind::kLinkLocal, true},
        {"fc00::1", AddressKind::kUniqueLocal, true},
        {"fd12:3456::1", AddressKind::kUniqueLocal, true},
        {"2001:db8:3f01:600:f582:ba04:1749:7051", AddressKind::kPublic, false},
        {"2606:4700::1", AddressKind::kPublic, false},
        {"::ffff:192.168.1.20", AddressKind::kPrivate, true},
        {"::ffff:203.0.113.9", AddressKind::kPublic, false},
        {"ff02::1", AddressKind::kReserved, false},
        {"fec0::1", AddressKind::kReserved, false},
        {"::", AddressKind::kInvalid, false},
        {"0.0.0.0", AddressKind::kInvalid, false},
        {"", AddressKind::kInvalid, false},
        {"not an address", AddressKind::kInvalid, false},
        {"2001:db8::1::2", AddressKind::kInvalid, false},
    };
    for (const Case& c : cases) {
        CHECK(classify_text(c.text) == c.kind);
        CHECK(is_lan(classify_text(c.text)) == c.lan);
    }
    for (const char* ip : {"127.0.0.1", "10.1.2.3", "169.254.0.1", "203.0.113.9"}) {
        CHECK(is_lan(parse_ip(ip)) == is_lan(classify_text(ip)));
    }
}

void TestEndpointChoice() {
    CHECK(PeerSocket::Options{}.bind_ip == 0 && OnlineConfig{}.bind_ip == 0);
    CHECK(ReadSource("src/net/online_config.cpp").find("bind_ip") == std::string::npos);
    const uint16_t local = 3658;
    const Endpoint none;
    const Endpoint stun_public{parse_ip("198.51.100.25"), 41000};
    const Endpoint upnp_public{parse_ip("198.51.100.25"), 42000};
    const char* seen_v4 = "203.0.113.9";
    const char* seen_v6 = "2001:db8:3f01:600:f582:ba04:1749:7051";
    const uint32_t seen = parse_ip(seen_v4);
    const auto facts = [&](const char* observed, bool takes, const Endpoint& mapped, StunState state = StunState::kDone,
                           const Endpoint& upnp = {}, NatMapping mapping = NatMapping::kSame) {
        EndpointFacts f;
        f.lobby_ip = parse_ip(observed);
        f.lobby_on_lan = is_lan(classify_text(observed));
        f.lobby_takes_endpoint = takes;
        f.local_port = local;
        f.stun = {state, mapped, state == StunState::kDone ? mapping : NatMapping::kUnknown};
        f.upnp = upnp;
        return f;
    };
    const EndpointChoice relay{EndpointSource::kRelayFallback, {0, local}};
    const EndpointChoice lobby_v4{EndpointSource::kLobby, {seen, local}};

    for (const bool takes : {false, true}) {
        // Lobby and STUN on the same public IPv4.
        const Endpoint same{seen, 41000}, upnp_same{seen, 42000};
        CHECK((choose_endpoint(facts(seen_v4, takes, same)) == EndpointChoice{EndpointSource::kStun, same}));
        CHECK((choose_endpoint(facts(seen_v4, takes, same, StunState::kDone, upnp_same)) == EndpointChoice{EndpointSource::kUpnp, upnp_same}));
        CHECK((choose_endpoint(facts(seen_v4, takes, same, StunState::kDone, same)) == EndpointChoice{EndpointSource::kUpnp, same}));
        CHECK((endpoint_report(choose_endpoint(facts(seen_v4, takes, same)), facts(seen_v4, takes, same)) == EndpointReport{41000, 0, {}}));
        CHECK(choose_endpoint(facts(seen_v4, takes, none, StunState::kFailed)) == lobby_v4);
        CHECK(choose_endpoint(facts(seen_v4, takes, none, StunState::kRunning)) == lobby_v4);
        CHECK((choose_endpoint(facts(seen_v4, takes, none, StunState::kFailed, upnp_same)) == EndpointChoice{EndpointSource::kUpnp, upnp_same}));
        // Double NAT and carrier-grade NAT: the router's own address is no endpoint.
        for (const char* inner : {"192.168.1.1", "100.64.0.13"}) {
            CHECK((choose_endpoint(facts(seen_v4, takes, same, StunState::kDone, {parse_ip(inner), 3658})) == EndpointChoice{EndpointSource::kStun, same}));
            CHECK(choose_endpoint(facts(seen_v4, takes, none, StunState::kFailed, {parse_ip(inner), 3658})) == lobby_v4);
            CHECK(choose_endpoint(facts(seen_v6, takes, none, StunState::kFailed, {parse_ip(inner), 3658})) == relay);
        }
        // A lobby on the LAN or a virtual LAN.
        for (const char* lan : {"192.168.1.20", "10.1.2.3", "169.254.0.1", "127.0.0.1", "172.19.163.2"}) {
            const EndpointFacts f = facts(lan, takes, stun_public, StunState::kDone, upnp_public);
            CHECK((choose_endpoint(f) == EndpointChoice{EndpointSource::kLan, {parse_ip(lan), local}}));
            CHECK((endpoint_report(choose_endpoint(f), f) == EndpointReport{local, 0, {}}));
            CHECK(!paths_differ(f));
        }
        for (const char* lan : {"fd12:3456::1", "fe80::1", "::1"}) {
            CHECK((choose_endpoint(facts(lan, takes, stun_public)) == EndpointChoice{EndpointSource::kLan, {0, local}}));
        }
        // IPv6 to the lobby.
        const EndpointFacts v6 = facts(seen_v6, takes, stun_public);
        CHECK((choose_endpoint(v6) == EndpointChoice{EndpointSource::kStun, stun_public}));
        CHECK((endpoint_report(choose_endpoint(v6), v6) ==
               (takes ? EndpointReport{local, 0, stun_public} : EndpointReport{41000, stun_public.ip, {}})));
        CHECK((choose_endpoint(facts(seen_v6, takes, stun_public, StunState::kDone, upnp_public)) == EndpointChoice{EndpointSource::kUpnp, upnp_public}));
        CHECK((choose_endpoint(facts(seen_v6, takes, none, StunState::kFailed, upnp_public)) == EndpointChoice{EndpointSource::kUpnp, upnp_public}));
        const Endpoint upnp_elsewhere{parse_ip("192.0.2.77"), 42000};
        CHECK((choose_endpoint(facts(seen_v6, takes, stun_public, StunState::kDone, upnp_elsewhere)) == EndpointChoice{EndpointSource::kStun, stun_public}));
        CHECK(choose_endpoint(facts(seen_v6, takes, none, StunState::kFailed)) == relay);
        CHECK(choose_endpoint(facts(seen_v6, takes, none, StunState::kRunning)) == relay);
        CHECK(choose_endpoint(facts(seen_v6, takes, {parse_ip("192.168.1.20"), 41000})) == relay);
        CHECK(choose_endpoint(facts(seen_v6, takes, {parse_ip("100.64.0.13"), 41000})) == relay);
        CHECK((endpoint_report(relay, v6) == EndpointReport{local, 0, {}}));
        CHECK(choose_endpoint(facts("", takes, stun_public)).source == EndpointSource::kStun);
        CHECK(choose_endpoint(facts("", takes, none, StunState::kFailed)) == relay);
        // A STUN result that arrives after the fallback report changes what must be reported, though not the port.
        const EndpointFacts late = facts(seen_v6, takes, {stun_public.ip, local});
        CHECK(endpoint_report(choose_endpoint(late), late) != endpoint_report(relay, late));
    }

    // Issue #75: the lobby connection goes through a proxy, UDP does not.
    const Endpoint udp_exit{parse_ip("198.51.100.11"), 59547};
    for (const char* proxy : {"203.0.113.12", "203.0.113.11", "198.51.100.21", "198.51.100.14"}) {
        const Endpoint hybrid{parse_ip(proxy), udp_exit.port};
        for (const NatMapping mapping : {NatMapping::kUnknown, NatMapping::kOneServer, NatMapping::kSame, NatMapping::kPerDestination}) {
            const EndpointFacts current = facts(proxy, true, udp_exit, StunState::kDone, {}, mapping);
            CHECK(paths_differ(current));
            CHECK((choose_endpoint(current) == EndpointChoice{EndpointSource::kStun, udp_exit}));
            CHECK((endpoint_report(choose_endpoint(current), current) == EndpointReport{local, 0, udp_exit}));
            // A lobby that cannot share it gets a port that belongs to the address it observes.
            const EndpointFacts old = facts(proxy, false, udp_exit, StunState::kDone, {}, mapping);
            CHECK((choose_endpoint(old) == EndpointChoice{EndpointSource::kLobby, {hybrid.ip, local}}));
            CHECK((endpoint_report(choose_endpoint(old), old) == EndpointReport{local, 0, {}}));
            CHECK(choose_endpoint(current).at != hybrid && choose_endpoint(old).at != hybrid);
        }
    }

    // Whatever is known, the choice is one source's endpoint and the report pairs its port with that source's address.
    const uint32_t ips[] = {0, parse_ip("203.0.113.12"), parse_ip("198.51.100.11"), parse_ip("192.0.2.77")};
    for (const bool takes : {false, true}) {
        for (const uint32_t lobby : ips) {
            for (const uint32_t stun : ips) {
                for (const uint32_t router : ips) {
                    for (const NatMapping mapping : {NatMapping::kOneServer, NatMapping::kSame, NatMapping::kPerDestination}) {
                        EndpointFacts f;
                        f.lobby_ip = lobby;
                        f.lobby_takes_endpoint = takes;
                        f.local_port = local;
                        f.stun = {stun ? StunState::kDone : StunState::kFailed, {stun, uint16_t(stun ? 59547 : 0)}, mapping};
                        f.upnp = {router, uint16_t(router ? 42000 : 0)};
                        const EndpointChoice c = choose_endpoint(f);
                        CHECK(c.at == f.stun.mapped || c.at == f.upnp || c.at == (Endpoint{lobby, local}));
                        const EndpointReport r = endpoint_report(c, f);
                        const Endpoint dialed = r.endpoint.valid() ? r.endpoint : Endpoint{r.public_ip ? r.public_ip : lobby, r.port};
                        CHECK(dialed == c.at);
                        const Endpoint refused{lobby, r.port}; // what an older or refusing lobby tells peers
                        CHECK(r.public_ip || refused == (Endpoint{lobby, local}) || refused == f.stun.mapped || refused == f.upnp);
                        CHECK(!r.public_ip || (!lobby && !takes));
                        CHECK(!r.endpoint.valid() || takes);
                    }
                }
            }
        }
    }

    // The report waits for STUN and the router, but not for the router once a confirmed endpoint on another path is known.
    const auto settled = [&](bool takes, const char* observed, StunState state, NatMapping mapping, bool upnp_working) {
        return endpoint_settled(facts(observed, takes, udp_exit, state, {}, mapping), upnp_working);
    };
    for (const bool takes : {false, true}) {
        CHECK(settled(takes, "203.0.113.12", StunState::kDone, NatMapping::kSame, false));
        CHECK(!settled(takes, "203.0.113.12", StunState::kRunning, NatMapping::kUnknown, false));
        CHECK(settled(takes, "203.0.113.12", StunState::kFailed, NatMapping::kUnknown, false));
        CHECK(settled(takes, "203.0.113.12", StunState::kDone, NatMapping::kSame, true) == takes);
        CHECK(!settled(takes, "203.0.113.12", StunState::kDone, NatMapping::kOneServer, true));
        CHECK(!settled(takes, "203.0.113.12", StunState::kDone, NatMapping::kPerDestination, true));
        CHECK(!settled(takes, "198.51.100.11", StunState::kDone, NatMapping::kSame, true));
        CHECK(!settled(takes, seen_v6, StunState::kDone, NatMapping::kSame, true));
        CHECK(settled(takes, "172.19.163.2", StunState::kRunning, NatMapping::kUnknown, true));
    }

    // STUN and UPnP on different public addresses: STUN measured the game's own socket, unless it is not one mapping.
    const Endpoint router{parse_ip("203.0.113.9"), 42000};
    CHECK((choose_endpoint(facts(seen_v4, true, stun_public, StunState::kDone, router)) == EndpointChoice{EndpointSource::kStun, stun_public}));
    CHECK((choose_endpoint(facts(seen_v4, true, stun_public, StunState::kDone, router, NatMapping::kPerDestination)) == EndpointChoice{EndpointSource::kUpnp, router}));
    CHECK((choose_endpoint(facts(seen_v4, false, stun_public, StunState::kDone, router)) == EndpointChoice{EndpointSource::kUpnp, router}));
    CHECK((choose_endpoint(facts("203.0.113.12", true, none, StunState::kFailed, router)) == EndpointChoice{EndpointSource::kUpnp, router}));
    // Symmetric NAT without a router mapping: direct is still worth trying, the relay covers the rest.
    CHECK((choose_endpoint(facts(seen_v4, true, stun_public, StunState::kDone, {}, NatMapping::kPerDestination)) == EndpointChoice{EndpointSource::kStun, stun_public}));

    // The relay-only path of issue #49 is taken only when no public IPv4 was found; members behind one address keep apart.
    const uint16_t member = 0x20;
    CHECK(signaling_endpoint(stun_public, member) == stun_public);
    CHECK(signaling_endpoint(relay.at, member) == relay_endpoint(member));
    CHECK(signaling_endpoint(stun_public, member, true) == relay_endpoint(member));

    CHECK(endpoint_choice_text({EndpointSource::kStun, stun_public}, true) == "reporting public STUN endpoint 198.51.100.25:41000");
    CHECK(endpoint_choice_text({EndpointSource::kUpnp, upnp_public}, true) == "reporting public UPnP endpoint 198.51.100.25:42000");
    CHECK(endpoint_choice_text(lobby_v4, true) == "reporting lobby-observed address with the local port 203.0.113.9:3658");
    CHECK(endpoint_choice_text({EndpointSource::kLan, {parse_ip("192.168.1.20"), local}}, true) == "reporting LAN endpoint 192.168.1.20:3658");
    CHECK(endpoint_choice_text({EndpointSource::kLan, {0, local}}, true) == "reporting LAN endpoint on port 3658");
    CHECK(endpoint_choice_text(relay, true) == "public endpoint unavailable, relay fallback");
    CHECK(endpoint_choice_text(relay, false) == "public endpoint unavailable, relay not offered");
    CHECK(endpoint_facts_text(facts("203.0.113.12", true, udp_exit), "203.0.113.12") ==
          "lobby observes 203.0.113.12; STUN 198.51.100.11:59547 (two servers agree); UPnP none; the lobby connection and UDP use "
          "different public addresses");
    CHECK(endpoint_facts_text(facts("203.0.113.12", false, udp_exit, StunState::kDone, {parse_ip("192.168.1.1"), 3658}, NatMapping::kOneServer),
                              "203.0.113.12") ==
          "lobby observes 203.0.113.12; STUN 198.51.100.11:59547 (one server only); UPnP 192.168.1.1:3658; the lobby connection and "
          "UDP use different public addresses, and this lobby can only share the one it observes");
    CHECK(endpoint_facts_text(facts(seen_v6, true, none, StunState::kFailed), seen_v6) ==
          std::string("lobby observes ") + seen_v6 + "; STUN no answer; UPnP none");

    CHECK(lobby_endpoint_text("", "2001:db8::1") == "2001:db8::1" && lobby_endpoint_text("", "203.0.113.9") == "203.0.113.9");
    CHECK(lobby_endpoint_text("198.51.100.25", "2001:db8::1") == "observed 2001:db8::1, public 198.51.100.25");

    Json hello = Json::Object();
    CHECK(!udp_endpoint_capability(hello));
    Json capabilities = Json::Object();
    capabilities.set("relay_supported", true);
    hello.set("capabilities", capabilities);
    CHECK(!udp_endpoint_capability(hello));
    capabilities.set("udp_endpoint", true);
    hello.set("capabilities", capabilities);
    CHECK(udp_endpoint_capability(hello));
}

// The game's socket asks one STUN server for its endpoint, another to confirm it, and the first again to keep it.
void TestStunMapping() {
    const Endpoint exit{parse_ip("198.51.100.11"), 59547}, other{parse_ip("198.51.100.11"), 59548};
    const auto open = [](const std::vector<uint16_t>& ports, int refresh_ms = 60000) {
        PeerSocket::Options options;
        options.bind_ip = parse_ip("127.0.0.1");
        options.stun_refresh_ms = refresh_ms;
        for (const uint16_t port : ports) options.stun_servers.emplace_back("127.0.0.1", port);
        std::string error;
        return PeerSocket::open(options, &error);
    };
    const auto mapped_as = [](PeerSocket& s, NatMapping mapping) {
        return WaitFor([&] { return s.stun().mapping == mapping; }, 8000);
    };
    FakeStun first(exit), agrees(exit), disagrees(other), silent(exit, 60000);
    {
        const auto s = open({first.port(), agrees.port()});
        CHECK(s && mapped_as(*s, NatMapping::kSame) && s->stun().mapped == exit && s->stun().state == StunState::kDone);
    }
    {
        const auto s = open({first.port(), disagrees.port()});
        CHECK(s && mapped_as(*s, NatMapping::kPerDestination) && s->stun().mapped == exit);
    }
    for (const std::vector<uint16_t>& ports : {std::vector<uint16_t>{first.port()}, {first.port(), first.port()}}) {
        const auto s = open(ports);
        CHECK(s && mapped_as(*s, NatMapping::kOneServer) && s->stun().mapped == exit);
    }
    {
        // The endpoint is known before the confirmation, and a silent second server leaves it unconfirmed.
        const auto s = open({first.port(), silent.port()});
        CHECK(s && WaitFor([&] { return s->stun().state == StunState::kDone; }, 1000) && s->stun().mapping == NatMapping::kUnknown);
        CHECK(mapped_as(*s, NatMapping::kOneServer) && s->stun().mapped == exit);
    }
    {
        const auto s = open({silent.port(), first.port()});
        CHECK(s && mapped_as(*s, NatMapping::kOneServer) && s->stun().mapped == exit);
    }
    {
        FakeStun late(exit, 1200);
        const auto s = open({late.port(), agrees.port()});
        CHECK(s && s->stun().state == StunState::kRunning);
        CHECK(mapped_as(*s, NatMapping::kSame) && s->stun().mapped == exit);
    }
    {
        FakeStun moving(exit);
        const auto s = open({moving.port()}, 100);
        CHECK(s && mapped_as(*s, NatMapping::kOneServer));
        moving.set_mapped(other);
        CHECK(WaitFor([&] { return s->stun().mapped == other; }, 3000) && s->stun().state == StunState::kDone);
    }
    {
        PeerSocket::Options options;
        options.bind_ip = parse_ip("127.0.0.1");
        std::string error;
        const auto s = PeerSocket::open(options, &error);
        CHECK(s && s->stun().state == StunState::kIdle && s->stun().mapping == NatMapping::kUnknown);
    }
}

// Members that share one address stay separate: the game gets the relay's endpoint of each.
void TestSharedAddressKeepsPeersApart() {
    PeerSocket::Options options;
    options.bind_ip = parse_ip("127.0.0.1");
    std::string error;
    const auto s = PeerSocket::open(options, &error);
    CHECK(s);
    if (!s) return;
    const Endpoint proxy{parse_ip("203.0.113.12"), 3658};
    s->set_peer(7, {proxy}, 0x20);
    s->set_peer(8, {proxy}, 0x30);
    CHECK(s->peer_at(signaling_endpoint(proxy, 0x20, true)) == 7 && s->peer_at(signaling_endpoint(proxy, 0x30, true)) == 8);
}

void TestStun() {
    stun::TransactionId id{};
    for (size_t i = 0; i < id.size(); ++i) id[i] = uint8_t(i + 1);
    uint8_t request[stun::kRequestSize];
    stun::make_request(id, request);
    CHECK(request[0] == 0 && request[1] == 1 && stun::looks_like_stun(request, sizeof(request)));
    // A Binding success with XOR-MAPPED-ADDRESS 192.0.2.1:32853 (RFC 5769 section 2.2's address).
    uint8_t response[32] = {0x01, 0x01, 0x00, 0x0c, 0x21, 0x12, 0xa4, 0x42};
    std::memcpy(response + 8, id.data(), id.size());
    const uint8_t attr[] = {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xa1, 0x47, 0xe1, 0x12, 0xa6, 0x43};
    std::memcpy(response + 20, attr, sizeof(attr));
    Endpoint mapped;
    CHECK(stun::parse_response(response, sizeof(response), id, mapped) && mapped.ip == parse_ip("192.0.2.1") && mapped.port == 32853);
    stun::TransactionId other = id;
    other[0] ^= 1;
    CHECK(!stun::parse_response(response, sizeof(response), other, mapped));
    CHECK(!stun::parse_response(response, 24, id, mapped));
    uint8_t garbage[32] = {'D', 'N', 1, 3};
    CHECK(!stun::looks_like_stun(garbage, sizeof(garbage)));
}

uint16_t FreeUdpPort() {
    const socket_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const sockaddr_in any = to_sockaddr({0, 0});
    bind(s, reinterpret_cast<const sockaddr*>(&any), sizeof(any));
    sockaddr_in bound{};
    socklen_t length = sizeof(bound);
    getsockname(s, reinterpret_cast<sockaddr*>(&bound), &length);
    close_socket(s);
    return ntohs(bound.sin_port);
}

// The launcher's Connection test binds the requested port, asks STUN from that same socket and releases it; a taken
// port is reported, never replaced. No lobby (no identity) and no UPnP: nothing leaves this PC.
void TestConnectionTestSocket() {
    const auto has = [](const ConnectionReport& r, const std::string& text) {
        for (const std::string& detail : r.details) {
            if (detail.find(text) != std::string::npos) return true;
        }
        for (const auto& line : r.lines) {
            if (line.text.find(text) != std::string::npos) return true;
        }
        return false;
    };
    FakeStun stun;
    OnlineConfig config;
    config.upnp = false;
    config.stun = "127.0.0.1:" + std::to_string(stun.port());
    const uint16_t port = FreeUdpPort();
    const std::string port_text = std::to_string(port);

    const ConnectionReport report = run_connection_test(config, Identity{}, "Player", "game", port);
    CHECK(stun.last_source() == port);
    CHECK(has(report, "UDP port " + port_text + " opened"));
    CHECK(has(report, "STUN 127.0.0.1: 127.0.0.1:" + port_text));
    CHECK(has(report, "available on UDP port " + port_text + "."));
    const socket_t again = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const sockaddr_in same = to_sockaddr({0, port});
    CHECK(bind(again, reinterpret_cast<const sockaddr*>(&same), sizeof(same)) == 0); // released before returning

    const ConnectionReport taken = run_connection_test(config, Identity{}, "Player", "game", port);
    close_socket(again);
    CHECK(has(taken, "cannot open UDP port " + port_text));
    CHECK(has(taken, "Cannot open UDP port " + port_text + ". Another program may already be using it"));
    CHECK(has(taken, "UPnP: not tried") && !has(taken, "STUN 127.0.0.1"));
    CHECK(!taken.ready && !taken.verdict.empty());

    // The in-game test (port 0) keeps any free port: the game's own socket holds the game's.
    const ConnectionReport in_game = run_connection_test(config, Identity{}, "Player", "game");
    CHECK(stun.last_source() != 0 && stun.last_source() != port);
    CHECK(has(in_game, "available.") && !has(in_game, "on UDP port"));

    const std::string source = ReadSource("src/net/connection_test.cpp");
    size_t sockets = 0;
    for (size_t at = source.find("socket(AF_INET"); at != std::string::npos; at = source.find("socket(AF_INET", at + 1)) ++sockets;
    CHECK(sockets == 1 && source.find("stun::query(s, ") != std::string::npos);
    CHECK(source.find("upnp::probe(udp_port ? udp_port : kGameUdpPort)") != std::string::npos);
    for (const char* firewall : {"netsh", "advfirewall", "INetFwPolicy", "New-NetFirewallRule", "runas"}) {
        CHECK(source.find(firewall) == std::string::npos);
    }
}

// A UDP relay between two ports that drops a share of the datagrams both ways.
class LossyRelay {
public:
    LossyRelay(uint16_t a, uint16_t b, int drop_percent) : a_(a), b_(b), drop_(drop_percent) {
        s_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        const sockaddr_in local = to_sockaddr({parse_ip("127.0.0.1"), 0});
        bind(s_, reinterpret_cast<const sockaddr*>(&local), sizeof(local));
        sockaddr_in bound{};
        socklen_t length = sizeof(bound);
        getsockname(s_, reinterpret_cast<sockaddr*>(&bound), &length);
        port_ = ntohs(bound.sin_port);
        set_nonblocking(s_);
        thread_ = std::thread([this] { Run(); });
    }
    ~LossyRelay() {
        stop_ = true;
        thread_.join();
        close_socket(s_);
    }
    uint16_t port() const { return port_; }

private:
    void Run() {
        std::mt19937 random(12345);
        uint8_t buffer[2048];
        while (!stop_) {
            sockaddr_in from{};
            socklen_t length = sizeof(from);
            const int n = int(recvfrom(s_, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &length));
            if (n <= 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (int(random() % 100) < drop_) continue;
            const uint16_t source = ntohs(from.sin_port);
            const sockaddr_in to = to_sockaddr({parse_ip("127.0.0.1"), source == a_ ? b_ : a_});
            sendto(s_, reinterpret_cast<const char*>(buffer), n, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        }
    }
    socket_t s_;
    uint16_t a_, b_, port_ = 0;
    int drop_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

std::vector<uint8_t> Pattern(size_t size, uint8_t seed) {
    std::vector<uint8_t> v(size);
    for (size_t i = 0; i < size; ++i) v[i] = uint8_t(seed + i * 31 + (i >> 8));
    return v;
}

// Two players on one PC: both ends start the link, a dead candidate is skipped, whole messages arrive in order.
void TestPeerLink(int drop_percent) {
    PeerSocket::Options options;
    options.connect_timeout_ms = 8000;
    std::string error;
    auto a = PeerSocket::open(options, &error);
    auto b = PeerSocket::open(options, &error);
    CHECK(a && b);
    if (!a || !b) return;
    CHECK(a->port() != b->port());
    std::unique_ptr<LossyRelay> relay;
    uint16_t to_b = b->port(), to_a = a->port();
    if (drop_percent) {
        relay = std::make_unique<LossyRelay>(a->port(), b->port(), drop_percent);
        to_b = to_a = relay->port();
    }
    RoomKey key{};
    key[0] = 42;
    a->set_room(key, 1001);
    b->set_room(key, 2002);
    const uint32_t loopback = parse_ip("127.0.0.1");
    a->set_peer(2002, {{loopback, 1}, {loopback, to_b}});
    b->set_peer(1001, {{loopback, to_a}});
    CHECK(a->peer_at({loopback, to_b}) == 2002 && a->peer_at({loopback, 9}) == 0);
    const int la = a->connect(2002), lb = b->connect(1001);
    CHECK(la > 0 && lb > 0);
    CHECK(WaitFor([&] { return a->state(la) == LinkState::kConnected && b->state(lb) == LinkState::kConnected; }, 8000));
    std::vector<std::vector<uint8_t>> sent;
    for (const size_t size : {size_t(0), size_t(16), size_t(1150), size_t(1151), size_t(40000), size_t(200000)})
        sent.push_back(Pattern(size, uint8_t(size)));
    for (const auto& m : sent) CHECK(a->send(la, m.data(), m.size()));
    const std::vector<uint8_t> reply = Pattern(3000, 7);
    CHECK(b->send(lb, reply.data(), reply.size()));
    std::vector<std::vector<uint8_t>> got;
    CHECK(WaitFor([&] {
        std::vector<uint8_t> m;
        while (b->receive(lb, m)) got.push_back(m);
        return got.size() == sent.size();
    }, 20000));
    CHECK(got == sent);
    std::vector<uint8_t> back;
    CHECK(WaitFor([&] { return a->receive(la, back); }, 5000) && back == reply);
    const std::vector<uint8_t> too_big(PeerSocket::kMaxMessage + 1);
    CHECK(!a->send(la, too_big.data(), too_big.size()));
    if (drop_percent) CHECK(a->stats(la).resends > 0);
    // The acknowledged messages measured the link's round trip; a closed link no longer counts.
    CHECK(a->stats(la).rtt_sampled && a->stats(la).rtt_ms < 2000);
    CHECK(worst_rtt_ms({{a->state(la), a->stats(la)}}) == int(a->stats(la).rtt_ms));
    a->close(la);
    CHECK(WaitFor([&] { return b->state(lb) == LinkState::kClosed; }, 3000));
    CHECK(worst_rtt_ms({{a->state(la), a->stats(la)}, {b->state(lb), b->stats(lb)}}) == -1);
}

void TestPeerRefusesWrongRoom() {
    PeerSocket::Options options;
    options.connect_timeout_ms = 1500;
    std::string error;
    auto a = PeerSocket::open(options, &error);
    auto b = PeerSocket::open(options, &error);
    CHECK(a && b);
    if (!a || !b) return;
    RoomKey key_a{}, key_b{};
    key_b[3] = 1;
    a->set_room(key_a, 1);
    b->set_room(key_b, 2);
    const uint32_t loopback = parse_ip("127.0.0.1");
    a->set_peer(2, {{loopback, b->port()}});
    b->set_peer(1, {{loopback, a->port()}});
    const int la = a->connect(2), lb = b->connect(1);
    CHECK(WaitFor([&] { return a->state(la) == LinkState::kClosed; }, 4000));
    CHECK(b->state(lb) != LinkState::kConnected);
    CHECK(a->connect(99) == -1);
}

// The game's fixed port is taken by the first instance: the second gets another one.
void TestSecondInstancePort() {
    PeerSocket::Options options;
    options.port = 47123;
    std::string error;
    auto first = PeerSocket::open(options, &error);
    auto second = PeerSocket::open(options, &error);
    CHECK(first && second);
    if (first && second) CHECK(first->port() == 47123 && second->port() != 47123 && second->port() != 0);
}

// Requires a development lobby (DCP_TEST_LOBBY): sign-in, a room, a search, a join and the endpoint exchange.
void TestLobby(const fs::path& base) {
    const char* url = std::getenv("DCP_TEST_LOBBY");
    if (!url || !*url) {
        std::printf("lobby tests skipped (set DCP_TEST_LOBBY to a running development lobby)\n");
        return;
    }
    const Identity host_id = load_identity(base / "lobby-a"), guest_id = load_identity(base / "lobby-b");
    LobbyLink::Options options;
    options.url = url;
    options.hello = [&] { return hello_body(host_id, "HostA", "TEST-1.00", true); };
    LobbyLink host(options);
    options.hello = [&] { return hello_body(guest_id, "GuestB", "TEST-1.00", true); };
    LobbyLink guest(options);
    host.start();
    guest.start();
    auto next = [](LobbyLink& link, const std::function<bool(const LobbyMessage&)>& match, LobbyMessage& out) {
        return WaitFor([&] {
            LobbyMessage m;
            while (link.poll(m)) {
                if (match(m)) {
                    out = std::move(m);
                    return true;
                }
            }
            return false;
        }, 5000);
    };
    LobbyMessage m;
    CHECK(next(host, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kUp; }, m));
    CHECK(!m.body["friend_code"].as_string().empty());
    CHECK(next(guest, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kUp; }, m));
    Json udp = Json::Object();
    udp.set("port", 40001);
    const uint32_t udp_seq = host.request("udp", udp);
    CHECK(next(host, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == udp_seq; }, m) && m.code == "ok");
    Json room = Json::Object();
    room.set("world", 1);
    room.set("slots", 4);
    room.set("flags", int64_t(0x86000000u));
    const uint32_t create = host.request("room.create", room);
    CHECK(next(host, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == create; }, m));
    CHECK(m.code == "ok" && m.body["me"].as_int() == 0x10);
    const std::string room_id = m.body["room"]["id"].as_string();
    Json search = Json::Object();
    search.set("world", 1);
    const uint32_t found = guest.request("room.search", search);
    CHECK(next(guest, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == found; }, m));
    CHECK(m.body["total"].as_int() >= 1);
    Json join = Json::Object();
    join.set("room", room_id);
    const uint32_t joined = guest.request("room.join", join);
    CHECK(next(guest, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == joined; }, m));
    CHECK(m.code == "ok" && m.body["me"].as_int() == 0x20 && m.body["room"]["key"].as_string().size() == 32);
    CHECK(next(guest, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kEvent && x.event == "peer"; }, m));
    CHECK(m.body["port"].as_int() == 40001 && m.body["ip"].as_string() == "127.0.0.1");
    CHECK(next(host, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kEvent && x.event == "room.member_joined"; }, m));
    CHECK(m.body["member"]["name"].as_string() == "GuestB");

    LobbySession session;
    Json reply;
    std::string error;
    CHECK(session.open(url, hello_body(host_id, "HostA", "TEST-1.00", false), &reply, &error));
    std::string code;
    CHECK(session.call("friends.list", Json::Object(), &code) && code == "ok");
    CHECK(!session.call("no.such.op", Json::Object(), &code) && code == "bad_request");
    session.close();
    LobbySession refused;
    Identity forged = host_id;
    forged.secret = std::string(64, '0');
    CHECK(!refused.open(url, hello_body(forged, "Mallory", "TEST-1.00", false), nullptr, &error) &&
          error.find("unauthorized") != std::string::npos);
    host.stop();
    guest.stop();
}

// The AppImage's OpenSSL knows only its build prefix: the lobby's certificate is checked against the distribution's
// bundle, Debian's layout first.
void TestSystemCaBundle() {
    const auto only = [](std::vector<std::string> present) {
        return [present](const std::string& path) {
            return std::find(present.begin(), present.end(), path) != present.end();
        };
    };
    CHECK(system_ca_bundle(only({})).empty());
    CHECK(system_ca_bundle(only({"/etc/pki/tls/certs/ca-bundle.crt"})) == "/etc/pki/tls/certs/ca-bundle.crt");
    CHECK(system_ca_bundle(only({"/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/certs/ca-certificates.crt"})) ==
          "/etc/ssl/certs/ca-certificates.crt");
    CHECK(system_ca_bundle(only({"/etc/ssl/ca-bundle.pem"})) == "/etc/ssl/ca-bundle.pem");
    CHECK(system_ca_bundle(only({"/usr/local/ssl/cert.pem"})).empty());
    const std::string posix = ReadSource("src/net/websocket_posix.cpp");
    const size_t defaults = posix.find("SSL_CTX_set_default_verify_paths(context);");
    const size_t bundle = posix.find("SSL_CTX_load_verify_locations(context, bundle.c_str(), nullptr);");
    CHECK(defaults != std::string::npos && bundle != std::string::npos && defaults < bundle &&
          posix.find("SSL_VERIFY_PEER") != std::string::npos && posix.find("SSL_set1_host") != std::string::npos);
    // Android has no bundle: its per-certificate system directory, the updatable Conscrypt one first.
    CHECK(system_ca_directory(only({})).empty());
    CHECK(system_ca_directory(only({"/system/etc/security/cacerts"})) == "/system/etc/security/cacerts");
    CHECK(system_ca_directory(only({"/system/etc/security/cacerts", "/apex/com.android.conscrypt/cacerts"})) ==
          "/apex/com.android.conscrypt/cacerts");
    const size_t directory = posix.find("LoadCaDirectory(context, system_ca_directory(");
    CHECK(directory != std::string::npos && bundle < directory && directory < posix.find("SSL_VERIFY_PEER") &&
          posix.find("SSL_CTX_load_verify_file(context, path.c_str())") != std::string::npos);
}

// Linux runs the same online, build and patch code as Windows: no host guard in it, the same sources in the game on
// both, and tools/build.sh --test runs every focused test tools/test.ps1 runs that is not about a Windows API.
// The relay's frame: a PeerSocket datagram wrapped for the lobby's WebSocket.
void TestRelayFrame() {
    const std::vector<uint8_t> datagram = Pattern(1175, 9);
    const std::vector<uint8_t> bytes = encode_relay_frame(0xdeadbeef, 0x20, 0x01020304, datagram.data(), datagram.size());
    CHECK(bytes.size() == kRelayHeaderBytes + datagram.size() && bytes[0] == 'D' && bytes[1] == 'R');
    RelayFrameError error = RelayFrameError::kBadType;
    const auto frame = decode_relay_frame(bytes.data(), bytes.size(), &error);
    CHECK(frame && error == RelayFrameError::kNone);
    if (frame) CHECK(frame->token == 0xdeadbeef && frame->member == 0x20 && frame->seq == 0x01020304 && frame->payload == datagram);
    CHECK(kRelayMaxPayload >= 12 + 13 + 1150);
    for (const size_t size : {size_t(1), size_t(12), size_t(20), size_t(48), size_t(1175)}) {
        std::vector<uint8_t> dn = Pattern(size, uint8_t(size));
        if (size >= 4) dn[0] = 'D', dn[1] = 'N', dn[2] = 1, dn[3] = 3;
        const auto wrapped = encode_relay_frame(7, 0x10, 99, dn.data(), dn.size());
        const auto unwrapped = decode_relay_frame(wrapped.data(), wrapped.size());
        CHECK(unwrapped && unwrapped->payload == dn && unwrapped->member == 0x10 && unwrapped->seq == 99);
    }

    const auto fails = [&](std::vector<uint8_t> data, RelayFrameError expected) {
        RelayFrameError why = RelayFrameError::kNone;
        return !decode_relay_frame(data.data(), data.size(), &why) && why == expected;
    };
    std::vector<uint8_t> broken = bytes;
    broken[0] = 'S';
    CHECK(fails(broken, RelayFrameError::kBadMagic));
    broken = bytes;
    broken[2] = 2;
    CHECK(fails(broken, RelayFrameError::kBadVersion));
    broken = bytes;
    broken[3] = 2;
    CHECK(fails(broken, RelayFrameError::kBadType));
    CHECK(fails({bytes.begin(), bytes.begin() + 3}, RelayFrameError::kTruncated));
    CHECK(fails({bytes.begin(), bytes.begin() + 10}, RelayFrameError::kTruncated));
    CHECK(fails({bytes.begin(), bytes.end() - 1}, RelayFrameError::kBadLength));
    broken = bytes;
    broken.push_back(0);
    CHECK(fails(broken, RelayFrameError::kBadLength));
    std::vector<uint8_t> big(kRelayMaxPayload + 1, 1);
    CHECK(encode_relay_frame(1, 1, 1, big.data(), big.size()).empty() && encode_relay_frame(1, 1, 1, big.data(), 0).empty());
    big.resize(kRelayMaxPayload);
    CHECK(!encode_relay_frame(1, 1, 1, big.data(), big.size()).empty());
    broken = bytes;
    broken[14] = uint8_t((kRelayMaxPayload + 1) >> 8);
    broken[15] = uint8_t(kRelayMaxPayload + 1);
    CHECK(fails(broken, RelayFrameError::kOversized));
    broken = encode_relay_frame(1, 1, 1, big.data(), 1);
    broken[14] = broken[15] = 0;
    CHECK(fails(broken, RelayFrameError::kBadLength));

    RoomKey key{};
    key[0] = 0x12, key[1] = 0x34, key[2] = 0x56, key[3] = 0x78, key[4] = 0xff;
    CHECK(relay_token(key) == 0x12345678);
    CHECK(relay_capability(*Json::parse(R"({"capabilities":{"relay_supported":true,"relay_max_payload":1200}})")).supported);
    CHECK(relay_capability(*Json::parse(R"({"capabilities":{"relay_supported":true,"relay_max_payload":1200}})")).max_payload == 1200);
    CHECK(!relay_capability(*Json::parse(R"({"account":"1"})")).supported);
    CHECK(story_session_capability(*Json::parse(R"({"capabilities":{"relay_supported":true,"story_session":true}})")));
    CHECK(!story_session_capability(*Json::parse(R"({"capabilities":{"relay_supported":true,"relay_max_payload":1200}})")));
    CHECK(!story_session_capability(*Json::parse(R"({"account":"1"})")));
    CHECK(!relay_capability(*Json::parse(R"({"capabilities":{"relay_supported":false,"relay_max_payload":9}})")).supported);
}

// Stands in for the lobby: forwards each relay frame to the member it names with the sender as source, off the
// sender's thread as the real link does. Faults: frames dropped at random, all of them swallowed, sends refused.
class RelayBroker {
public:
    explicit RelayBroker(uint32_t token) : token_(token), thread_([this] { Run(); }) {}
    ~RelayBroker() {
        {
            std::lock_guard<std::mutex> lock(gate_->mutex);
            gate_->broker = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

    void Add(uint16_t member, PeerSocket* socket) {
        std::lock_guard<std::mutex> lock(mutex_);
        sockets_[member] = socket;
    }
    void SetDropPercent(int percent) {
        std::lock_guard<std::mutex> lock(mutex_);
        drop_percent_ = percent;
    }
    void SetSwallowAll(bool swallow) {
        std::lock_guard<std::mutex> lock(mutex_);
        swallow_ = swallow;
    }
    void SetRefuse(bool refuse) {
        std::lock_guard<std::mutex> lock(mutex_);
        refuse_ = refuse;
    }
    // Sockets outlive the broker in these tests and may still call this while they close.
    PeerSocket::RelaySend From(uint16_t source) {
        return [gate = gate_, source](std::vector<uint8_t>&& frame) {
            std::lock_guard<std::mutex> lock(gate->mutex);
            return gate->broker && gate->broker->Enqueue(source, std::move(frame));
        };
    }
    uint64_t Count(uint16_t from, uint16_t to) {
        std::lock_guard<std::mutex> lock(mutex_);
        return counts_[{from, to}];
    }
    uint64_t Total() {
        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t total = 0;
        for (const auto& [pair, n] : counts_) total += n;
        return total;
    }
    std::vector<std::vector<uint8_t>> Payloads() {
        std::lock_guard<std::mutex> lock(mutex_);
        return payloads_;
    }

private:
    struct Gate {
        explicit Gate(RelayBroker* owner) : broker(owner) {}
        std::mutex mutex;
        RelayBroker* broker;
    };

    bool Enqueue(uint16_t source, std::vector<uint8_t>&& frame) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (refuse_ || pending_.size() >= 512) return false;
        pending_.emplace_back(source, std::move(frame));
        wake_.notify_all();
        return true;
    }

    void Run() {
        std::mt19937 random(4242);
        for (;;) {
            std::pair<uint16_t, std::vector<uint8_t>> item;
            PeerSocket* target = nullptr;
            std::vector<uint8_t> out;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [this] { return stop_ || !pending_.empty(); });
                if (stop_) return;
                item = std::move(pending_.front());
                pending_.pop_front();
                if (swallow_ || int(random() % 100) < drop_percent_) continue;
                const auto frame = decode_relay_frame(item.second.data(), item.second.size());
                const auto it = frame ? sockets_.find(frame->member) : sockets_.end();
                if (!frame || frame->token != token_ || it == sockets_.end()) continue;
                ++counts_[{item.first, frame->member}];
                payloads_.push_back(frame->payload);
                target = it->second;
                out = encode_relay_frame(frame->token, item.first, frame->seq, frame->payload.data(), frame->payload.size());
            }
            target->deliver_relay(out.data(), out.size());
        }
    }

    const uint32_t token_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>(this);
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::pair<uint16_t, std::vector<uint8_t>>> pending_;
    std::map<uint16_t, PeerSocket*> sockets_;
    std::map<std::pair<uint16_t, uint16_t>, uint64_t> counts_;
    std::vector<std::vector<uint8_t>> payloads_;
    int drop_percent_ = 0;
    bool swallow_ = false;
    bool refuse_ = false;
    bool stop_ = false;
    std::thread thread_;
};

// A UDP port that listens and never answers: a direct candidate that is reachable but silent.
class SilentPeer {
public:
    SilentPeer() {
        s_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        set_nonblocking(s_);
        const sockaddr_in local = to_sockaddr({parse_ip("127.0.0.1"), 0});
        bind(s_, reinterpret_cast<const sockaddr*>(&local), sizeof(local));
        sockaddr_in bound{};
        socklen_t length = sizeof(bound);
        getsockname(s_, reinterpret_cast<sockaddr*>(&bound), &length);
        port_ = ntohs(bound.sin_port);
        thread_ = std::thread([this] { Run(); });
    }
    ~SilentPeer() {
        stop_ = true;
        thread_.join();
        close_socket(s_);
    }
    uint16_t port() const { return port_; }
    uint64_t received() const { return received_; }

private:
    void Run() {
        uint8_t buffer[2048];
        while (!stop_) {
            const int n = int(recvfrom(s_, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, nullptr, nullptr));
            if (n > 0) ++received_;
            else std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    socket_t s_;
    uint16_t port_ = 0;
    std::atomic<uint64_t> received_{0};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

constexpr uint16_t kMemberA = 0x10, kMemberB = 0x20, kMemberC = 0x30;
constexpr uint32_t kRoomToken = 0x5a5a1234;

RoomKey TestRoomKey() {
    RoomKey key{};
    key[0] = 0x5a, key[1] = 0x5a, key[2] = 0x12, key[3] = 0x34;
    key[9] = 77;
    return key;
}

struct Peer {
    std::unique_ptr<PeerSocket> socket;
    uint64_t account = 0;
    uint16_t member = 0;

    // A closing socket still sends its CLOSE through the relay; the broker must not be reached after it is gone.
    ~Peer() {
        if (socket) socket->disable_relay();
    }
};

Peer OpenPeer(uint64_t account, uint16_t member, int connect_timeout_ms = 8000) {
    PeerSocket::Options options;
    options.connect_timeout_ms = connect_timeout_ms;
    std::string error;
    std::unique_ptr<PeerSocket> socket = PeerSocket::open(options, &error);
    if (socket) socket->set_room(TestRoomKey(), account);
    return Peer{std::move(socket), account, member};
}

void Introduce(Peer& at, const Peer& other, bool reachable_directly, bool relayable = true) {
    const uint32_t loopback = parse_ip("127.0.0.1");
    at.socket->set_peer(other.account, {{loopback, reachable_directly ? other.socket->port() : uint16_t(1)}},
                        relayable ? other.member : uint16_t(0));
}

void EnableRelay(Peer& at, RelayBroker& broker) {
    broker.Add(at.member, at.socket.get());
    at.socket->enable_relay(kRoomToken, broker.From(at.member));
}

bool Exchange(Peer& from, int link_from, Peer& to, int link_to, size_t size, uint8_t seed) {
    const std::vector<uint8_t> message = Pattern(size, seed);
    if (!from.socket->send(link_from, message.data(), message.size())) return false;
    std::vector<uint8_t> got;
    return WaitFor([&] { return to.socket->receive(link_to, got); }, 15000) && got == message;
}

// Direct works, so the relay carries nothing and the path is direct.
void TestRelayLeavesDirectAlone() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, true);
    Introduce(b, a, true);
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 4000));
    CHECK(a.socket->path(la) == LinkPath::kDirect && b.socket->path(lb) == LinkPath::kDirect);
    CHECK(Exchange(a, la, b, lb, 20000, 3) && Exchange(b, lb, a, la, 500, 4));
    std::this_thread::sleep_for(std::chrono::milliseconds(2800));
    CHECK(a.socket->path(la) == LinkPath::kDirect && broker.Total() == 0);
    CHECK(a.socket->relay_stats().frames_out == 0 && a.socket->relay_stats().frames_in == 0);
    CHECK(b.socket->relay_stats().frames_out == 0 && b.socket->relay_stats().frames_in == 0);
}

// No direct answer: after the head start the relay is offered beside direct, and the first authenticated path wins.
void TestRelayTakesOverWhenDirectIsSilent() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, false);
    Introduce(b, a, false);
    const uint64_t started = now_ms();
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));
    CHECK(a.socket->state(la) == LinkState::kConnecting && a.socket->path(la) == LinkPath::kConnectingDirect);
    CHECK(broker.Total() == 0);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 6000));
    const uint64_t elapsed = now_ms() - started;
    CHECK(elapsed >= 2400 && elapsed < 7000);
    CHECK(a.socket->path(la) == LinkPath::kRelay && b.socket->path(lb) == LinkPath::kRelay);
    CHECK(is_relay_endpoint(a.socket->remote(la)) && a.socket->remote(la).port == kMemberB);
    CHECK(Exchange(a, la, b, lb, 40000, 5) && Exchange(b, lb, a, la, 3000, 6) && Exchange(a, la, b, lb, 0, 7));
    for (const auto& datagram : broker.Payloads()) {
        CHECK(datagram.size() >= 12 && datagram[0] == 'D' && datagram[1] == 'N' && datagram[2] == 1);
        CHECK(datagram.size() <= kRelayMaxPayload);
    }
    CHECK(broker.Count(kMemberA, kMemberB) > 0 && broker.Count(kMemberB, kMemberA) > 0);
    CHECK(a.socket->relay_stats().frames_out == broker.Count(kMemberA, kMemberB));
    CHECK(a.socket->relay_stats().send_failures == 0 && a.socket->relay_stats().rejected == 0);
}

// The service offers no relay (or the peer is not relayable): direct alone, until the usual timeout.
void TestNoRelayKeepsTheDirectTimeout() {
    for (const bool relayable_peer : {false, true}) {
        Peer a = OpenPeer(1001, kMemberA, 3000), b = OpenPeer(2002, kMemberB, 3000);
        CHECK(a.socket && b.socket);
        if (!a.socket || !b.socket) return;
        RelayBroker broker(kRoomToken);
        if (relayable_peer) {
            broker.Add(a.member, a.socket.get());
            broker.Add(b.member, b.socket.get());
        }
        Introduce(a, b, false, relayable_peer);
        Introduce(b, a, false, relayable_peer);
        CHECK(!a.socket->relay_enabled());
        const uint64_t started = now_ms();
        const int la = a.socket->connect(b.account);
        std::this_thread::sleep_for(std::chrono::milliseconds(2800));
        CHECK(a.socket->path(la) == LinkPath::kConnectingDirect);
        CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kClosed; }, 3000));
        CHECK(now_ms() - started >= 2900 && a.socket->path(la) == LinkPath::kFailed);
        CHECK(broker.Total() == 0 && a.socket->relay_stats().frames_out == 0);
    }
    Peer c = OpenPeer(1001, kMemberA, 3000), d = OpenPeer(2002, kMemberB, 3000);
    RelayBroker broker(kRoomToken);
    EnableRelay(c, broker);
    Introduce(c, d, false, false);
    const int link = c.socket->connect(d.account);
    std::this_thread::sleep_for(std::chrono::milliseconds(2800));
    CHECK(c.socket->path(link) == LinkPath::kConnectingDirect && broker.Total() == 0);
}

// A three-player room: A-B reach each other directly, A-C and B-C only through the relay, each link on its own path.
void TestMixedRoomPicksAPathPerPeer() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB), c = OpenPeer(3003, kMemberC);
    CHECK(a.socket && b.socket && c.socket);
    if (!a.socket || !b.socket || !c.socket) return;
    RelayBroker broker(kRoomToken);
    for (Peer* peer : {&a, &b, &c}) EnableRelay(*peer, broker);
    Introduce(a, b, true);
    Introduce(b, a, true);
    Introduce(a, c, false);
    Introduce(c, a, false);
    Introduce(b, c, false);
    Introduce(c, b, false);
    const int ab = a.socket->connect(b.account), ba = b.socket->connect(a.account);
    const int ac = a.socket->connect(c.account), ca = c.socket->connect(a.account);
    const int bc = b.socket->connect(c.account), cb = c.socket->connect(b.account);
    const auto connected = [](Peer& p, int link) { return p.socket->state(link) == LinkState::kConnected; };
    CHECK(WaitFor([&] { return connected(a, ab) && connected(b, ba) && connected(a, ac) && connected(c, ca) &&
                               connected(b, bc) && connected(c, cb); }, 8000));
    CHECK(a.socket->path(ab) == LinkPath::kDirect && b.socket->path(ba) == LinkPath::kDirect);
    CHECK(a.socket->path(ac) == LinkPath::kRelay && c.socket->path(ca) == LinkPath::kRelay);
    CHECK(b.socket->path(bc) == LinkPath::kRelay && c.socket->path(cb) == LinkPath::kRelay);
    CHECK(Exchange(a, ab, b, ba, 5000, 1) && Exchange(a, ac, c, ca, 5000, 2) && Exchange(b, bc, c, cb, 5000, 3) &&
          Exchange(c, ca, a, ac, 700, 4) && Exchange(c, cb, b, bc, 700, 5) && Exchange(b, ba, a, ab, 700, 6));
    CHECK(broker.Count(kMemberA, kMemberB) == 0 && broker.Count(kMemberB, kMemberA) == 0);
    CHECK(broker.Count(kMemberA, kMemberC) > 0 && broker.Count(kMemberC, kMemberA) > 0);
    CHECK(broker.Count(kMemberB, kMemberC) > 0 && broker.Count(kMemberC, kMemberB) > 0);
    CHECK(a.socket->peer_at(relay_endpoint(kMemberB)) == b.account && a.socket->peer_at(relay_endpoint(kMemberC)) == c.account);
    CHECK(a.socket->peer_at(relay_endpoint(0x40)) == 0);
}

void IntroduceRelayOnly(Peer& at, const Peer& other) { at.socket->set_peer(other.account, {}, other.member); }

// Issue #49: the lobby gave no usable endpoint for the peer. The game's Rudp address is the relay's for that member,
// the link starts with nothing direct to try, and the relay is offered at once instead of after the head start.
void TestRelayOnlyPeerConnectsAtOnce() {
    const Endpoint unusable{0, 3658};
    const Endpoint public_endpoint{parse_ip("203.0.113.9"), 3658};
    CHECK(signaling_endpoint(public_endpoint, kMemberB) == public_endpoint);
    CHECK(signaling_endpoint(unusable, kMemberB) == relay_endpoint(kMemberB) && relay_endpoint(kMemberB).valid());
    CHECK(!signaling_endpoint(unusable, 0).valid());

    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    IntroduceRelayOnly(a, b);
    IntroduceRelayOnly(b, a);
    CHECK(a.socket->peer_at(signaling_endpoint(unusable, kMemberB)) == b.account);
    const uint64_t started = now_ms();
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    CHECK(la > 0 && lb > 0);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 2000));
    CHECK(now_ms() - started < 2000);
    CHECK(a.socket->path(la) == LinkPath::kRelay && b.socket->path(lb) == LinkPath::kRelay);
    CHECK(Exchange(a, la, b, lb, 20000, 1) && Exchange(b, lb, a, la, 700, 2));
    CHECK(a.socket->relay_stats().send_failures == 0 && a.socket->relay_stats().rejected == 0);
}

// A peer with a real direct candidate keeps its head start next to a relay-only peer in the same room.
void TestDirectHeadStartSurvivesRelayOnlyNeighbour() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB), c = OpenPeer(3003, kMemberC);
    CHECK(a.socket && b.socket && c.socket);
    if (!a.socket || !b.socket || !c.socket) return;
    RelayBroker broker(kRoomToken);
    for (Peer* peer : {&a, &b, &c}) EnableRelay(*peer, broker);
    IntroduceRelayOnly(a, b);
    IntroduceRelayOnly(b, a);
    Introduce(a, c, false);
    Introduce(c, a, false);
    const int ab = a.socket->connect(b.account), ba = b.socket->connect(a.account);
    const int ac = a.socket->connect(c.account);
    CHECK(WaitFor([&] { return a.socket->state(ab) == LinkState::kConnected && b.socket->state(ba) == LinkState::kConnected; }, 2000));
    CHECK(broker.Count(kMemberA, kMemberC) == 0 && a.socket->path(ac) == LinkPath::kConnectingDirect);
    CHECK(WaitFor([&] { return broker.Count(kMemberA, kMemberC) > 0; }, 3500));
    CHECK(a.socket->path(ac) != LinkPath::kConnectingDirect);
}

// A relay-only link that is already offered still takes a direct path when one shows up and answers first.
void TestRelayOnlyLinkTakesDirectWhenItAppears() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    broker.SetSwallowAll(true);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    IntroduceRelayOnly(a, b);
    IntroduceRelayOnly(b, a);
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    CHECK(WaitFor([&] { return a.socket->path(la) == LinkPath::kRelayOffered; }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    CHECK(a.socket->state(la) == LinkState::kConnecting);
    Introduce(a, b, true);
    Introduce(b, a, true);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 4000));
    CHECK(a.socket->path(la) == LinkPath::kDirect && b.socket->path(lb) == LinkPath::kDirect);
    CHECK(Exchange(a, la, b, lb, 3000, 3) && broker.Total() == 0);
}

// Three relay-only peers resolve to their own accounts and links; the members never cross.
void TestRelayOnlyPeersStaySeparate() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB), c = OpenPeer(3003, kMemberC);
    CHECK(a.socket && b.socket && c.socket);
    if (!a.socket || !b.socket || !c.socket) return;
    RelayBroker broker(kRoomToken);
    for (Peer* peer : {&a, &b, &c}) EnableRelay(*peer, broker);
    IntroduceRelayOnly(a, b);
    IntroduceRelayOnly(a, c);
    IntroduceRelayOnly(b, a);
    IntroduceRelayOnly(b, c);
    IntroduceRelayOnly(c, a);
    IntroduceRelayOnly(c, b);
    const Endpoint unusable{0, 3658};
    CHECK(a.socket->peer_at(signaling_endpoint(unusable, kMemberB)) == b.account);
    CHECK(a.socket->peer_at(signaling_endpoint(unusable, kMemberC)) == c.account);
    CHECK(a.socket->peer_at(unusable) == 0);
    const int ab = a.socket->connect(b.account), ba = b.socket->connect(a.account);
    const int ac = a.socket->connect(c.account), ca = c.socket->connect(a.account);
    const int bc = b.socket->connect(c.account), cb = c.socket->connect(b.account);
    CHECK(ab != ac);
    const auto connected = [](Peer& p, int link) { return p.socket->state(link) == LinkState::kConnected; };
    CHECK(WaitFor([&] { return connected(a, ab) && connected(b, ba) && connected(a, ac) && connected(c, ca) &&
                               connected(b, bc) && connected(c, cb); }, 3000));
    CHECK(Exchange(a, ab, b, ba, 3000, 1) && Exchange(a, ac, c, ca, 3000, 2) && Exchange(b, bc, c, cb, 3000, 3));
    CHECK(Exchange(c, ca, a, ac, 600, 4) && Exchange(c, cb, b, bc, 600, 5) && Exchange(b, ba, a, ab, 600, 6));
    CHECK(a.socket->remote(ab) == relay_endpoint(kMemberB) && a.socket->remote(ac) == relay_endpoint(kMemberC));
}

// A member nobody introduced, member 0 and a seat taken over by another account never resolve to a wrong peer.
void TestRelayEndpointNeverMapsToAnotherPeer() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB), c = OpenPeer(3003, kMemberC);
    CHECK(a.socket && b.socket && c.socket);
    if (!a.socket || !b.socket || !c.socket) return;
    IntroduceRelayOnly(a, b);
    CHECK(a.socket->peer_at(relay_endpoint(kMemberB)) == b.account);
    CHECK(a.socket->peer_at(relay_endpoint(kMemberC)) == 0 && a.socket->peer_at(relay_endpoint(0)) == 0);
    CHECK(a.socket->peer_at(relay_endpoint(0x40)) == 0 && a.socket->peer_at({0, 3658}) == 0);
    CHECK(a.socket->connect(c.account) == -1);
    a.socket->set_peer(c.account, {}, kMemberB);
    CHECK(a.socket->peer_at(relay_endpoint(kMemberB)) == c.account);
    a.socket->forget_peer(c.account);
    CHECK(a.socket->peer_at(relay_endpoint(kMemberB)) == 0);
}

// No direct candidate and no relay (or a relay that carries nothing): the link ends at the connect timeout.
void TestRelayOnlyPeerFailsAtTheTimeout() {
    for (const bool relay_enabled : {false, true}) {
        Peer a = OpenPeer(1001, kMemberA, 2500), b = OpenPeer(2002, kMemberB, 2500);
        CHECK(a.socket && b.socket);
        if (!a.socket || !b.socket) return;
        RelayBroker broker(kRoomToken);
        broker.SetSwallowAll(true);
        broker.Add(kMemberA, a.socket.get());
        broker.Add(kMemberB, b.socket.get());
        if (relay_enabled) a.socket->enable_relay(kRoomToken, broker.From(kMemberA));
        IntroduceRelayOnly(a, b);
        const uint64_t started = now_ms();
        const int la = a.socket->connect(b.account);
        CHECK(la > 0);
        if (relay_enabled) {
            CHECK(WaitFor([&] { return a.socket->path(la) == LinkPath::kRelayOffered; }, 1000));
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            CHECK(a.socket->path(la) == LinkPath::kConnectingDirect && a.socket->relay_stats().frames_out == 0);
        }
        CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kClosed; }, 4000));
        CHECK(now_ms() - started >= 2400 && a.socket->path(la) == LinkPath::kFailed);
        a.socket->disable_relay();
    }
}

// Relay frames that are not this room's, not from a known peer, or not a PeerSocket datagram never reach a link.
void TestRelayRefusesForeignFrames() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    const std::vector<uint8_t> datagram = Pattern(48, 1);
    const auto frame = [&](uint32_t token, uint16_t member) {
        return encode_relay_frame(token, member, 1, datagram.data(), datagram.size());
    };
    std::vector<uint8_t> f = frame(kRoomToken, kMemberB);
    CHECK(!a.socket->deliver_relay(f.data(), f.size()));
    RelayBroker broker(kRoomToken);
    EnableRelay(a, broker);
    Introduce(a, b, false);
    f = frame(kRoomToken + 1, kMemberB);
    CHECK(!a.socket->deliver_relay(f.data(), f.size()));
    f = frame(kRoomToken, kMemberC);
    CHECK(!a.socket->deliver_relay(f.data(), f.size()));
    f = frame(kRoomToken, kMemberB);
    f.pop_back();
    CHECK(!a.socket->deliver_relay(f.data(), f.size()));
    std::vector<uint8_t> stun(20, 0);
    stun[0] = 0x01, stun[1] = 0x01, stun[4] = 0x21, stun[5] = 0x12, stun[6] = 0xa4, stun[7] = 0x42;
    f = encode_relay_frame(kRoomToken, kMemberB, 1, stun.data(), stun.size());
    CHECK(!a.socket->deliver_relay(f.data(), f.size()));
    CHECK(a.socket->relay_stats().rejected == 5);
    f = frame(kRoomToken, kMemberB);
    CHECK(a.socket->deliver_relay(f.data(), f.size()));
    CHECK(a.socket->relay_stats().frames_in == 1);
    a.socket->disable_relay();
    CHECK(!a.socket->relay_enabled() && !a.socket->deliver_relay(f.data(), f.size()));
}

// Real PeerSocket datagrams, carried and unwrapped, are what the sender wrote: handshakes, data, acknowledgements and
// retransmissions, with a lossy relay forcing resends.
void TestRelayKeepsDatagramsIntact() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    broker.SetDropPercent(20);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, false);
    Introduce(b, a, false);
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 12000));
    CHECK(a.socket->path(la) == LinkPath::kRelay);
    for (const size_t size : {size_t(1), size_t(1149), size_t(1150), size_t(1151), size_t(2300), size_t(100000)}) {
        CHECK(Exchange(a, la, b, lb, size, uint8_t(size)) && Exchange(b, lb, a, la, size, uint8_t(size + 1)));
    }
    CHECK(a.socket->stats(la).resends + b.socket->stats(lb).resends > 0);
    size_t largest_data = 0;
    std::map<uint8_t, size_t> types;
    for (const auto& datagram : broker.Payloads()) {
        CHECK(datagram.size() >= 12 && datagram[0] == 'D' && datagram[1] == 'N' && datagram[2] == 1);
        const uint8_t type = datagram[3];
        ++types[type];
        if (type == 1 || type == 2) CHECK(datagram.size() == 48);
        if (type == 4) CHECK(datagram.size() == 20);
        if (type == 3) largest_data = std::max(largest_data, datagram.size());
        CHECK(type >= 1 && type <= 8);
    }
    CHECK(largest_data == 12 + 13 + 1150);
    CHECK(types[1] > 0 && types[2] > 0 && types[3] > 0 && types[4] > 0);
    CHECK(a.socket->relay_stats().frames_out >= broker.Count(kMemberA, kMemberB));
}

// Another room's key never authenticates over the relay either.
void TestRelayDoesNotBypassTheRoomKey() {
    Peer a = OpenPeer(1001, kMemberA, 5000), b = OpenPeer(2002, kMemberB, 5000);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RoomKey other{};
    other[5] = 9;
    b.socket->set_room(other, b.account);
    RelayBroker broker(kRoomToken);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, false);
    Introduce(b, a, false);
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kClosed; }, 7000));
    CHECK(b.socket->state(lb) != LinkState::kConnected && a.socket->relay_stats().frames_out > 0 && broker.Total() > 0);
}

// Timing: direct hellos start at once and keep going; the relay stays silent until the window, then joins them.
void TestRelayWindowAndDirectCadence() {
    int hellos_without_relay = 0, hellos_with_relay = 0;
    for (const bool with_relay : {false, true}) {
        SilentPeer silent;
        Peer a = OpenPeer(1001, kMemberA, 6000);
        Peer b = OpenPeer(2002, kMemberB, 6000);
        CHECK(a.socket && b.socket);
        if (!a.socket || !b.socket) return;
        RelayBroker broker(kRoomToken);
        broker.SetSwallowAll(true);
        if (with_relay) EnableRelay(a, broker);
        const uint32_t loopback = parse_ip("127.0.0.1");
        a.socket->set_peer(b.account, {{loopback, silent.port()}}, b.member);
        const uint64_t started = now_ms();
        const int la = a.socket->connect(b.account);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        CHECK(silent.received() >= 1);
        uint64_t relay_at = 0;
        while (now_ms() - started < 2200) {
            if (with_relay && !relay_at && a.socket->relay_stats().frames_out > 0) relay_at = now_ms() - started;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const int direct_in_window = int(silent.received());
        (with_relay ? hellos_with_relay : hellos_without_relay) = direct_in_window;
        CHECK(direct_in_window >= 15 && direct_in_window <= 30);
        CHECK(relay_at == 0 && a.socket->path(la) == LinkPath::kConnectingDirect);
        if (!with_relay) continue;
        while (!relay_at && now_ms() - started < 4000) {
            if (a.socket->relay_stats().frames_out > 0) relay_at = now_ms() - started;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(relay_at >= 2400 && relay_at <= 3400);
        CHECK(a.socket->path(la) == LinkPath::kRelayOffered);
        const uint64_t before = silent.received();
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        CHECK(silent.received() >= before + 4);
    }
    CHECK(std::abs(hellos_with_relay - hellos_without_relay) <= 4);
}

// A peer called on its previous endpoint, whose new one arrives before the relay is offered, is still reached directly.
void TestNewEndpointGetsTheHeadStart() {
    SilentPeer stale, fresh;
    Peer a = OpenPeer(1001, kMemberA);
    CHECK(a.socket);
    if (!a.socket) return;
    RelayBroker broker(kRoomToken);
    broker.SetSwallowAll(true);
    EnableRelay(a, broker);
    const uint32_t loopback = parse_ip("127.0.0.1");
    a.socket->set_peer(2002, {{loopback, stale.port()}}, kMemberB);
    const uint64_t started = now_ms();
    const int link = a.socket->connect(2002);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    a.socket->set_peer(2002, {{loopback, fresh.port()}}, kMemberB);
    a.socket->set_peer(2002, {{loopback, fresh.port()}}, kMemberB);
    while (now_ms() - started < 3600) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(fresh.received() >= 1 && a.socket->path(link) == LinkPath::kConnectingDirect && a.socket->relay_stats().frames_out == 0);
    CHECK(WaitFor([&] { return a.socket->path(link) == LinkPath::kRelayOffered; }, 1500));
    const uint64_t offered = now_ms() - started;
    CHECK(offered >= 3900 && offered <= 5100);
    // Once offered, the relay stays offered whatever the endpoint does.
    a.socket->set_peer(2002, {{loopback, stale.port()}}, kMemberB);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(a.socket->path(link) == LinkPath::kRelayOffered);
}

// A direct path that only becomes reachable after the relay was offered still wins: nothing is cancelled.
void TestDirectStillWinsAfterTheRelayWindow() {
    Peer a = OpenPeer(1001, kMemberA), b = OpenPeer(2002, kMemberB);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    broker.SetSwallowAll(true);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, false);
    Introduce(b, a, false);
    const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
    std::this_thread::sleep_for(std::chrono::milliseconds(3300));
    CHECK(a.socket->path(la) == LinkPath::kRelayOffered && a.socket->state(la) == LinkState::kConnecting);
    CHECK(a.socket->relay_stats().frames_out > 0);
    Introduce(a, b, true);
    Introduce(b, a, true);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 4000));
    CHECK(a.socket->path(la) == LinkPath::kDirect && b.socket->path(lb) == LinkPath::kDirect);
    CHECK(Exchange(a, la, b, lb, 3000, 1) && broker.Total() == 0);
}

// The shipped timeouts: 15 s to connect, 10 s idle, 2.5 s before the relay. Nothing about them depends on the relay.
void TestTimeoutsAreUnchanged() {
    const PeerSocket::Options defaults;
    CHECK(defaults.connect_timeout_ms == 15000 && defaults.idle_timeout_ms == 10000 && defaults.relay_after_ms == 2500);
    PeerSocket::Options options;
    std::string error;
    auto a = PeerSocket::open(options, &error);
    CHECK(a != nullptr);
    if (!a) return;
    a->set_room(TestRoomKey(), 1001);
    RelayBroker broker(kRoomToken);
    broker.SetSwallowAll(true);
    broker.Add(kMemberA, a.get());
    a->enable_relay(kRoomToken, broker.From(kMemberA));
    a->set_peer(2002, {{parse_ip("127.0.0.1"), 1}}, kMemberB);
    const uint64_t started = now_ms();
    const int link = a->connect(2002);
    CHECK(WaitFor([&] { return a->state(link) == LinkState::kClosed; }, 18000));
    const uint64_t elapsed = now_ms() - started;
    CHECK(elapsed >= 14500 && elapsed <= 17500);
    CHECK(a->path(link) == LinkPath::kFailed && a->relay_stats().frames_out > 0);
    a->disable_relay();
}

// The relay cannot take frames (binary transport unavailable or refusing): direct alone, original timeout, no stuck link.
void TestRelayRefusalFailsLikeDirectOnly() {
    Peer a = OpenPeer(1001, kMemberA, 3500), b = OpenPeer(2002, kMemberB, 3500);
    CHECK(a.socket && b.socket);
    if (!a.socket || !b.socket) return;
    RelayBroker broker(kRoomToken);
    broker.SetRefuse(true);
    EnableRelay(a, broker);
    EnableRelay(b, broker);
    Introduce(a, b, false);
    Introduce(b, a, false);
    const uint64_t started = now_ms();
    const int la = a.socket->connect(b.account);
    CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kClosed; }, 6000));
    CHECK(now_ms() - started >= 3300 && a.socket->path(la) == LinkPath::kFailed);
    CHECK(a.socket->relay_stats().send_failures > 0 && a.socket->relay_stats().frames_out == 0 && broker.Total() == 0);
    a.socket->close(la);
    CHECK(a.socket->state(la) == LinkState::kClosed && a.socket->connect(b.account) > 0);
}

// A relayed link whose relay goes away (lobby gone, frames swallowed, token changed, sends refused) closes by the idle
// rule instead of hanging, and the game-facing state becomes closed.
void TestRelayLossAfterConnectionEndsTheLink() {
    enum Fault { kSwallow, kDisable, kStaleToken, kRefuse };
    for (const Fault fault : {kSwallow, kDisable, kStaleToken, kRefuse}) {
        PeerSocket::Options options;
        options.idle_timeout_ms = 2500;
        options.connect_timeout_ms = 8000;
        std::string error;
        Peer a{PeerSocket::open(options, &error), 1001, kMemberA}, b{PeerSocket::open(options, &error), 2002, kMemberB};
        CHECK(a.socket && b.socket);
        if (!a.socket || !b.socket) return;
        a.socket->set_room(TestRoomKey(), a.account);
        b.socket->set_room(TestRoomKey(), b.account);
        RelayBroker broker(kRoomToken);
        EnableRelay(a, broker);
        EnableRelay(b, broker);
        Introduce(a, b, false);
        Introduce(b, a, false);
        const int la = a.socket->connect(b.account), lb = b.socket->connect(a.account);
        CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kConnected && b.socket->state(lb) == LinkState::kConnected; }, 8000));
        CHECK(a.socket->path(la) == LinkPath::kRelay && Exchange(a, la, b, lb, 500, 1));
        switch (fault) {
        case kSwallow: broker.SetSwallowAll(true); break;
        case kDisable:
            a.socket->disable_relay();
            b.socket->disable_relay();
            break;
        case kStaleToken:
            a.socket->enable_relay(kRoomToken + 1, broker.From(kMemberA));
            b.socket->enable_relay(kRoomToken + 1, broker.From(kMemberB));
            break;
        case kRefuse: broker.SetRefuse(true); break;
        }
        CHECK(WaitFor([&] { return a.socket->state(la) == LinkState::kClosed && b.socket->state(lb) == LinkState::kClosed; }, 8000));
        CHECK(a.socket->path(la) == LinkPath::kFailed);
        CHECK(!a.socket->send(la, "x", 1));
    }
}

// The capability matrix between clients and lobbies: relay fields are additive and a missing one is direct-only.
void TestRelayCompatibilityMatrix() {
    const auto reply = [](const char* text) { return *Json::parse(text); };
    const Json updated = reply(R"({"account":"1","capabilities":{"relay_supported":true,"relay_max_payload":1200}})");
    const Json older = reply(R"({"account":"1","name":"x","friend_code":"AAAA-BBBB","ip":"1.2.3.4","time":1})");
    const Json small = reply(R"({"capabilities":{"relay_supported":true,"relay_max_payload":800}})");
    const Json odd = reply(R"({"capabilities":{"relay_supported":"yes","relay_max_payload":-5}})");
    const Json odd_payload = reply(R"({"capabilities":{"relay_supported":true,"relay_max_payload":-1}})");
    CHECK(relay_capability(updated).usable());
    CHECK(!relay_capability(older).usable() && !relay_capability(older).supported);
    CHECK(!relay_capability(small).usable() && relay_capability(small).supported);
    CHECK(!relay_capability(odd).usable() && !relay_capability(odd_payload).usable());
    CHECK(!relay_capability(reply("{}")).usable() && !relay_capability(reply(R"({"capabilities":null})")).usable());

    Identity identity;
    identity.account = 5;
    identity.secret = std::string(64, 'a');
    const auto keys = [](const Json& j) {
        std::vector<std::string> out;
        for (const auto& [key, value] : j.members()) out.push_back(key);
        return out;
    };
    const std::vector<std::string> old_keys{"proto", "game", "account", "secret", "name", "presence", "online_protocol", "version", "platform",
                                            "client"};
    CHECK(keys(hello_body(identity, "n", "g", true)) == old_keys);
    std::vector<std::string> new_keys = old_keys;
    new_keys.push_back("relay");
    CHECK(keys(hello_body(identity, "n", "g", true, true)) == new_keys);
    CHECK(kOnlineProtocolVersion == 1 && kLobbyProtocol == 1);
    CHECK(online_compatible(kOnlineProtocolVersion) && !online_compatible(0));
}

// Requires a development lobby (DCP_TEST_LOBBY): relay frames over real WebSockets between two room members.
void TestLobbyRelay(const fs::path& base) {
    const char* url = std::getenv("DCP_TEST_LOBBY");
    if (!url || !*url) return;
    const Identity host_id = load_identity(base / "relay-a"), guest_id = load_identity(base / "relay-b");
    std::mutex mutex;
    std::vector<std::vector<uint8_t>> received;
    LobbyLink::Options options;
    options.url = url;
    options.hello = [&] { return hello_body(host_id, "RelayA", "TEST-1.00", true, true); };
    LobbyLink host(options);
    options.hello = [&] { return hello_body(guest_id, "RelayB", "TEST-1.00", true, true); };
    LobbyLink guest(options);
    guest.set_binary_sink([&](const uint8_t* data, size_t size) {
        std::lock_guard<std::mutex> lock(mutex);
        received.emplace_back(data, data + size);
    });
    CHECK(!host.send_binary({1, 2, 3}) && host.binary_dropped() == 1);
    host.start();
    guest.start();
    auto next = [](LobbyLink& link, const std::function<bool(const LobbyMessage&)>& match, LobbyMessage& out) {
        return WaitFor([&] {
            LobbyMessage m;
            while (link.poll(m)) {
                if (match(m)) {
                    out = std::move(m);
                    return true;
                }
            }
            return false;
        }, 5000);
    };
    LobbyMessage m;
    CHECK(next(host, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kUp; }, m));
    CHECK(relay_capability(m.body).supported && relay_capability(m.body).max_payload == int(kRelayMaxPayload));
    CHECK(next(guest, [](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kUp; }, m));
    Json room = Json::Object();
    room.set("world", 1);
    room.set("slots", 4);
    room.set("flags", int64_t(0x86000000u));
    const uint32_t create = host.request("room.create", room);
    CHECK(next(host, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == create; }, m));
    const std::string room_id = m.body["room"]["id"].as_string();
    const uint16_t host_member = uint16_t(m.body["me"].as_int());
    std::vector<uint8_t> key_bytes;
    CHECK(hex_decode(m.body["room"]["key"].as_string(), key_bytes) && key_bytes.size() == 16);
    RoomKey key{};
    std::copy(key_bytes.begin(), key_bytes.end(), key.begin());
    Json join = Json::Object();
    join.set("room", room_id);
    const uint32_t joined = guest.request("room.join", join);
    CHECK(next(guest, [&](const LobbyMessage& x) { return x.kind == LobbyMessage::Kind::kResponse && x.seq == joined; }, m));
    const uint16_t guest_member = uint16_t(m.body["me"].as_int());

    const std::vector<uint8_t> datagram = Pattern(1175, 4);
    CHECK(host.send_binary(encode_relay_frame(relay_token(key), guest_member, 5, datagram.data(), datagram.size())));
    CHECK(WaitFor([&] {
        std::lock_guard<std::mutex> lock(mutex);
        return !received.empty();
    }, 5000));
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto frame = decode_relay_frame(received[0].data(), received[0].size());
        CHECK(frame && frame->member == host_member && frame->seq == 5 && frame->token == relay_token(key));
        if (frame) CHECK(frame->payload == datagram);
    }

    // Text requests keep their answers while binary frames flow in both directions.
    size_t answers = 0;
    const size_t frames_before = [&] {
        std::lock_guard<std::mutex> lock(mutex);
        return received.size();
    }();
    const std::vector<uint8_t> small = Pattern(200, 2);
    for (int i = 0; i < 300; ++i) {
        CHECK(host.send_binary(encode_relay_frame(relay_token(key), guest_member, 100 + i, small.data(), small.size())));
        if (i % 50 == 0) host.request("worlds", Json::Object());
    }
    CHECK(WaitFor([&] {
        LobbyMessage reply;
        while (host.poll(reply)) answers += reply.kind == LobbyMessage::Kind::kResponse && reply.code == "ok" ? 1 : 0;
        std::lock_guard<std::mutex> lock(mutex);
        return received.size() >= frames_before + 300 && answers >= 6;
    }, 10000));
    {
        std::lock_guard<std::mutex> lock(mutex);
        CHECK(received.size() == frames_before + 300);
        for (size_t i = frames_before; i < received.size(); ++i) {
            const auto frame = decode_relay_frame(received[i].data(), received[i].size());
            CHECK(frame && frame->seq == 100 + i - frames_before && frame->payload == small);
        }
    }

    // A wrong token is dropped by the lobby and the connection stays up.
    const size_t before = [&] {
        std::lock_guard<std::mutex> lock(mutex);
        return received.size();
    }();
    CHECK(host.send_binary(encode_relay_frame(relay_token(key) ^ 1, guest_member, 6, datagram.data(), datagram.size())));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    {
        std::lock_guard<std::mutex> lock(mutex);
        CHECK(received.size() == before);
    }
    CHECK(host.up());

    // Far more than the queue holds in one burst: the excess is dropped and counted, never buffered without bound.
    const std::vector<uint8_t> burst = encode_relay_frame(relay_token(key), guest_member, 7, datagram.data(), datagram.size());
    size_t accepted = 0;
    for (int i = 0; i < 5000; ++i) accepted += host.send_binary(std::vector<uint8_t>(burst)) ? 1 : 0;
    CHECK(accepted + host.binary_dropped() - 1 == 5000 && host.binary_dropped() > 1);
    CHECK(host.up());
    guest.stop();
    CHECK(!guest.send_binary({1}) && guest.binary_dropped() >= 1);
    host.stop();
    CHECK(!host.send_binary({1}));
}

void TestLinuxParity() {
    for (const char* file :
         {"src/runtime_online.cpp", "src/runtime_matching2.cpp", "src/runtime_rudp.cpp", "src/runtime_cheats.cpp",
          "src/skip_offers.c", "src/system_type_hook.c", "src/lzcnt_compat.c",
          "src/net/lobby_link.cpp", "src/net/relay_frame.cpp", "src/net/connection_test.cpp", "src/net/online_config.cpp", "src/net/identity.cpp",
          "src/net/websocket.cpp", "launcher/online_client.cpp", "launcher/online_page.cpp", "launcher/online_view.cpp",
          "launcher/online_settings.cpp", "launcher/text_languages.cpp", "launcher/game_profile.cpp",
          "launcher/settings.cpp", "gpu/shim/dcp_ping.h", "gpu/shim/dcp_amd_water_fix.h", "gpu/shim/dcp_water_diag.h"}) {
        const std::string source = ReadSource(file);
        const bool guarded = source.find("_WIN32") != std::string::npos || source.find("__linux__") != std::string::npos;
        if (source.empty() || guarded) std::printf("not shared by Linux and Windows: %s\n", file);
        CHECK(!source.empty() && !guarded);
    }
    // The emulator is shared; only the host machine query differs: IsWow64Process2 on Windows, uname elsewhere.
    {
        const std::string isa = ReadSource("src/isa_emulate.c");
        const size_t query = isa.find("void isa_native_machine(");
        const size_t query_end = isa.find("\n}\n", query);
        std::string shared = isa;
        if (query != std::string::npos && query_end != std::string::npos) shared.erase(query, query_end - query);
        const size_t names = shared.find("#ifdef _WIN32\nstatic const char *pe_machine_name(");
        const size_t names_end = names == std::string::npos ? names : shared.find("#endif\n", names);
        if (names_end != std::string::npos) shared.erase(names, names_end + 7 - names);
        const std::string includes = "#ifdef _WIN32\n#include <windows.h>\n#else\n#include <sys/utsname.h>\n#endif\n";
        const size_t include_at = shared.find(includes);
        if (include_at != std::string::npos) shared.erase(include_at, includes.size());
        const std::string machine = query == std::string::npos ? std::string() : isa.substr(query, query_end - query);
        CHECK(query != std::string::npos && query_end != std::string::npos && names_end != std::string::npos && include_at != std::string::npos);
        CHECK(machine.find("IsWow64Process2") != std::string::npos && machine.find("#else\n    struct utsname host;") != std::string::npos);
        CHECK(shared.find("_WIN32") == std::string::npos && shared.find("__linux__") == std::string::npos);
    }

    for (const char* file : {"src/net/relay_frame.h", "src/net/relay_frame.cpp", "src/net/lobby_link.h", "src/net/lobby_link.cpp",
                             "src/net/websocket.h", "src/net/connection_test.h"}) {
        const std::string source = ReadSource(file);
        for (const char* windows_only : {"windows.h", "winsock", "winhttp", "HINTERNET", "WSA", "SOCKET ", "_WIN32", "DWORD", "HANDLE"}) {
            if (source.find(windows_only) != std::string::npos) std::printf("%s names %s\n", file, windows_only);
            CHECK(source.find(windows_only) == std::string::npos);
        }
    }
    const std::string peer = ReadSource("src/net/peer_socket.cpp");
    const size_t relay_from = peer.find("void PeerSocket::enable_relay"), relay_to = peer.find("void PeerSocket::SendHello");
    CHECK(relay_from != std::string::npos && relay_to > relay_from);
    for (const char* windows_only : {"windows.h", "winsock", "WSA", "_WIN32", "DWORD", "HANDLE", "closesocket"})
        CHECK(peer.substr(relay_from, relay_to - relay_from).find(windows_only) == std::string::npos);
    CHECK(ReadSource("src/net/websocket_posix.cpp").find("bool send_binary(") != std::string::npos);
    CHECK(ReadSource("src/net/websocket_win.cpp").find("WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE") != std::string::npos);
    CHECK(ReadSource("src/net/websocket_posix.cpp").find("binary = true") != std::string::npos &&
          ReadSource("src/net/websocket_win.cpp").find("binary = true") != std::string::npos);

    const std::string cmake = ReadSource("CMakeLists.txt");
    CHECK(cmake.find("src/net/relay_frame.cpp") != std::string::npos);
    const size_t main_at = cmake.find("set(DCP_MAIN_SOURCES ");
    const std::string main_sources = cmake.substr(main_at, cmake.find(')', main_at) - main_at);
    for (const char* file : {"src/skip_offers.c", "src/system_type_hook.c", "src/lzcnt_compat.c", "src/isa_emulate.c",
                             "src/runtime_cheats.cpp", "${DCP_RUNTIME_SOURCES}"})
        CHECK(main_at != std::string::npos && main_sources.find(file) != std::string::npos);
    const size_t runtime_at = cmake.find("set(DCP_RUNTIME_SOURCES");
    const std::string runtime_sources = cmake.substr(runtime_at, cmake.find(')', runtime_at) - runtime_at);
    for (const char* file : {"src/runtime_online.cpp", "src/runtime_matching2.cpp", "src/runtime_rudp.cpp"})
        CHECK(runtime_at != std::string::npos && runtime_sources.find(file) != std::string::npos);
    CHECK(cmake.find("$<IF:$<BOOL:${WIN32}>,src/net/websocket_win.cpp,src/net/websocket_posix.cpp>") != std::string::npos);

    const std::string windows = ReadSource("tools/test.ps1");
    const std::string build_sh = ReadSource("tools/build.sh");
    const size_t ninja = windows.find("& ninja -C $buildDir dcp-");
    CHECK(ninja != std::string::npos);
    const std::string line = windows.substr(ninja, windows.find('\n', ninja) - ninja);
    size_t targets = 0;
    for (size_t at = line.find(" dcp-"); at != std::string::npos; at = line.find(" dcp-", at + 1)) {
        const std::string target = line.substr(at + 1, line.find_first_of(" \r", at + 1) - at - 1);
        ++targets;
        if (target == "dcp-memory-windows-tests" || target == "dcp-update-helper-tests" || target == "dcp-log-tests" ||
            target == "dcp-crash-dump-tests" || target == "dcp-incident-upload-tests")
            continue;
        const bool runs = build_sh.find("\"$build_dir/bin/" + target + "\"") != std::string::npos;
        if (!runs) std::printf("tools/build.sh --test does not run %s\n", target.c_str());
        CHECK(runs);
    }
    CHECK(targets > 20);

    for (const char* doc : {"README.md", "packaging/README.txt", "packaging/README-linux.txt"}) {
        const std::string text = ReadSource(doc);
        CHECK(!text.empty() && text.find("Online play is not supported") == std::string::npos);
    }
    for (const char* doc : {"packaging/README.txt", "packaging/README-linux.txt"}) {
        const std::string text = ReadSource(doc);
        CHECK(text.find("Online Play") != std::string::npos && text.find("F3 shows the Ping") != std::string::npos);
    }
}

// ---- Link quality and relay migration on the deterministic network (tests/transport_sim.h) ----

using sim::Network;

double ResendShare(const LinkStats& s) { return s.packets_out ? double(s.resends) / double(s.packets_out) : 0.0; }

const char* PathName(LinkPath path) {
    switch (path) {
    case LinkPath::kDirect: return "direct";
    case LinkPath::kRelay: return "relay";
    case LinkPath::kFailed: return "closed";
    default: return "connecting";
    }
}

// Every message written arrived once, whole and in order, in both directions.
bool Intact(Network& net) {
    const sim::Delivery& x = net.a().in;
    const sim::Delivery& y = net.b().in;
    return x.sent > 0 && y.sent > 0 && x.delivered == x.sent && y.delivered == y.sent && x.duplicates == 0 &&
           y.duplicates == 0 && x.out_of_order == 0 && y.out_of_order == 0;
}

void PrintSim(const char* name, Network& net) {
    Network::End& a = net.a();
    const LinkStats s = a.socket->stats(a.link);
    const sim::Delivery& in = net.b().in;
    std::printf("SIM|%-22s|rtt %3u|loss %4.1f%%|path %-6s|srtt %4s|rto %4u|packets %6llu|resends %5.1f%%|max latency %5llu ms|"
                "max gap %5llu ms|late %4llu|%s|moved %s|relay overruns %llu|throttled %llu\n",
                name, net.rtt_ms, net.loss_percent, PathName(a.socket->path(a.link)),
                s.rtt_sampled ? std::to_string(s.rtt_ms).c_str() : "n/a", s.rto_ms, (unsigned long long)s.packets_out,
                100.0 * ResendShare(s), (unsigned long long)in.max_latency_ms, (unsigned long long)in.max_gap_ms,
                (unsigned long long)in.late, a.reached_critical ? "critical" : a.reached_degraded ? "degraded" : "healthy ",
                a.moved_at || net.b().moved_at ? "yes" : "no", (unsigned long long)(a.relay_overruns + net.b().relay_overruns),
                (unsigned long long)(a.socket->relay_stats().throttled + net.b().socket->relay_stats().throttled));
}

bool Moved(Network& net) { return net.a().moved_at || net.b().moved_at; }

// The matrix of round trips and loss rates: a minute of game traffic each, both ways, with the relay available.
void TestTransportMatrix() {
    for (const uint32_t rtt : {50u, 100u, 200u, 250u, 300u, 500u}) {
        for (const double loss : {0.0, 1.0, 2.0, 5.0, 10.0, 20.0}) {
            Network net(rtt, loss, 7000 + rtt * 100 + uint64_t(loss));
            CHECK(net.Connect());
            net.Run(60000);
            const bool closed = net.Closed();
            net.Drain();
            char name[32];
            std::snprintf(name, sizeof(name), "matrix %u/%.0f", rtt, loss);
            PrintSim(name, net);
            const LinkStats s = net.a().socket->stats(net.a().link);
            CHECK(!closed && Intact(net));
            CHECK(s.rtt_sampled && s.rto_ms >= s.rtt_ms);
            CHECK(ResendShare(s) <= 2.0 * loss / (100.0 - loss) + 0.02);
            if (loss == 0) CHECK(ResendShare(s) < 0.005 && !net.a().reached_degraded);
            if (loss <= 5) CHECK(!Moved(net));
            if (loss <= 2) CHECK(!net.a().reached_critical && !net.b().reached_critical);
            if (!Moved(net)) CHECK(s.rtt_ms >= rtt * 9 / 10 && s.rtt_ms <= rtt * 3 / 2 + 20);
            if (loss >= 10) CHECK(net.a().reached_degraded);
            if (loss >= 20) CHECK(Moved(net));
        }
    }
}

// The report's pattern: a round trip above the first RTO (300 ms) once left every packet unmeasured and resent once.
void TestSlowPathIsMeasured() {
    for (const uint32_t rtt : {250u, 400u, 700u}) {
        Network net(rtt, 0, 11 + rtt);
        CHECK(net.Connect());
        net.Run(30000);
        net.Drain();
        PrintSim("slow path", net);
        const LinkStats s = net.a().socket->stats(net.a().link);
        CHECK(s.rtt_sampled && s.rtt_ms >= rtt * 9 / 10 && s.rtt_ms <= rtt * 6 / 5 + 20);
        CHECK(ResendShare(s) < 0.01 && !Moved(net) && Intact(net));
        CHECK(net.b().in.max_latency_ms < rtt + 300);
    }
}

// The report's other link: measured fast, then the path slowed to 250 ms. The estimate must follow instead of staying at
// the old value with every packet resent.
void TestRttRiseIsFollowed() {
    Network net(40, 0, 13);
    CHECK(net.Connect());
    net.Run(10000);
    net.rtt_ms = 250, net.jitter_ms = 12;
    net.Run(5000);
    const LinkStats settled = net.a().socket->stats(net.a().link);
    net.Run(30000);
    net.Drain();
    PrintSim("rtt 40 -> 250", net);
    const LinkStats s = net.a().socket->stats(net.a().link);
    CHECK(s.rtt_ms >= 240 && s.rtt_ms <= 300 && s.rto_ms > s.rtt_ms);
    CHECK(s.resends - settled.resends <= (s.packets_out - settled.packets_out) / 100);
    CHECK(!Moved(net) && Intact(net));
}

// B and C: 250 ms with 2% and 5% loss stays direct and delivers everything with bounded resends.
void TestHighLatencyModestLoss() {
    for (const double loss : {2.0, 5.0}) {
        Network net(250, loss, 21 + uint64_t(loss));
        CHECK(net.Connect());
        net.Run(90000);
        net.Drain();
        PrintSim("250 ms modest loss", net);
        const LinkStats s = net.a().socket->stats(net.a().link);
        CHECK(!Moved(net) && Intact(net) && net.a().socket->path(net.a().link) == LinkPath::kDirect);
        CHECK(ResendShare(s) < 2.0 * loss / 100.0 + 0.01);
    }
}

// D: 80 ms with 10% loss is judged by delivery, not by its low round trip.
void TestLossNotLatencyDegrades() {
    Network net(80, 10, 31);
    CHECK(net.Connect());
    net.Run(20000);
    PrintSim("80 ms 10% loss", net);
    CHECK(net.a().reached_degraded && net.a().degraded_srtt > 0 && net.a().degraded_srtt < 130);
    net.Drain();
    CHECK(Intact(net));
}

// E: 250 ms with 10% loss: no resend storm; after sustained degradation the relay takes over.
void TestHighLatencySustainedLoss() {
    Network net(250, 10, 41);
    CHECK(net.Connect());
    net.Run(60000);
    net.Drain();
    PrintSim("250 ms 10% loss", net);
    const LinkStats s = net.a().socket->stats(net.a().link);
    CHECK(net.a().reached_degraded && ResendShare(s) < 0.25 && Intact(net));
    CHECK(!net.Closed());
}

// F: a 1 s outage recovers on the direct path without the relay.
void TestShortOutageStaysDirect() {
    Network net(250, 0, 51);
    CHECK(net.Connect());
    net.Run(20000);
    net.outages.push_back({net.now(), net.now() + 1000});
    net.Run(20000);
    net.Drain();
    PrintSim("1 s outage", net);
    CHECK(!Moved(net) && Intact(net) && net.a().socket->path(net.a().link) == LinkPath::kDirect);
    CHECK(net.b().in.max_gap_ms < 2500);
}

// G: a 3 s outage never reaches the game as a disconnect.
void TestLongerOutageSurvives() {
    Network net(250, 0, 61);
    CHECK(net.Connect());
    net.Run(20000);
    net.outages.push_back({net.now(), net.now() + 3000});
    net.Run(20000);
    CHECK(!net.Closed());
    net.Drain();
    PrintSim("3 s outage", net);
    CHECK(Intact(net) && net.b().in.max_gap_ms < 6000);
}

// H and I: the direct path stops delivering for good while the relay works. The link moves with packets in flight;
// the peer follows; nothing is duplicated, reordered or lost and the game never sees the link close.
void TestDeadDirectMovesToRelay() {
    for (const bool heavy : {false, true}) {
        Network net(250, 0, 71 + heavy);
        if (heavy) net.messages_per_second = 100, net.big_bytes = 20000, net.big_every_ms = 500;
        CHECK(net.Connect());
        net.Run(20000);
        const uint64_t died = net.now();
        net.direct_dead_from = died;
        net.Run(30000);
        CHECK(!net.Closed());
        net.Drain();
        PrintSim(heavy ? "dead direct, heavy" : "dead direct", net);
        CHECK(net.a().moved_at && net.a().moved_at - died < 8000);
        CHECK(net.a().socket->path(net.a().link) == LinkPath::kRelay && net.b().socket->path(net.b().link) == LinkPath::kRelay);
        CHECK(net.a().socket->stats(net.a().link).moved_to_relay && net.b().socket->stats(net.b().link).moved_to_relay);
        const LinkStats moved = net.a().socket->stats(net.a().link);
        CHECK(moved.relay_probes > 0 && moved.relay_answers > 0 && moved.end == LinkEnd::kOpen);
        CHECK(Intact(net));
        CHECK(net.a().relay_overruns == 0 && net.b().relay_overruns == 0);
    }
}

// Once on the relay for quality, a link stays there even when the direct path heals.
void TestRelayIsKeptAfterTheMove() {
    Network net(250, 0, 81);
    CHECK(net.Connect());
    net.Run(10000);
    net.outages.push_back({net.now(), net.now() + 12000});
    net.Run(12000);
    CHECK(Moved(net) && !net.Closed());
    net.Run(20000);
    CHECK(net.a().socket->path(net.a().link) == LinkPath::kRelay && net.b().socket->path(net.b().link) == LinkPath::kRelay);
    net.Drain();
    PrintSim("relay kept", net);
    CHECK(Intact(net));
}

// No relay, or a relay that never answers: the direct link keeps its old failure path (10 s without traffic).
void TestNoRelayKeepsTheIdleTimeout() {
    for (const bool offered : {false, true}) {
        Network net(250, 0, 91 + offered, offered);
        net.relay_forwarding = false;
        CHECK(net.Connect());
        net.Run(10000);
        const uint64_t died = net.now();
        net.direct_dead_from = died;
        while (!net.Closed() && net.now() - died < 15000) net.Run(Network::kTick);
        const uint64_t closed_after = net.now() - died;
        CHECK(net.Closed() && !Moved(net) && closed_after >= 9900 && closed_after <= 10500);
        std::printf("SIM|%-22s|closed %llu ms after the direct path died\n", offered ? "relay never answers" : "no relay",
                    (unsigned long long)closed_after);
    }
}

// A CLOSE now carries a reason byte; the peer still ends the link at once instead of waiting for the idle rule.
void TestGameCloseReachesThePeer() {
    Network net(250, 0, 131);
    CHECK(net.Connect());
    net.Run(3000);
    net.traffic = false;
    net.a().socket->close(net.a().link);
    net.Run(1000);
    CHECK(net.b().socket->state(net.b().link) == LinkState::kClosed);
    CHECK(net.b().socket->stats(net.b().link).end == LinkEnd::kPeerGame);
}

// J: the lobby link drops (relay refused at the source) while direct is healthy: nothing changes for the game.
void TestLobbyDropLeavesDirectAlone() {
    Network net(250, 0, 101);
    CHECK(net.Connect());
    net.Run(15000);
    net.relay_paused = true;
    net.Run(20000);
    net.relay_paused = false;
    net.Run(10000);
    net.Drain();
    PrintSim("lobby drop, direct ok", net);
    CHECK(!Moved(net) && Intact(net) && net.relay_frames == 0);
    CHECK(ResendShare(net.a().socket->stats(net.a().link)) < 0.005);
}

// K: the direct path degrades while the lobby is reconnecting; after the seat resumes the relay is proved and taken.
void TestFallbackAfterLobbyResume() {
    Network net(250, 0, 111);
    CHECK(net.Connect());
    net.Run(15000);
    net.relay_paused = true;
    net.loss_percent = 30;
    net.Run(15000);
    CHECK(!Moved(net) && net.a().reached_critical && !net.Closed() && net.a().socket->relay_stats().send_failures > 0);
    const uint64_t resumed = net.now();
    net.relay_paused = false;
    net.Run(20000);
    CHECK(!net.Closed() && net.a().moved_at > resumed && net.a().moved_at - resumed < 5000);
    net.Drain();
    PrintSim("fallback after resume", net);
    CHECK(Intact(net));
}

// A link on the relay never sends more than the lobby's per-connection budget allows, even when the game floods it.
void TestRelayStaysInsideTheLobbyBudget() {
    Network net(100, 0, 121);
    net.messages_per_second = 400, net.message_bytes = 1000, net.big_bytes = 200000, net.big_every_ms = 1000;
    CHECK(net.Connect());
    net.Run(5000);
    net.direct_dead_from = net.now();
    net.Run(20000);
    PrintSim("relay flood", net);
    CHECK(Moved(net) && !net.Closed());
    CHECK(net.a().relay_overruns == 0 && net.b().relay_overruns == 0);
    CHECK(net.a().socket->relay_stats().throttled > 0);
}

// A directory only this run uses, removed with it; an older run's leftovers are never touched.
struct RunRoot {
    fs::path path;
    RunRoot() {
        for (int attempt = 0; attempt < 16 && path.empty(); ++attempt) {
            uint8_t tag[6];
            if (!random_bytes(tag, sizeof(tag))) break;
            const fs::path candidate = fs::temp_directory_path() / ("dcp-net-tests-" + hex_encode(tag, sizeof(tag)));
            std::error_code error;
            if (fs::create_directory(candidate, error)) path = candidate;
        }
    }
    ~RunRoot() {
        std::error_code error;
        if (!path.empty()) fs::remove_all(path, error);
    }
};

// ---- Comms Wheel datagram (peer transport type 9) ----

constexpr uint8_t kCommsBody[4] = {1, 1, 5, 9}; // version, slot, id, seq

std::vector<PeerSocket::CommsPacket> TakeAfter(Network& net, Network::End& end, uint64_t ms) {
    net.Run(ms);
    return end.socket->take_comms();
}

void TestCommsDelivery() {
    Network net(40, 0, 301);
    net.traffic = false;
    CHECK(net.Connect());
    CHECK(net.a().socket->send_comms(net.b().account, kCommsBody, 4));
    const auto first = TakeAfter(net, net.b(), 60);
    CHECK(first.size() == 1 && first[0].account == net.a().account && std::memcmp(first[0].body.data(), kCommsBody, 4) == 0);
    const auto second = TakeAfter(net, net.b(), 300);
    CHECK(second.size() == 1 && std::memcmp(second[0].body.data(), kCommsBody, 4) == 0);
    CHECK(TakeAfter(net, net.b(), 500).empty() && net.a().socket->take_comms().empty());
    uint8_t invalid_id[4] = {1, 1, 8, 9}, invalid_slot[4] = {1, 4, 5, 9}, wrong_version[4] = {2, 1, 5, 9};
    CHECK(!net.a().socket->send_comms(net.b().account, invalid_id, 4));
    CHECK(!net.a().socket->send_comms(net.b().account, invalid_slot, 4));
    CHECK(!net.a().socket->send_comms(net.b().account, wrong_version, 4));
    CHECK(!net.a().socket->send_comms(net.b().account, kCommsBody, 3) && !net.a().socket->send_comms(net.b().account, nullptr, 4));
    CHECK(!net.a().socket->send_comms(777, kCommsBody, 4));
    CHECK(TakeAfter(net, net.b(), 500).empty());
}

void TestCommsQueueIsBounded() {
    Network net(40, 0, 302);
    net.traffic = false;
    CHECK(net.Connect());
    for (int i = 0; i < 100; ++i) {
        const uint8_t body[4] = {1, 2, uint8_t(i % 8), uint8_t(i)};
        net.a().socket->send_comms(net.b().account, body, 4);
    }
    CHECK(TakeAfter(net, net.b(), 1000).size() <= PeerSocket::kMaxCommsQueued);
    CHECK(TakeAfter(net, net.b(), 1000).size() <= PeerSocket::kMaxCommsQueued);
}

void TestCommsOverTheRelay() {
    Network net(250, 0, 303);
    CHECK(net.Connect());
    net.Run(10000);
    net.outages.push_back({net.now(), net.now() + 40000});
    net.Run(15000);
    net.traffic = false;
    CHECK(net.a().socket->path(net.a().link) == LinkPath::kRelay);
    net.b().socket->take_comms();
    const uint64_t frames = net.relay_frames;
    CHECK(net.a().socket->send_comms(net.b().account, kCommsBody, 4));
    const auto got = TakeAfter(net, net.b(), 1500);
    CHECK(!got.empty() && got[0].account == net.a().account && std::memcmp(got[0].body.data(), kCommsBody, 4) == 0);
    CHECK(net.relay_frames > frames);
}

// Two sockets whose datagrams are recorded, so a test can replay and damage them.
struct TappedPair {
    static constexpr uint64_t kAccount[2] = {1001, 2002};
    std::unique_ptr<PeerSocket> socket[2];
    Endpoint addr[2] = {{0x0a000001, 41000}, {0x0a000002, 42000}};
    std::deque<std::pair<int, std::vector<uint8_t>>> flight;
    std::vector<std::vector<uint8_t>> comms_sent[2];
    uint64_t now = 2000000;

    TappedPair() {
        for (int i = 0; i < 2; ++i) {
            PeerSocket::Options options;
            options.port = addr[i].port;
            options.simulated_network = [this, i](const Endpoint&, const uint8_t* data, size_t size) {
                std::vector<uint8_t> bytes(data, data + size);
                if (size > 3 && data[3] == 9) comms_sent[i].push_back(bytes);
                flight.emplace_back(1 - i, std::move(bytes));
            };
            std::string error;
            socket[i] = PeerSocket::open(options, &error);
        }
    }
    // The sockets send CLOSE into `flight` while they are destroyed.
    ~TappedPair() {
        for (auto& s : socket) s.reset();
    }

    void Step() {
        now += 5;
        for (auto& s : socket) s->simulated_clock(now);
        std::deque<std::pair<int, std::vector<uint8_t>>> due;
        due.swap(flight);
        for (auto& [to, bytes] : due) socket[to]->simulated_datagram(bytes.data(), bytes.size(), addr[1 - to]);
        for (auto& s : socket) s->simulated_tick();
    }

    bool Connect() {
        RoomKey key{};
        key[0] = 0x77;
        for (int i = 0; i < 2; ++i) {
            socket[i]->set_room(key, kAccount[i]);
            socket[i]->set_peer(kAccount[1 - i], {addr[1 - i]});
        }
        for (auto& s : socket) s->simulated_clock(now);
        int link[2];
        for (int i = 0; i < 2; ++i) link[i] = socket[i]->connect(kAccount[1 - i]);
        for (int n = 0; n < 4000; ++n) {
            Step();
            if (socket[0]->state(link[0]) == LinkState::kConnected && socket[1]->state(link[1]) == LinkState::kConnected) return true;
        }
        return false;
    }

    void Run(int steps) {
        for (int i = 0; i < steps; ++i) Step();
    }

    void Inject(int to, const std::vector<uint8_t>& bytes) { socket[to]->simulated_datagram(bytes.data(), bytes.size(), addr[1 - to]); }
};

void TestCommsRejectsDamagedDatagrams() {
    TappedPair pair;
    CHECK(pair.Connect());
    CHECK(pair.socket[0]->send_comms(TappedPair::kAccount[1], kCommsBody, 4));
    pair.Run(10);
    CHECK(pair.comms_sent[0].size() == 1 && pair.comms_sent[0][0].size() == 16);
    CHECK(pair.socket[1]->take_comms().size() == 1);
    const std::vector<uint8_t> good = pair.comms_sent[0][0];

    std::vector<uint8_t> bad_id = good, bad_slot = good, bad_version = good, longer = good, shorter = good, bad_tag = good;
    bad_id[14] = 8;
    bad_slot[13] = 4;
    bad_version[12] = 9;
    longer.push_back(0);
    shorter.pop_back();
    bad_tag[4] ^= 0xff;
    for (const auto& bytes : {bad_id, bad_slot, bad_version, longer, shorter, bad_tag}) pair.Inject(1, bytes);
    CHECK(pair.socket[1]->take_comms().empty());
    pair.Inject(1, good);
    CHECK(pair.socket[1]->take_comms().size() == 1);
}

// An older client takes the same datagram as noise: its transport state does not change.
void TestCommsIsIgnoredByTheLinkState() {
    TappedPair pair;
    CHECK(pair.Connect());
    CHECK(pair.socket[0]->send_comms(TappedPair::kAccount[1], kCommsBody, 4));
    pair.Run(100);
    CHECK(pair.socket[0]->state(pair.socket[0]->connect(TappedPair::kAccount[1])) == LinkState::kConnected);
    CHECK(pair.socket[1]->state(pair.socket[1]->connect(TappedPair::kAccount[0])) == LinkState::kConnected);
}

// 'DN' types 0x40..0x7f belong to third-party clients: dropped on receipt, so a peer that sends only those is silent to
// the link and the idle rule still ends it.
void TestThirdPartyTypesDoNotKeepTheLink() {
    TappedPair pair;
    CHECK(pair.Connect());
    CHECK(pair.socket[0]->send_comms(TappedPair::kAccount[1], kCommsBody, 4));
    pair.Run(10);
    CHECK(pair.comms_sent[0].size() == 1);
    if (pair.comms_sent[0].empty()) return;
    std::vector<uint8_t> extension = pair.comms_sent[0][0]; // the link's real tags
    const int link = pair.socket[1]->connect(TappedPair::kAccount[0]);
    int steps = 0;
    for (; steps < 2400 && pair.socket[1]->state(link) == LinkState::kConnected; ++steps) {
        std::erase_if(pair.flight, [](const auto& f) { return f.first == 1; });
        for (const uint8_t type : {0x40, 0x5a, 0x7f}) {
            extension[3] = type;
            pair.Inject(1, extension);
        }
        pair.Step();
    }
    // The last real packet is at most one ping interval old when the silence starts.
    constexpr int kIdleSteps = 10000 / 5, kPingSteps = 1000 / 5;
    CHECK(pair.socket[1]->state(link) == LinkState::kClosed);
    CHECK(steps > kIdleSteps - kPingSteps - 10 && steps <= kIdleSteps + 10);
    CHECK(pair.socket[1]->stats(link).end == LinkEnd::kIdleTimeout);
}

// A game busy in a cutscene, a loading screen or a save neither reads nor writes for 30 s: the socket's own loop keeps
// acknowledging and pinging, so the other end never sees silence and nothing is lost.
void TestPausedGameKeepsTheLink() {
    Network net(120, 0, 141);
    CHECK(net.Connect());
    net.Run(5000);
    const uint64_t generation = net.b().socket->pump_generation();
    net.b().game_paused = true;
    net.Run(30000);
    CHECK(!net.Closed() && !net.a().reached_degraded && !net.b().reached_degraded);
    CHECK(net.b().socket->pump_generation() > generation + 5000);
    CHECK(net.a().socket->stats(net.a().link).silence_ms < 1500);
    net.b().game_paused = false;
    net.Drain();
    PrintSim("game paused 30 s", net);
    CHECK(!Moved(net) && Intact(net));
}

// The peer's process stops (crash, hang, killed): direct and relay both fall silent at once. The relay is probed, never
// answers, and the link closes at the 10 s rule with its cause recorded; it is not kept alive.
void TestStoppedPeerTimesOut() {
    Network net(120, 0, 151);
    CHECK(net.Connect());
    net.Run(10000);
    const uint64_t stopped = net.now();
    net.b().frozen = true;
    while (!net.Closed() && net.now() - stopped < 15000) net.Run(Network::kTick);
    const LinkStats s = net.a().socket->stats(net.a().link);
    CHECK(net.Closed() && net.a().reached_critical && !Moved(net));
    CHECK(net.now() - stopped >= 9900 && net.now() - stopped <= 10500);
    CHECK(s.end == LinkEnd::kIdleTimeout && s.relay_probes >= 3 && s.relay_answers == 0);
    std::printf("SIM|%-22s|closed %llu ms after the peer stopped, %u relay probes unanswered\n", "peer process stopped",
                (unsigned long long)(net.now() - stopped), s.relay_probes);
}

// ---- Early Story session telemetry (net/session_watch.h) ----

constexpr uint64_t kGuestAccount = 7656119800001234ull, kHostAccount = 7656119800005678ull;

WatchSession StorySession(WatchRole role, int step, uint64_t generation) {
    WatchSession s;
    s.role = role;
    s.story = true;
    s.step = step;
    s.pump_generation = generation;
    return s;
}

WatchLink PeerLink(int id, LinkState state, LinkQuality quality = LinkQuality::kHealthy) {
    WatchLink link;
    link.peer = kHostAccount;
    link.link = id;
    link.state = state;
    link.stats.quality = quality;
    return link;
}

size_t Lines(const std::vector<std::string>& lines, const std::string& event) {
    return size_t(std::count_if(lines.begin(), lines.end(),
                                [&](const std::string& l) { return l.find("event=" + event + " ") != std::string::npos; }));
}

bool Has(const std::vector<std::string>& lines, const std::string& event, const std::string& field) {
    for (const std::string& l : lines)
        if (l.find("event=" + event + " ") != std::string::npos && l.find(field) != std::string::npos) return true;
    return false;
}

// Runs a healthy session frame by frame (16 ms) and collects every line.
struct WatchRun {
    SessionWatch watch;
    uint64_t now = 5000000, generation = 1;
    std::vector<std::string> lines;
    void Frames(int frames, const WatchSession& session, const std::vector<WatchLink>& links) {
        for (int i = 0; i < frames; ++i) {
            now += 16;
            WatchSession s = session;
            s.pump_generation = generation += 3;
            for (std::string& l : watch.Update(now, s, links)) lines.push_back(std::move(l));
        }
    }
    void Left(uint64_t after_ms, const std::string& why) {
        now += after_ms;
        for (std::string& l : watch.PeerLeft(now, kHostAccount, why)) lines.push_back(std::move(l));
    }
};

// A normal session through the step 5 -> 6 transition: one enter, one exit, nothing else; normal rooms say nothing.
void TestWatchQuietSession() {
    for (const WatchRole role : {WatchRole::kGuest, WatchRole::kHost}) {
        WatchRun run;
        const std::vector<WatchLink> links = {PeerLink(1, LinkState::kConnected)};
        run.Frames(600, StorySession(role, 5, 0), links);
        run.Frames(600, StorySession(role, 6, 0), links);
        run.Frames(4000, StorySession(role, 6, 0), links);
        CHECK(run.lines.size() == 2 && Lines(run.lines, "early_story_transition_enter") == 1);
        CHECK(Has(run.lines, "early_story_transition_enter", "step=6 transition=after_step_change from=5"));
        CHECK(Has(run.lines, "early_story_transition_exit", "result=session_kept"));
        CHECK(Has(run.lines, "early_story_transition_enter", role == WatchRole::kHost ? "role=host" : "role=guest"));
    }
    WatchRun normal;
    WatchSession room = StorySession(WatchRole::kGuest, 50, 0);
    room.story = false;
    WatchLink lost = PeerLink(1, LinkState::kClosed);
    lost.stats.end = LinkEnd::kIdleTimeout;
    normal.Frames(300, room, {PeerLink(1, LinkState::kConnected, LinkQuality::kCritical)});
    normal.Frames(300, room, {lost});
    CHECK(normal.lines.empty());
}

// The DCP-7G8RZV sequence on the guest: degraded, critical with the relay probed, closed at 10 s with the relay never
// answering; the lobby reports the host's seat lost 31 s later. Each event once, however many frames repeat it.
void TestWatchPeerStopped() {
    WatchRun run;
    const WatchSession session = StorySession(WatchRole::kGuest, 5, 0);
    run.Frames(300, session, {PeerLink(1, LinkState::kConnected)});
    WatchLink link = PeerLink(1, LinkState::kConnected, LinkQuality::kDegraded);
    link.stats.relay_probes = 1;
    link.stats.silence_ms = 2607;
    run.Frames(60, session, {link});
    link.stats.quality = LinkQuality::kCritical;
    link.stats.relay_probes = 3;
    link.stats.silence_ms = 3609;
    run.Frames(400, session, {link});
    link.state = LinkState::kClosed;
    link.stats.end = LinkEnd::kIdleTimeout;
    link.stats.relay_probes = 9;
    run.Frames(300, session, {link});
    CHECK(Lines(run.lines, "early_story_network_stall") == 1 && Has(run.lines, "early_story_network_stall", "silence=2-5s"));
    CHECK(Lines(run.lines, "early_story_relay_fallback_attempt") == 1);
    CHECK(Lines(run.lines, "early_story_peer_timeout") == 1);
    CHECK(Has(run.lines, "early_story_peer_timeout",
              "step=5 transition=steady transport=direct timeout=10s relay=never_answered local_lobby=up local_pump=alive"));
    CHECK(Has(run.lines, "early_story_relay_fallback_failed", "reason=never_answered probes=9"));
    CHECK(Lines(run.lines, "early_story_peer_closed") == 0 && Lines(run.lines, "early_story_session_recovered") == 0);
    run.Left(31000, "disconnect");
    CHECK(Has(run.lines, "early_story_peer_left", "why=peer_lobby_lost after_timeout=30-60s"));
    run.Left(1000, "disconnect");
    CHECK(Lines(run.lines, "early_story_peer_left") == 1);
}

// A stall that the relay rescues is reported as recovered; a later stall is a new episode.
void TestWatchRecoveredStall() {
    WatchRun run;
    const WatchSession session = StorySession(WatchRole::kHost, 5, 0);
    WatchLink link = PeerLink(1, LinkState::kConnected, LinkQuality::kCritical);
    link.stats.relay_probes = 2;
    link.stats.relay_answers = 1;
    run.Frames(120, session, {link});
    link.stats.moved_to_relay = true;
    link.stats.quality = LinkQuality::kRecovering;
    run.Frames(300, session, {link});
    link.stats.quality = LinkQuality::kHealthy;
    run.Frames(300, session, {link});
    CHECK(Lines(run.lines, "early_story_network_stall") == 1 && Lines(run.lines, "early_story_relay_fallback_attempt") == 1);
    CHECK(Has(run.lines, "early_story_session_recovered", "transport=relay via=relay"));
    link.stats.quality = LinkQuality::kCritical;
    run.Frames(60, session, {link});
    link.stats.quality = LinkQuality::kHealthy;
    run.Frames(60, session, {link});
    CHECK(Lines(run.lines, "early_story_network_stall") == 2 && Lines(run.lines, "early_story_session_recovered") == 2);
    CHECK(Lines(run.lines, "early_story_peer_timeout") == 0 && Lines(run.lines, "early_story_relay_fallback_failed") == 0);
}

// The host leaving on purpose closes with CLOSE from its game: reported as a close, never as a timeout.
void TestWatchIntentionalLeave() {
    WatchRun run;
    const WatchSession session = StorySession(WatchRole::kGuest, 6, 0);
    run.Frames(100, session, {PeerLink(1, LinkState::kConnected)});
    WatchLink link = PeerLink(1, LinkState::kClosed);
    link.stats.end = LinkEnd::kPeerGame;
    run.Frames(100, session, {link});
    run.Left(200, "leave");
    CHECK(Has(run.lines, "early_story_peer_closed", "reason=game") && Lines(run.lines, "early_story_peer_closed") == 1);
    CHECK(Lines(run.lines, "early_story_peer_timeout") == 0 && Lines(run.lines, "early_story_relay_fallback_failed") == 0);
    CHECK(Has(run.lines, "early_story_peer_left", "why=peer_left_room"));
    WatchLink socket_closed = PeerLink(2, LinkState::kClosed);
    socket_closed.stats.end = LinkEnd::kPeerSocket;
    run.Frames(10, session, {socket_closed});
    CHECK(Has(run.lines, "early_story_peer_closed", "reason=socket"));
}

// A timeout seen while our own lobby link or socket loop is down names the local side.
void TestWatchLocalCauses() {
    WatchRun run;
    WatchSession session = StorySession(WatchRole::kGuest, 5, 0);
    run.Frames(100, session, {PeerLink(1, LinkState::kConnected)});
    session.lobby_up = false;
    WatchLink link = PeerLink(1, LinkState::kClosed);
    link.stats.end = LinkEnd::kAckTimeout;
    run.Frames(1, session, {link});
    CHECK(Has(run.lines, "early_story_peer_timeout", "timeout=ack relay=none local_lobby=down local_pump=alive"));
    CHECK(Lines(run.lines, "early_story_relay_fallback_failed") == 0);

    SessionWatch watch;
    const WatchSession frozen = StorySession(WatchRole::kGuest, 5, 42);
    watch.Update(1000, frozen, {PeerLink(3, LinkState::kConnected)});
    watch.Update(2000, frozen, {PeerLink(3, LinkState::kConnected)});
    WatchLink stalled = PeerLink(3, LinkState::kClosed);
    stalled.stats.end = LinkEnd::kIdleTimeout;
    const std::vector<std::string> lines = watch.Update(3000, frozen, {stalled});
    CHECK(Has(lines, "early_story_peer_timeout", "local_pump=stalled"));
}

// A step change, then the link lost and the session left inside the transition: the exit says so.
void TestWatchTransitionLost() {
    WatchRun run;
    run.Frames(100, StorySession(WatchRole::kGuest, 5, 0), {PeerLink(1, LinkState::kConnected)});
    run.Frames(100, StorySession(WatchRole::kGuest, 6, 0), {PeerLink(1, LinkState::kConnected)});
    WatchLink link = PeerLink(1, LinkState::kClosed);
    link.stats.end = LinkEnd::kIdleTimeout;
    run.Frames(10, StorySession(WatchRole::kGuest, 6, 0), {link});
    CHECK(Has(run.lines, "early_story_peer_timeout", "transition=after_step_change"));
    WatchSession left = StorySession(WatchRole::kNone, -1, 0);
    left.story = false;
    run.Frames(10, left, {});
    CHECK(Lines(run.lines, "early_story_transition_exit") == 1 && Has(run.lines, "early_story_transition_exit", "result=link_lost"));
    // a reconnect of the same peer on a new link is watched afresh
    run.Frames(10, StorySession(WatchRole::kGuest, 6, 0), {PeerLink(2, LinkState::kConnected)});
    run.Frames(10, StorySession(WatchRole::kGuest, 6, 0), {PeerLink(2, LinkState::kConnected, LinkQuality::kCritical)});
    CHECK(Lines(run.lines, "early_story_network_stall") == 1 && Lines(run.lines, "early_story_peer_timeout") == 1);
}

// However often a flaky link stalls, each event logs at most kLinesPerEvent lines; the count keeps going.
void TestWatchRateLimit() {
    WatchRun run;
    const WatchSession session = StorySession(WatchRole::kGuest, 5, 0);
    for (int i = 0; i < 50; ++i) {
        run.Frames(3, session, {PeerLink(1, LinkState::kConnected, LinkQuality::kCritical)});
        run.Frames(3, session, {PeerLink(1, LinkState::kConnected)});
    }
    CHECK(Lines(run.lines, "early_story_network_stall") == size_t(SessionWatch::kLinesPerEvent));
    CHECK(run.watch.Count("early_story_network_stall") == 50);
    CHECK(Has(run.lines, "early_story_network_stall", "count=8 limit=reached"));
}

// Every line is `Early Story Online telemetry:` and known key=value fields: no address, account, room or name.
// Every line is `Early Story Online telemetry:` and known key=value fields: no address, account, room or name.
void CheckPrivateTelemetry(const std::vector<std::string>& lines) {
    static const std::set<std::string> kKeys = {"event", "role", "step", "transition", "transport", "silence", "timeout",
                                                "relay", "local_lobby", "local_pump", "reason", "probes", "via", "from",
                                                "result", "why", "after_timeout", "count", "limit"};
    const std::string prefix = "Early Story Online telemetry: ";
    for (const std::string& line : lines) {
        CHECK(line.rfind(prefix, 0) == 0);
        CHECK(line.find(std::to_string(kHostAccount)) == std::string::npos && line.find(std::to_string(kGuestAccount)) == std::string::npos);
        size_t digits = 0, longest = 0;
        for (const char c : line) {
            digits = std::isdigit(static_cast<unsigned char>(c)) ? digits + 1 : 0;
            longest = std::max(longest, digits);
        }
        CHECK(longest < 5);
        std::istringstream fields(line.substr(prefix.size()));
        for (std::string field; fields >> field;) {
            const size_t eq = field.find('=');
            CHECK(eq != std::string::npos && kKeys.count(field.substr(0, eq)));
            CHECK(field.find('.') == std::string::npos && field.find(':') == std::string::npos);
        }
    }
}

void TestWatchPayloadIsPrivate() {
    WatchRun run;
    WatchSession session = StorySession(WatchRole::kGuest, 5, 0);
    WatchLink link = PeerLink(1, LinkState::kConnected, LinkQuality::kCritical);
    link.peer = kHostAccount;
    link.stats.relay_probes = 4;
    link.stats.silence_ms = 6000;
    run.Frames(10, session, {link});
    run.Frames(10, StorySession(WatchRole::kGuest, 6, 0), {link});
    link.state = LinkState::kClosed;
    link.stats.end = LinkEnd::kIdleTimeout;
    run.Frames(10, StorySession(WatchRole::kGuest, 6, 0), {link});
    run.Left(30000, "disconnect");
    CHECK(run.lines.size() >= 6);
    CheckPrivateTelemetry(run.lines);
}

// ---- DCP-7G8RZV step5-step6 transition survives game pause and handles dead peer ----

// Redirects this process's stdout into a file until Take().
class StdoutCapture {
public:
    explicit StdoutCapture(const fs::path& file) : path_(file) {
        std::fflush(stdout);
        saved_ = dup(fileno(stdout));
        out_ = std::fopen(path_.string().c_str(), "w");
        if (out_) dup2(fileno(out_), fileno(stdout));
    }
    ~StdoutCapture() { Take(); }
    std::string Take() {
        if (saved_ < 0) return text_;
        std::fflush(stdout);
        dup2(saved_, fileno(stdout));
        ::close(saved_);
        saved_ = -1;
        if (out_) std::fclose(out_);
        std::ifstream in(path_, std::ios::binary);
        text_.assign(std::istreambuf_iterator<char>(in), {});
        return text_;
    }

private:
    fs::path path_;
    int saved_ = -1;
    FILE* out_ = nullptr;
    std::string text_;
};

size_t Occurrences(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

size_t FirstLine(const std::vector<std::string>& lines, const std::string& event) {
    for (size_t i = 0; i < lines.size(); ++i)
        if (lines[i].find("event=" + event + " ") != std::string::npos) return i;
    return std::string::npos;
}

// Both games in one process over the transport simulator (a: guest, b: host). The guest's game runs the real Early
// Story session and shadow-record code every frame; each game feeds its own SessionWatch the way the Matching2 pump does.
// The guest's game reacts to a closed link as the game does: it terminates the Rudp context and leaves the room, once.
class StoryTransition {
public:
    static constexpr int kGuestOwnStep = 1, kHostStep = 5, kHostNextStep = 6;
    static constexpr uint64_t kFrameMs = 15;

    struct Timeline {
        uint64_t degraded = 0, critical = 0, probed = 0, closed = 0, generation_at_close = 0;
    };

    Network net{120, 0, 171};
    int host_step = kHostStep;
    std::vector<std::string> guest_lines, host_lines;
    bool in_room = true;
    int room_leaves = 0, wrong_reads = 0, own_record_changes = 0, host_frames = 0;
    uint64_t max_guest_silence = 0;
    LinkStats final_stats;
    Timeline timeline;

    StoryTransition() : save_(0xa8 + EARLY_STORY_LOCAL_RECORDS * EARLY_STORY_RECORD_SIZE) {
        for (size_t i = 0; i < save_.size(); ++i) save_[i] = uint8_t(i * 7 + 3);
        Record()[EARLY_STORY_RECORD_STEP] = kGuestOwnStep;
    }

    // The guest has joined the host's story room at step 5 and the link is up and healthy.
    bool Start() {
        early_story_set_active(1);
        early_story_set_hosting(0);
        early_story_session_reset();
        if (!net.Connect()) return false;
        link_ = net.a().link;
        early_story_session_joined(0, kHostStep + 1);
        early_story_session_internal_update(kHostStep);
        Run(5000);
        return true;
    }

    // The host's step-5 Castle Gate event writes step 6 as it starts; the live state reaches the guest at once.
    void BeginTransition() {
        host_step = kHostNextStep;
        HostFrame();
        early_story_session_internal_update(kHostNextStep);
    }

    void Run(uint64_t ms) {
        const uint64_t until = net.now() + ms;
        while (net.now() < until) {
            net.Run(Network::kTick);
            Observe();
            if (net.now() < next_frame_) continue;
            next_frame_ = net.now() + kFrameMs;
            GuestFrame();
            if (!net.b().game_paused && !net.b().frozen) HostFrame();
        }
    }

    void RunUntilLeft(uint64_t limit_ms) {
        const uint64_t until = net.now() + limit_ms;
        while (in_room && net.now() < until) Run(kFrameMs);
    }

    int GuestSeesStep() { return GuestRead()[EARLY_STORY_RECORD_STEP]; }
    int GuestOwnRecordStep() { return Record()[EARLY_STORY_RECORD_STEP]; }
    bool GuestReadsOwnRecord() { return GuestRead() == Record(); }
    int link() const { return link_; }

private:
    uint8_t* Record() { return save_.data() + 0xa8; }

    const uint8_t* GuestRead() {
        GuestRegs regs;
        std::memset(&regs, 0, sizeof(regs));
        regs.rax = uint64_t(uintptr_t(save_.data()));
        early_story_selector_hook(&regs);
        return regs.skip ? reinterpret_cast<const uint8_t*>(uintptr_t(regs.rax)) : Record();
    }

    void Observe() {
        if (!in_room) return;
        const LinkStats s = net.a().socket->stats(link_);
        const uint64_t now = net.now();
        if (!timeline.degraded && s.quality != LinkQuality::kHealthy) timeline.degraded = now;
        if (!timeline.critical && s.quality == LinkQuality::kCritical) timeline.critical = now;
        if (!timeline.probed && s.relay_probes) timeline.probed = now;
        if (!timeline.closed && net.a().socket->state(link_) == LinkState::kClosed) {
            timeline.closed = now;
            timeline.generation_at_close = net.a().socket->pump_generation();
        }
    }

    void GuestFrame() {
        const uint8_t* seen = GuestRead();
        if (in_room && seen[EARLY_STORY_RECORD_STEP] != early_story_session_host_step()) ++wrong_reads;
        if (Record()[EARLY_STORY_RECORD_STEP] != kGuestOwnStep) ++own_record_changes;
        WatchSession session;
        session.role = early_story_session_role() == EARLY_STORY_ROLE_GUEST ? WatchRole::kGuest : WatchRole::kNone;
        session.story = in_room && early_story_story_room_guest();
        session.step = early_story_session_host_step();
        session.pump_generation = net.a().socket->pump_generation();
        std::vector<WatchLink> links;
        LinkState state = LinkState::kClosed;
        if (in_room) {
            state = net.a().socket->state(link_);
            final_stats = net.a().socket->stats(link_);
            max_guest_silence = std::max(max_guest_silence, final_stats.silence_ms);
            links.push_back({net.b().account, link_, state, final_stats});
        }
        for (std::string& line : guest_watch_.Update(net.now(), session, links)) guest_lines.push_back(std::move(line));
        if (in_room && state == LinkState::kClosed) Leave();
    }

    void Leave() {
        ++room_leaves;
        in_room = false;
        net.a().socket->close(link_);
        net.a().socket->forget_peer(net.b().account);
        early_story_session_reset();
    }

    void HostFrame() {
        ++host_frames;
        WatchSession session;
        session.role = WatchRole::kHost;
        session.story = true;
        session.step = host_step;
        session.pump_generation = net.b().socket->pump_generation();
        const WatchLink link{net.a().account, net.b().link, net.b().socket->state(net.b().link), net.b().socket->stats(net.b().link)};
        for (std::string& line : host_watch_.Update(net.now(), session, {link})) host_lines.push_back(std::move(line));
    }

    std::vector<uint8_t> save_;
    int link_ = -1;
    uint64_t next_frame_ = 0;
    SessionWatch guest_watch_, host_watch_;
};

const char kFollowingStepFive[] = "Early Story Online: following the host's story, step 5 (own step 1)";
const char kOwnStoryRestored[] = "Early Story Online: own story restored";

bool NetworkEventFree(const std::vector<std::string>& lines) {
    for (const char* event : {"early_story_network_stall", "early_story_relay_fallback_attempt", "early_story_peer_timeout",
                              "early_story_relay_fallback_failed", "early_story_peer_closed", "early_story_session_recovered",
                              "early_story_peer_left"})
        if (Lines(lines, event)) return false;
    return true;
}

// Phase A: the host's game is held for 30 s right after the step 5 -> 6 transition starts (cutscene, loading, save).
void TestStoryTransitionSurvivesHostGamePause(const fs::path& base) {
    StoryTransition sc;
    StdoutCapture capture(base / "dcp-7g8rzv-phase-a.log");
    CHECK(sc.Start());
    CHECK(sc.GuestSeesStep() == StoryTransition::kHostStep && sc.GuestOwnRecordStep() == StoryTransition::kGuestOwnStep);
    sc.BeginTransition();
    const uint64_t host_generation = sc.net.b().socket->pump_generation();
    const int host_frames = sc.host_frames;
    sc.net.b().game_paused = true;
    sc.Run(30000);
    CHECK(sc.host_frames == host_frames && sc.net.b().socket->pump_generation() > host_generation + 5000);
    CHECK(sc.in_room && !sc.net.Closed() && sc.max_guest_silence < 1500);
    CHECK(!sc.net.a().reached_degraded && !sc.net.b().reached_degraded);
    CHECK(sc.final_stats.relay_probes == 0 && sc.final_stats.end == LinkEnd::kOpen && !sc.final_stats.moved_to_relay);
    sc.net.b().game_paused = false;
    sc.Run(40000);
    CHECK(sc.in_room && sc.room_leaves == 0 && !sc.net.Closed() && !Moved(sc.net));
    CHECK(sc.net.a().socket->connect(sc.net.b().account) == sc.link() && sc.net.b().socket->connect(sc.net.a().account) == sc.net.b().link);
    CHECK(sc.host_step == StoryTransition::kHostNextStep && early_story_session_host_step() == StoryTransition::kHostNextStep);
    CHECK(sc.GuestSeesStep() == StoryTransition::kHostNextStep && early_story_visiting());
    CHECK(sc.GuestOwnRecordStep() == StoryTransition::kGuestOwnStep && sc.own_record_changes == 0 && sc.wrong_reads == 0);
    CHECK(sc.net.a().closes_sent == 0 && sc.net.b().closes_sent == 0);
    sc.net.Drain();
    CHECK(Intact(sc.net));
    const std::string log = capture.Take();
    CHECK(Occurrences(log, kFollowingStepFive) == 1 && Occurrences(log, kOwnStoryRestored) == 0);
    for (const std::vector<std::string>* lines : {&sc.guest_lines, &sc.host_lines}) {
        CHECK(lines->size() == 2 && NetworkEventFree(*lines));
        CHECK(Has(*lines, "early_story_transition_enter", "step=6 transition=after_step_change from=5"));
        CHECK(Has(*lines, "early_story_transition_exit", "result=session_kept"));
        CheckPrivateTelemetry(*lines);
    }
    CHECK(Has(sc.guest_lines, "early_story_transition_enter", "role=guest") && Has(sc.host_lines, "early_story_transition_enter", "role=host"));
    early_story_session_reset();
    sc.GuestSeesStep();
    std::printf("SIM|%-22s|host game held 30 s in the step 5 -> 6 transition: link healthy, max guest rx silence %llu ms\n",
                "DCP-7G8RZV phase A", (unsigned long long)sc.max_guest_silence);
}

// Phase B: from the same transition, the host's process stops (no CLOSE): the reporter's sequence on the guest.
void TestStoryTransitionHandlesDeadHost(const fs::path& base) {
    StoryTransition sc;
    StdoutCapture capture(base / "dcp-7g8rzv-phase-b.log");
    CHECK(sc.Start());
    sc.BeginTransition();
    sc.Run(2000);
    const uint64_t stopped = sc.net.now();
    const uint64_t guest_generation = sc.net.a().socket->pump_generation();
    sc.net.b().frozen = true;
    sc.RunUntilLeft(15000);
    const StoryTransition::Timeline& t = sc.timeline;
    CHECK(t.probed > stopped && t.degraded > stopped && t.critical >= t.degraded && t.closed > t.critical);
    CHECK(t.probed <= t.critical);
    CHECK(t.closed - t.critical >= 5000);
    CHECK(t.closed - stopped >= 9900 && t.closed - stopped <= 10500);
    CHECK(t.generation_at_close > guest_generation + 1500);
    CHECK(sc.final_stats.end == LinkEnd::kIdleTimeout && sc.final_stats.relay_probes >= 3 && sc.final_stats.relay_answers == 0);
    CHECK(!sc.final_stats.moved_to_relay);
    CHECK(sc.room_leaves == 1 && !sc.in_room);
    CHECK(sc.net.a().closes_sent == 0 && sc.net.b().closes_sent == 0);
    // the game's teardown paths running again change nothing
    sc.net.a().socket->close(sc.link());
    early_story_session_reset();
    sc.Run(2000);
    CHECK(sc.room_leaves == 1 && sc.net.a().closes_sent == 0);
    CHECK(sc.net.a().socket->state(sc.link()) == LinkState::kClosed && sc.net.a().socket->peer_at(sc.net.b().addr) == 0);
    CHECK(sc.net.a().socket->connect(sc.net.b().account) == -1);
    CHECK(sc.GuestReadsOwnRecord() && sc.GuestOwnRecordStep() == StoryTransition::kGuestOwnStep && sc.own_record_changes == 0);
    CHECK(sc.wrong_reads == 0 && early_story_session_role() == EARLY_STORY_ROLE_NONE && !early_story_visiting());
    const std::string log = capture.Take();
    CHECK(Occurrences(log, kFollowingStepFive) == 1 && Occurrences(log, kOwnStoryRestored) == 1);
    CHECK(Occurrences(log, "relay fallback failed: the relay never answered") == 1);

    const std::vector<std::string>& g = sc.guest_lines;
    const size_t enter = FirstLine(g, "early_story_transition_enter"), stall = FirstLine(g, "early_story_network_stall"),
                 attempt = FirstLine(g, "early_story_relay_fallback_attempt"), timeout = FirstLine(g, "early_story_peer_timeout"),
                 failed = FirstLine(g, "early_story_relay_fallback_failed"), exit = FirstLine(g, "early_story_transition_exit");
    CHECK(enter < stall && stall < attempt && attempt < timeout && timeout < failed && failed < exit && exit != std::string::npos);
    for (const char* event : {"early_story_transition_enter", "early_story_network_stall", "early_story_relay_fallback_attempt",
                              "early_story_peer_timeout", "early_story_relay_fallback_failed", "early_story_transition_exit"})
        CHECK(Lines(g, event) == 1);
    CHECK(Has(g, "early_story_peer_timeout",
              "role=guest step=6 transition=after_step_change transport=direct timeout=10s relay=never_answered local_lobby=up local_pump=alive"));
    CHECK(Has(g, "early_story_relay_fallback_failed", "reason=never_answered"));
    CHECK(Has(g, "early_story_transition_exit", "result=link_lost"));
    CHECK(Lines(g, "early_story_peer_closed") == 0 && Lines(g, "early_story_session_recovered") == 0);
    CHECK(Lines(sc.host_lines, "early_story_network_stall") == 0 && Lines(sc.host_lines, "early_story_peer_timeout") == 0);
    CheckPrivateTelemetry(g);
    CheckPrivateTelemetry(sc.host_lines);
    std::printf("SIM|%-22s|host stopped: probe +%llu ms, degraded +%llu ms, critical +%llu ms, closed +%llu ms, %u probes "
                "unanswered\n",
                "DCP-7G8RZV phase B", (unsigned long long)(t.probed - stopped), (unsigned long long)(t.degraded - stopped),
                (unsigned long long)(t.critical - stopped), (unsigned long long)(t.closed - stopped), sc.final_stats.relay_probes);
}

// A relay-backed socket whose last owner is the relay ends: replacing it sends its CLOSE through those same ends.
void TestRelayEndsReleaseOutsideTheLock() {
    constexpr uint32_t kToken = 0x5a5a1234;
    constexpr uint64_t kUs = 1001, kPeer = 2002;
    constexpr uint16_t kUsMember = 0x10, kPeerMember = 0x20;
    // Before the sockets: their destructors still send CLOSE into these.
    std::deque<std::vector<uint8_t>> to_peer, to_us;
    std::atomic<int> closes{0};
    PeerSocket::Options options;
    options.simulated_network = [](const Endpoint&, const uint8_t*, size_t) {};
    std::shared_ptr<PeerSocket> us(PeerSocket::open(options, nullptr));
    std::shared_ptr<PeerSocket> peer(PeerSocket::open(options, nullptr));
    auto* ends = new RelayEnds; // leaked if the release deadlocks: a blocked thread still uses it
    auto rewrite = [](const std::vector<uint8_t>& frame, uint16_t from) {
        const auto decoded = decode_relay_frame(frame.data(), frame.size());
        return decoded ? encode_relay_frame(decoded->token, from, decoded->seq, decoded->payload.data(), decoded->payload.size())
                       : std::vector<uint8_t>{};
    };
    const RelayEnds::Forward forward = [&](std::vector<uint8_t>&& frame) {
        const auto decoded = decode_relay_frame(frame.data(), frame.size());
        if (decoded && decoded->payload.size() >= 4 && decoded->payload[3] == 7) ++closes;
        to_peer.push_back(std::move(frame));
        return true;
    };
    ends->Set(forward, us);
    RoomKey key{};
    key[0] = 0x5a;
    us->set_room(key, kUs);
    peer->set_room(key, kPeer);
    us->set_peer(kPeer, {}, kPeerMember);
    peer->set_peer(kUs, {}, kUsMember);
    us->enable_relay(kToken, [ends](std::vector<uint8_t>&& frame) { return ends->Send(std::move(frame)); });
    peer->enable_relay(kToken, [&](std::vector<uint8_t>&& frame) {
        to_us.push_back(std::move(frame));
        return true;
    });
    const int link = us->connect(kPeer);
    for (uint64_t now = 1000; now < 6000 && us->state(link) != LinkState::kConnected; now += 5) {
        us->simulated_clock(now);
        peer->simulated_clock(now);
        us->simulated_tick();
        peer->simulated_tick();
        while (!to_peer.empty()) {
            const std::vector<uint8_t> frame = rewrite(to_peer.front(), kUsMember);
            to_peer.pop_front();
            peer->deliver_relay(frame.data(), frame.size());
        }
        while (!to_us.empty()) {
            const std::vector<uint8_t> frame = rewrite(to_us.front(), kPeerMember);
            to_us.pop_front();
            ends->Deliver(frame.data(), frame.size());
        }
    }
    CHECK(us->state(link) == LinkState::kConnected && us->path(link) == LinkPath::kRelay);
    us.reset();
    std::atomic<bool> released{false};
    std::thread replace([&] {
        ends->Set(forward, nullptr);
        released = true;
    });
    for (int i = 0; i < 500 && !released; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(released);
    if (!released) {
        replace.detach();
        return;
    }
    replace.join();
    CHECK(closes >= 1);
    delete ends;
}

} // namespace

int main(int argc, char** argv) {
    g_only.assign(argv + 1, argv + argc);
    if (!sockets_ready()) {
        std::printf("FAILED: no sockets\n");
        return 1;
    }
    const RunRoot root;
    if (root.path.empty()) {
        std::printf("FAILED: no private temporary directory\n");
        return 1;
    }
    const fs::path& base = root.path;
    const char* lobby = std::getenv("DCP_TEST_LOBBY");
    const bool lobby_set = lobby && *lobby;
    Group("foundations", [&] {
        TestJson();
        TestCrypto();
        TestIdentity(base);
        TestConfig();
        TestOnlineVersion();
        TestAddresses();
        TestStun();
        TestSecondInstancePort();
    });
    Group("address-classification", TestAddressText);
    Group("endpoint-selection", [&] {
        TestEndpointChoice();
        TestSharedAddressKeepsPeersApart();
    });
    Group("stun-mapping", TestStunMapping);
    Group("connection-test", [&] {
        TestConnectionSummary();
        TestConnectionTestSocket();
        TestWorstRtt();
    });
    Group("direct", [&] {
        TestPeerLink(0);
        TestPeerLink(15);
        TestPeerRefusesWrongRoom();
        TestRelayLeavesDirectAlone();
        TestDirectStillWinsAfterTheRelayWindow();
        TestTimeoutsAreUnchanged();
    });
    Group("relay-codec", [&] {
        TestRelayFrame();
        TestRelayRefusesForeignFrames();
    });
    Group("relay-fallback", [&] {
        TestRelayWindowAndDirectCadence();
        TestNewEndpointGetsTheHeadStart();
        TestRelayTakesOverWhenDirectIsSilent();
        TestMixedRoomPicksAPathPerPeer();
        TestRelayOnlyPeerConnectsAtOnce();
        TestDirectHeadStartSurvivesRelayOnlyNeighbour();
        TestRelayOnlyLinkTakesDirectWhenItAppears();
        TestRelayOnlyPeersStaySeparate();
        TestRelayEndpointNeverMapsToAnotherPeer();
        TestRelayKeepsDatagramsIntact();
    });
    Group("failure-paths", [&] {
        TestNoRelayKeepsTheDirectTimeout();
        TestRelayOnlyPeerFailsAtTheTimeout();
        TestRelayRefusalFailsLikeDirectOnly();
        TestRelayLossAfterConnectionEndsTheLink();
        TestRelayDoesNotBypassTheRoomKey();
    });
    Group("transport-quality", [&] {
        TestSlowPathIsMeasured();
        TestRttRiseIsFollowed();
        TestHighLatencyModestLoss();
        TestLossNotLatencyDegrades();
        TestHighLatencySustainedLoss();
        TestShortOutageStaysDirect();
        TestLongerOutageSurvives();
        TestDeadDirectMovesToRelay();
        TestRelayIsKeptAfterTheMove();
        TestNoRelayKeepsTheIdleTimeout();
        TestGameCloseReachesThePeer();
        TestLobbyDropLeavesDirectAlone();
        TestFallbackAfterLobbyResume();
        TestRelayStaysInsideTheLobbyBudget();
        TestPausedGameKeepsTheLink();
        TestStoppedPeerTimesOut();
        TestTransportMatrix();
    });
    Group("session-watch", [&] {
        TestWatchQuietSession();
        TestWatchPeerStopped();
        TestWatchRecoveredStall();
        TestWatchIntentionalLeave();
        TestWatchLocalCauses();
        TestWatchTransitionLost();
        TestWatchRateLimit();
        TestWatchPayloadIsPrivate();
    });
    // DCP-7G8RZV step5-step6 transition survives game pause and handles dead peer, with the neighbouring paths it must
    // leave unchanged (relay rescue, deliberate close).
    Group("early-story-session", [&] {
        TestStoryTransitionSurvivesHostGamePause(base);
        TestStoryTransitionHandlesDeadHost(base);
        TestRelayEndsReleaseOutsideTheLock();
        TestDeadDirectMovesToRelay();
        TestGameCloseReachesThePeer();
        TestWatchIntentionalLeave();
    });
    Group("protocol", [&] { TestRelayCompatibilityMatrix(); });
    Group("comms", [&] {
        TestCommsDelivery();
        TestCommsQueueIsBounded();
        TestCommsOverTheRelay();
        TestCommsRejectsDamagedDatagrams();
        TestCommsIsIgnoredByTheLinkState();
        TestThirdPartyTypesDoNotKeepTheLink();
    });
    Group("linux-parity", [&] {
        TestSystemCaBundle();
        TestLinuxParity();
    });
    if (lobby_set) {
        Group("lobby-binary", [&] {
            TestLobby(base);
            TestLobbyRelay(base);
        });
    } else if (g_only.empty()) {
        std::printf("GROUP|lobby-binary|SKIPPED|DCP_TEST_LOBBY is not set\n");
    }
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures ? 1 : 0;
}
