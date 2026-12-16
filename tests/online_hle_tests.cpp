// The game's side of online play without the game: this test calls the Matching2, libSceNet and libSceRudp entry
// points the way DcNetMatching and RudpMgr do (request structs, callbacks pumped like sceNpCheckCallback), while a
// second player joins through the lobby protocol and connects over UDP. Needs DCP_TEST_LOBBY=ws://127.0.0.1:<port>/
// pointing at a running development lobby (server/lobby/local/server.js).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <thread>
#include <vector>

#include "appearance_session.h"
#include "boss_battle_online.h"
#include "early_story_session.h"
#include "fake_stun.h"
#include "guest_hook.h"
#include "net/lobby_link.h"
#include "net/online_version.h"
#include "net/peer_socket.h"
#include "runtime_online.h"

#define SYSV __attribute__((sysv_abi))

namespace fs = std::filesystem;
using namespace dcp;

std::vector<uint8_t> g_remote_combat;
uint16_t g_remote_combat_from = 0;
extern "C" void combat_remote_internal_update(uint16_t from, const uint8_t* data, size_t size) {
    g_remote_combat.assign(data, data + size);
    g_remote_combat_from = from;
}

namespace {

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

online::Settings g_settings;

template <class T> T Rd(const void* p, size_t offset) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + offset, sizeof(v));
    return v;
}
template <class T> void Wr(void* p, size_t offset, T v) { std::memcpy(static_cast<uint8_t*>(p) + offset, &v, sizeof(v)); }

template <class F> F Fn(const char* name) {
    uintptr_t f = online::matching2_export(name);
    if (!f) f = online::rudp_export(name);
    if (!f) std::printf("missing export %s\n", name);
    return reinterpret_cast<F>(f);
}

struct Seen {
    std::vector<std::pair<uint16_t, int32_t>> context;
    struct Request {
        uint32_t id;
        uint16_t event;
        int32_t error;
        std::vector<uint8_t> copy; // what the test read from the data during the callback
        uint64_t room = 0;
        uint16_t me = 0, first_member = 0, slots = 0;
        int32_t count = 0;
        std::vector<uint16_t> internal_ids; // the room's internal attributes the game was given
    };
    std::vector<Request> requests;
    struct Room {
        uint16_t event;
        uint16_t member = 0, prev = 0, next = 0;
        std::string name;
        uint32_t flags = 0;
        std::vector<std::pair<uint16_t, std::vector<uint8_t>>> attrs; // 0x1106
    };
    std::vector<Room> rooms;
    std::vector<std::pair<uint16_t, uint16_t>> signals; // member, event
} g_seen;

SYSV void OnContext(uint16_t ctx, uint16_t event, uint8_t cause, int32_t error, void* arg) {
    (void)ctx, (void)cause, (void)arg;
    g_seen.context.push_back({event, error});
}

SYSV void OnRequest(uint16_t ctx, uint32_t id, uint16_t event, int32_t error, const void* data, void* arg) {
    (void)ctx, (void)arg;
    Seen::Request r;
    r.id = id, r.event = event, r.error = error;
    if (data && !error && (event == 0x0101 || event == 0x0102)) {
        const uint8_t* internal = Rd<const uint8_t*>(data, 0);
        r.room = Rd<uint64_t>(internal, 0x18);
        r.slots = Rd<uint16_t>(internal, 0xa);
        r.first_member = Rd<uint16_t>(Rd<const uint8_t*>(data, 8), 0x38);
        r.me = Rd<uint16_t>(Rd<const uint8_t*>(data, 0x18), 0x38);
        const uint8_t* attrs = Rd<const uint8_t*>(internal, 0x48);
        if (attrs && Rd<uint32_t>(internal, 0x50)) {
            const uint8_t* bytes = Rd<const uint8_t*>(attrs, 0x18);
            r.copy.assign(bytes, bytes + Rd<uint64_t>(attrs, 0x20));
        }
        for (uint32_t i = 0; attrs && i < Rd<uint32_t>(internal, 0x50); ++i) r.internal_ids.push_back(Rd<uint16_t>(attrs + i * 0x28, 0x10));
    }
    if (data && !error && event == 0x0002) r.count = Rd<int32_t>(data, 8);
    if (data && !error && event == 0x0106) {
        r.count = Rd<int32_t>(data, 8);
        const uint8_t* room = Rd<const uint8_t*>(data, 0x10);
        if (room) {
            r.room = Rd<uint64_t>(room, 0x20);
            const uint8_t* ints = Rd<const uint8_t*>(room, 0x78);
            r.copy.assign(ints, ints + 64);
        }
    }
    g_seen.requests.push_back(std::move(r));
}

SYSV void OnRoom(uint16_t ctx, uint64_t room, uint16_t event, const void* data, void* arg) {
    (void)ctx, (void)room, (void)arg;
    Seen::Room r;
    r.event = event;
    if ((event == 0x8101 || event == 0x8102) && data) {
        const uint8_t* member = Rd<const uint8_t*>(data, 0);
        r.member = Rd<uint16_t>(member, 0x38);
        r.name = reinterpret_cast<const char*>(member + 0x20);
    }
    if (event == 0x1105 && data) r.prev = Rd<uint16_t>(data, 0), r.next = Rd<uint16_t>(data, 2);
    if (event == 0x1106 && data) {
        r.flags = Rd<uint32_t>(Rd<const uint8_t*>(data, 8), 0);
        const uint8_t* pointers = Rd<const uint8_t*>(data, 0x38);
        for (uint64_t i = 0; pointers && i < Rd<uint64_t>(data, 0x40); ++i) {
            const uint8_t* attr = Rd<const uint8_t*>(pointers, size_t(i * 8));
            const uint8_t* bytes = Rd<const uint8_t*>(attr, 0x18);
            r.attrs.push_back({Rd<uint16_t>(attr, 0x10), std::vector<uint8_t>(bytes, bytes + Rd<uint64_t>(attr, 0x20))});
        }
    }
    g_seen.rooms.push_back(r);
}

SYSV void OnSignal(uint16_t ctx, uint64_t room, uint16_t member, uint16_t event, int32_t error, void* arg) {
    (void)ctx, (void)room, (void)error, (void)arg;
    g_seen.signals.push_back({member, event});
}

// The character integrity source the game registers: it may read files and wait for a file lock, so the port must never
// call it with its own lock held. It asks for that lock from another thread and counts the calls where it was held.
std::atomic<int> g_integrity_calls{0}, g_integrity_under_lock{0}, g_integrity_from_main{0};
std::thread::id g_main_thread;
int IntegrityProbe() {
    ++g_integrity_calls;
    if (std::this_thread::get_id() == g_main_thread) ++g_integrity_from_main;
    auto reached = std::make_shared<std::atomic<bool>>(false);
    std::thread([reached] {
        online::room_view();
        *reached = true;
    }).detach();
    for (int i = 0; i < 200 && !*reached; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!*reached) ++g_integrity_under_lock;
    return 0;
}

bool PumpUntil(const std::function<bool()>& done, int timeout_ms = 8000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        online::pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    return done();
}

const Seen::Request* RequestById(uint32_t id) {
    for (const auto& r : g_seen.requests)
        if (r.id == id) return &r;
    return nullptr;
}

const uint32_t kLoopback = net::parse_ip("127.0.0.1");

// A directory of this run's own under the system temporary folder, never one a previous or parallel run left: a folder
// that cannot be removed (a file still open) must not stop the tests. Empty when none could be made.
fs::path RunDirectory(const char* prefix) {
    std::error_code ec;
    const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(ec), ec);
    if (ec || temp.empty() || temp == temp.root_path()) return {};
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        char name[64];
        std::snprintf(name, sizeof(name), "%s-%08x%08x", prefix, random(), random());
        const fs::path dir = temp / name;
        if (fs::create_directory(dir, ec) && !ec) return dir;
    }
    return {};
}

// Removes only a directory RunDirectory made: directly under the temporary folder and named with that prefix.
void RemoveRunDirectory(const fs::path& dir, const char* prefix) {
    std::error_code ec;
    const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(ec), ec);
    const fs::path canonical = fs::weakly_canonical(dir, ec);
    const std::string name = canonical.filename().string();
    if (ec || dir.empty() || canonical.parent_path() != temp || name.rfind(std::string(prefix) + "-", 0) != 0) return;
    fs::remove_all(canonical, ec);
}

struct RunFolder {
    const char* prefix;
    fs::path path = RunDirectory(prefix);
    ~RunFolder() { RemoveRunDirectory(path, prefix); }
};

void UseHost(const std::string& lobby, const fs::path& base) {
    g_settings.enabled = true;
    g_settings.config.lobby = lobby;
    g_settings.config.upnp = false;
    g_settings.config.stun = "off";
    g_settings.config.bind_ip = kLoopback;
    g_settings.identity = net::load_identity(base / "host");
    g_settings.name = "HostA";
    g_settings.game = "HLE-TEST";
}

} // namespace

namespace dcp::online {
const Settings& settings() { return g_settings; }
} // namespace dcp::online

namespace {

using Init = int32_t SYSV (*)(const void*);
using CreateContext = int32_t SYSV (*)(const void*, uint16_t*);
using RegisterCtx = int32_t SYSV (*)(void*, void*);
using Start = int32_t SYSV (*)(uint16_t, uint64_t);
using Stop = int32_t SYSV (*)(uint16_t);
using Request = int32_t SYSV (*)(uint16_t, const void*, const void*, uint32_t*);
using Socket = int32_t SYSV (*)(const char*, int32_t, int32_t, int32_t);
using Bind = int32_t SYSV (*)(int32_t, const uint8_t*, uint32_t);
using Close = int32_t SYSV (*)(int32_t);

int32_t BindP2pSocket() {
    const int32_t sock = Fn<Socket>("sceNetSocket")("RUDP_NetId", 2, 6, 0);
    uint8_t local[16] = {0x10, 2};
    Wr<uint16_t>(local, 8, uint16_t(0x2912));
    CHECK(sock > 0 && Fn<Bind>("sceNetBind")(sock, local, 16) == 0);
    return sock;
}

std::string StunList(uint16_t port) {
    const std::string server = "127.0.0.1:" + std::to_string(port);
    return server + "," + server + "," + server;
}

// The path a public lobby takes, which a loopback lobby never reaches: the lobby treats this client as coming from
// `observed` and a stand-in answers STUN with a public address, `udp_ip` when UDP takes another path. Peers are told that
// address but nothing dials it: every socket here is bound to loopback.
int RunEndpointScenario(const std::string& lobby_root, const std::string& observed, const std::string& udp_ip) {
    const std::string lobby = lobby_root + "?observed=" + observed;
    const RunFolder folder{"dcp-online-endpoint-tests"};
    if (folder.path.empty()) {
        std::printf("FAILED: no temporary folder of its own\n");
        return 1;
    }
    const fs::path& base = folder.path;
    UseHost(lobby, base);

    net::LobbySession probe;
    net::Json seen;
    std::string error;
    const bool opened = probe.open(lobby, net::hello_body(g_settings.identity, "HostA", "HLE-TEST", false), &seen, &error);
    probe.close();
    if (!opened || seen["ip"].as_string() != observed) {
        std::printf("GROUP|endpoint-path|SKIPPED|the lobby was not started with --test-observed-address\n");
        return 0;
    }

    uint16_t ctx = 0;
    CHECK(Fn<Init>("sceNpMatching2Initialize")(nullptr) == 0);
    CHECK(Fn<CreateContext>("sceNpMatching2CreateContextA")(nullptr, &ctx) == 0);
    Fn<RegisterCtx>("sceNpMatching2RegisterContextCallback")(reinterpret_cast<void*>(&OnContext), nullptr);
    CHECK(Fn<Start>("sceNpMatching2ContextStart")(ctx, 0) == 0);
    CHECK(PumpUntil([] { return !g_seen.context.empty(); }));
    void* opt[2] = {reinterpret_cast<void*>(&OnRequest), nullptr};
    uint8_t create[0xc0] = {};
    Wr<uint16_t>(create, 0, 4);
    Wr<uint32_t>(create, 8, 0x86000000u);
    Wr<uint32_t>(create, 0xc, 1);
    uint32_t created = 0;
    CHECK(Fn<Request>("sceNpMatching2CreateJoinRoomA")(ctx, create, opt, &created) == 0);
    CHECK(PumpUntil([&] { return RequestById(created); }));
    const Seen::Request* room = RequestById(created);
    CHECK(room && room->error == 0);
    if (!room || room->error) return 1;
    const uint64_t room_id = room->room;

    const net::Identity guest_id = net::load_identity(base / "guest");
    net::LobbyLink::Options link_options;
    link_options.url = lobby_root;
    link_options.hello = [&] { return net::hello_body(guest_id, "GuestB", "HLE-TEST", true); };
    net::LobbyLink guest(link_options);
    guest.start();
    std::vector<net::LobbyMessage> inbox;
    auto next = [&](const std::function<bool(const net::LobbyMessage&)>& match) -> std::optional<net::LobbyMessage> {
        std::optional<net::LobbyMessage> found;
        PumpUntil([&] {
            net::LobbyMessage m;
            while (guest.poll(m)) inbox.push_back(std::move(m));
            const auto hit = std::find_if(inbox.begin(), inbox.end(), match);
            if (hit == inbox.end()) return false;
            found = std::move(*hit);
            inbox.erase(hit);
            return true;
        }, 12000);
        return found;
    };
    CHECK(next([](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kUp; }));
    net::socket_t listener = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const sockaddr_in any = net::to_sockaddr({net::parse_ip("127.0.0.1"), 0});
    CHECK(bind(listener, reinterpret_cast<const sockaddr*>(&any), sizeof(any)) == 0 && net::set_nonblocking(listener));
    sockaddr_in listening{};
    socklen_t length = sizeof(listening);
    getsockname(listener, reinterpret_cast<sockaddr*>(&listening), &length);
    auto punched = [&] {
        uint8_t data[64];
        bool found = false;
        for (int n; (n = int(recv(listener, reinterpret_cast<char*>(data), sizeof(data), 0))) > 0;)
            found = found || (n == 12 && data[0] == 'D' && data[1] == 'N' && data[3] == 8);
        return found;
    };
    net::Json udp = net::Json::Object();
    udp.set("port", int64_t(ntohs(listening.sin_port)));
    guest.request("udp", udp);
    auto join_guest = [&] {
        net::Json join = net::Json::Object();
        join.set("room", net::u64_text(room_id));
        const uint32_t seq = guest.request("room.join", join);
        auto joined = next([&](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kResponse && m.seq == seq; });
        CHECK(joined && joined->code == "ok");
    };
    auto expect_peer = [&](const std::string& ip, uint16_t port) {
        auto peer = next([](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kEvent && m.event == "peer"; });
        CHECK(peer && peer->body["member"].as_int() == 0x10 && peer->body["ip"].as_string() == ip && peer->body["port"].as_int() == port);
        CHECK(peer && peer->body["lan"].items().empty());
    };

    const bool ipv6 = observed.find(':') != std::string::npos;
    const std::string public_ip = !udp_ip.empty() ? udp_ip : ipv6 ? "198.51.100.25" : observed;
    if (ipv6 || !udp_ip.empty()) {
        net::FakeStun late({net::parse_ip(public_ip), 41000}, 6000);
        g_settings.config.stun = StunList(late.port());
        const auto bound = std::chrono::steady_clock::now();
        const int32_t sock = BindP2pSocket();
        join_guest();
        CHECK(online::peer_socket() != nullptr);
        expect_peer(observed, online::peer_socket() ? online::peer_socket()->port() : 0);
        CHECK(std::chrono::steady_clock::now() - bound >= std::chrono::milliseconds(4500));
        CHECK(!ipv6 || net::signaling_endpoint({net::parse_ip(observed), 3658}, 0x10) == net::relay_endpoint(0x10));
        expect_peer(public_ip, 41000);
        CHECK(Fn<Close>("sceNetSocketClose")(sock) == 0);
    }
    const uint16_t quick_port = udp_ip.empty() ? 41001 : 59547;
    net::FakeStun quick({net::parse_ip(public_ip), quick_port});
    g_settings.config.stun = StunList(quick.port());
    punched();
    const auto bound = std::chrono::steady_clock::now();
    const int32_t sock = BindP2pSocket();
    if (!ipv6 && udp_ip.empty()) join_guest();
    else CHECK(PumpUntil(punched, 1000)); // a guest known before the bind is let in at once
    expect_peer(public_ip, quick_port);
    CHECK(std::chrono::steady_clock::now() - bound < std::chrono::milliseconds(4000));

    CHECK(Fn<Close>("sceNetSocketClose")(sock) == 0);
    CHECK(Fn<Stop>("sceNpMatching2ContextStop")(ctx) == 0);
    PumpUntil([] { return false; }, 100);
    guest.stop();
    net::close_socket(listener);
    std::printf("GROUP|endpoint-path|%s\n", g_failures ? "FAIL" : "PASS");
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures ? 1 : 0;
}

// Another player speaking the lobby protocol itself, with story session support; waiting on it pumps the runtime.
class RawPlayer {
public:
    RawPlayer(const std::string& url, const fs::path& base, const std::string& name, bool boss_capable = true,
              bool appearance = false, bool combat_room = false) {
        const net::Identity id = net::load_identity(base / name);
        net::LobbyLink::Options options;
        options.url = url;
        options.hello = [id, name, boss_capable, appearance, combat_room] {
            net::Json hello = net::hello_body(id, name, "HLE-TEST", true);
            hello.set("story_session", true);
            if (boss_capable) hello.set("boss_battle_session", true);
            if (appearance) hello.set("appearance", true);
            if (combat_room) hello.set("combat_room", true);
            return hello;
        };
        link_ = std::make_unique<net::LobbyLink>(std::move(options));
        link_->start();
        CHECK(Next([](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kUp; }));
    }

    std::optional<net::LobbyMessage> Next(const std::function<bool(const net::LobbyMessage&)>& match, int timeout_ms = 8000) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        do {
            online::pump();
            net::LobbyMessage m;
            while (link_->poll(m)) inbox_.push_back(std::move(m));
            for (size_t i = 0; i < inbox_.size(); ++i) {
                if (!match(inbox_[i])) continue;
                net::LobbyMessage found = std::move(inbox_[i]);
                inbox_.erase(inbox_.begin() + ptrdiff_t(i));
                return found;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
        return std::nullopt;
    }

    std::optional<net::LobbyMessage> Event(const std::string& name, int timeout_ms = 8000) {
        return Next([&](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kEvent && m.event == name; },
                    timeout_ms);
    }

    // The answer's body when the lobby said ok.
    std::optional<net::Json> Call(const std::string& op, net::Json body, std::string* code = nullptr) {
        const uint32_t seq = link_->request(op, std::move(body));
        auto answer = Next([seq](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kResponse && m.seq == seq; });
        if (code) *code = answer ? answer->code : "timeout";
        if (!answer || answer->code != "ok") return std::nullopt;
        return answer->body;
    }

private:
    std::unique_ptr<net::LobbyLink> link_;
    std::vector<net::LobbyMessage> inbox_;
};

std::string StoryStateHex(int step) {
    uint8_t state[EARLY_STORY_STATE_SIZE];
    early_story_state_encode(step, state);
    return net::hex_encode(state, sizeof(state));
}

net::Json AttrPair(int64_t id, net::Json value) {
    net::Json pair = net::Json::Array();
    pair.push(id);
    pair.push(std::move(value));
    return pair;
}

net::Json BinInt(std::initializer_list<std::pair<int, std::string>> attrs) {
    net::Json list = net::Json::Array();
    for (const auto& [id, hex] : attrs) list.push(AttrPair(id, hex));
    return list;
}

net::Json SetInternal(uint64_t room, net::Json bin_int, uint32_t mask = 0, uint32_t value = 0) {
    net::Json body = net::Json::Object();
    body.set("room", net::u64_text(room));
    body.set("flag_mask", int64_t(mask));
    body.set("flag_value", int64_t(value));
    body.set("bin_int", std::move(bin_int));
    return body;
}

std::vector<std::pair<int64_t, std::string>> Pairs(const net::Json& attrs) {
    std::vector<std::pair<int64_t, std::string>> out;
    for (const net::Json& pair : attrs.items())
        out.push_back({pair.items()[0].as_int(), pair.items().size() > 1 ? pair.items()[1].as_string() : std::string()});
    return out;
}

const Seen::Request* Await(uint32_t id) {
    PumpUntil([&] { return RequestById(id) != nullptr; });
    return RequestById(id);
}

size_t RoomEvents(uint16_t event) {
    return size_t(std::count_if(g_seen.rooms.begin(), g_seen.rooms.end(), [&](const Seen::Room& r) { return r.event == event; }));
}

// The game's SetRoomDataInternal: one internal attribute 0x57 (the room info) under a flag mask.
uint32_t GameSetInternal(uint16_t ctx, void* opt[2], uint64_t room, const std::vector<uint8_t>& info, uint32_t mask, uint32_t value) {
    uint8_t attr[0x18] = {};
    Wr<uint16_t>(attr, 0, 0x57);
    Wr<const uint8_t*>(attr, 8, info.data());
    Wr<uint64_t>(attr, 0x10, info.size());
    uint8_t request[0x20] = {};
    Wr<uint64_t>(request, 0, room);
    Wr<uint32_t>(request, 8, mask);
    Wr<uint32_t>(request, 0xc, value);
    Wr<uint8_t*>(request, 0x10, attr);
    Wr<uint64_t>(request, 0x18, 1);
    uint32_t id = 0;
    CHECK(Fn<Request>("sceNpMatching2SetRoomDataInternal")(ctx, request, opt, &id) == 0);
    return id;
}

std::optional<BossBattleHostState> BossState(const net::Json& attrs) {
    for (const auto& [id, hex] : Pairs(attrs)) {
        if (id != BOSS_BATTLE_STATE_ATTR) continue;
        std::vector<uint8_t> data;
        net::hex_decode(hex, data);
        BossBattleHostState state{};
        if (boss_battle_state_decode(data.data(), data.size(), &state)) return state;
    }
    return std::nullopt;
}

net::Json RoomBody(uint64_t room, bool boss) {
    net::Json body = net::Json::Object();
    body.set("room", net::u64_text(room));
    if (boss) body.set("boss_battle", true);
    return body;
}

size_t BossRoomsFound(RawPlayer& seeker) {
    net::Json search = net::Json::Object();
    search.set("world", int64_t(1));
    search.set("boss_battle", true);
    auto found = seeker.Call("room.search", search);
    return found ? found->operator[]("rooms").size() : 0;
}

uint64_t GameCreateRoom(uint16_t ctx, void* opt[2]) {
    static const std::vector<uint8_t> info(0x78, 0x41);
    static uint8_t bin_internal[0x18], ints[8 * 8], create[0xc0];
    Wr<uint16_t>(bin_internal, 0, 0x57);
    Wr<const uint8_t*>(bin_internal, 8, info.data());
    Wr<uint64_t>(bin_internal, 0x10, info.size());
    for (int i = 0; i < 8; ++i) Wr<uint16_t>(ints, size_t(i * 8), uint16_t(0x4c + i));
    Wr<uint32_t>(ints, 1 * 8 + 4, 9);
    Wr<uint16_t>(create, 0, 4);
    Wr<uint32_t>(create, 8, 0x86000000u);
    Wr<uint32_t>(create, 0xc, 1);
    Wr<uint8_t*>(create, 0x60, bin_internal);
    Wr<uint64_t>(create, 0x68, 1);
    Wr<uint8_t*>(create, 0x70, ints);
    Wr<uint64_t>(create, 0x78, 8);
    uint32_t created = 0;
    CHECK(Fn<Request>("sceNpMatching2CreateJoinRoomA")(ctx, create, opt, &created) == 0);
    const Seen::Request* made = Await(created);
    CHECK(made && made->error == 0);
    return made && !made->error ? made->room : 0;
}

int32_t GameJoin(uint16_t ctx, void* opt[2], uint64_t room) {
    uint8_t join[16] = {};
    Wr<uint64_t>(join, 0, room);
    uint32_t id = 0;
    CHECK(Fn<Request>("sceNpMatching2JoinRoomA")(ctx, join, opt, &id) == 0);
    const Seen::Request* answer = Await(id);
    return answer ? answer->error : -1;
}

void GameLeave(uint16_t ctx, void* opt[2], uint64_t room) {
    uint8_t leave[16] = {};
    Wr<uint64_t>(leave, 0, room);
    uint32_t left = 0;
    CHECK(Fn<Request>("sceNpMatching2LeaveRoom")(ctx, leave, opt, &left) == 0);
    CHECK(Await(left) && Await(left)->error == 0);
}

// Custom looks through the lobby: the game's own look goes to the room, a member joining later gets every look in its
// answer, a change reaches the game by slot, a leave takes it away, an invalid look is native, an old client hears none.
struct AppearanceSeen {
    std::map<int, std::vector<uint8_t>> looks;
    int sets = 0;
};
AppearanceSeen g_appearance;

void AppearanceSet(int slot, const uint8_t* recipe, size_t size) {
    g_appearance.looks[slot] = std::vector<uint8_t>(recipe, recipe + size);
    ++g_appearance.sets;
}
void AppearanceClear(int slot) { g_appearance.looks.erase(slot); }

net::Json AppearanceBody(uint64_t room, const std::vector<uint8_t>& recipe) {
    net::Json look = net::Json::Object();
    look.set("schema", int64_t(recipe[0]));
    look.set("data", net::hex_encode(recipe.data(), recipe.size()));
    net::Json body = net::Json::Object();
    body.set("room", net::u64_text(room));
    body.set("appearance", std::move(look));
    return body;
}

std::map<int64_t, std::string> Snapshot(const net::Json& answer) {
    std::map<int64_t, std::string> out;
    for (const net::Json& entry : answer["appearances"].items()) out[entry["member"].as_int()] = entry["appearance"]["data"].as_string();
    return out;
}

void TestAppearance(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2], const std::vector<uint8_t>& mine) {
    const uint64_t room = GameCreateRoom(ctx, opt);
    if (!room) return;
    const std::string mine_hex = net::hex_encode(mine.data(), mine.size());
    RawPlayer b(url, base, "AppearB", true, true);
    std::optional<net::Json> joined = b.Call("room.join", RoomBody(room, false));
    PumpUntil([] { return false; }, 300);
    CHECK(joined && Snapshot(*joined).size() <= 1);
    // The runtime publishes after its create answer; B sees it in its answer or as the event right after.
    std::string seen_a = joined ? Snapshot(*joined)[0x10] : "";
    if (seen_a.empty()) {
        auto event = b.Event("room.appearance");
        if (event) seen_a = event->body["appearance"]["data"].as_string();
    }
    CHECK(seen_a == mine_hex);

    // B customizes: the game gets it for B's slot, normalized.
    const std::vector<uint8_t> elf = {1, 2, 1, 2, 14, 2, 0x10, 0xc0, 0x40, 1, 1};
    const std::vector<uint8_t> elf_normal = {1, 2, 1, 2, 1, 1, 14, 2, 0x10, 0xc0, 0x40};
    std::string code;
    CHECK(b.Call("room.appearance", AppearanceBody(room, elf), &code) && code == "ok");
    CHECK(PumpUntil([] { return g_appearance.looks.count(1) > 0; }));
    CHECK(g_appearance.looks[1] == elf_normal);

    // C joins late: both looks in its answer; its own look reaches the game.
    RawPlayer c(url, base, "AppearC", true, true);
    std::optional<net::Json> late = c.Call("room.join", RoomBody(room, false));
    CHECK(late && Snapshot(*late).size() == 2 && Snapshot(*late)[0x10] == mine_hex &&
          Snapshot(*late)[0x20] == net::hex_encode(elf.data(), elf.size()));
    const std::vector<uint8_t> fighter = {1, 0, 2, 1, 1, 2, 200, 30, 30};
    CHECK(c.Call("room.appearance", AppearanceBody(room, fighter), &code) && code == "ok");
    CHECK(PumpUntil([] { return g_appearance.looks.count(2) > 0; }));
    CHECK(g_appearance.looks[2] == fighter);
    auto relayed = b.Event("room.appearance");
    CHECK(relayed && relayed->body["member"].as_int() == 0x30);

    // B leaves: its look goes. C sends a look the lobby relays but the game refuses: drawn native.
    CHECK(b.Call("room.leave", RoomBody(room, false), &code) && code == "ok");
    CHECK(PumpUntil([] { return g_appearance.looks.count(1) == 0; }));
    const int sets = g_appearance.sets;
    CHECK(c.Call("room.appearance", AppearanceBody(room, {1, 0, 2, 1, 13, 1}), &code) && code == "ok");
    CHECK(PumpUntil([] { return g_appearance.looks.count(2) == 0; }));
    CHECK(g_appearance.sets == sets);

    // A client without appearance gets no snapshot and no event.
    RawPlayer old(url, base, "AppearOld", true, false);
    std::optional<net::Json> plain = old.Call("room.join", RoomBody(room, false));
    CHECK(plain && !(*plain).has("appearances"));
    CHECK(c.Call("room.appearance", AppearanceBody(room, fighter), &code) && code == "ok");
    CHECK(PumpUntil([] { return g_appearance.looks.count(2) > 0; }));
    CHECK(!old.Event("room.appearance", 300));

    GameLeave(ctx, opt, room);
    CHECK(g_appearance.looks.empty());
    std::printf("GROUP|appearance|%s\n", g_failures ? "FAIL" : "PASS");
}

// The runtime hosts Boss Battle: its room is tagged and found only from the Boss Battle page, a campaign client and a
// normal join are refused, the guest hears each start before the host may travel, the tag says when it fights, and the
// visit's end clears the tag and tells the guest.
void TestBossBattleHost(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2]) {
    CHECK(boss_battle_online_capable());
    boss_battle_online_visit_begin(1);
    CHECK(boss_battle_online_selected() && boss_battle_online_room_attr() == BOSS_BATTLE_ROOM_OPEN);
    const uint64_t room = GameCreateRoom(ctx, opt);
    if (!room) return;
    CHECK(boss_battle_online_is_host() && boss_battle_online_boss_room() && boss_battle_online_slot() == 0);

    RawPlayer seeker(url, base, "BossSeeker");
    CHECK(BossRoomsFound(seeker) == 1);
    std::string code;
    RawPlayer old_client(url, base, "BossOld", false);
    CHECK(!old_client.Call("room.join", RoomBody(room, false), &code) && code == "incompatible");
    RawPlayer plain(url, base, "BossPlain");
    CHECK(plain.Call("room.join", RoomBody(room, false)).has_value());
    CHECK(PumpUntil([] { return boss_battle_online_members() == 2; }));
    CHECK(plain.Call("room.leave", RoomBody(room, false)).has_value());
    CHECK(PumpUntil([] { return boss_battle_online_members() == 1; }));
    RawPlayer guest(url, base, "BossGuest");
    auto joined = guest.Call("room.join", RoomBody(room, true));
    CHECK(joined && (*joined)["room"]["ints"].dump().find("[32515,1]") != std::string::npos);
    CHECK(joined && BossState((*joined)["room"]["bin_int"]) &&
          BossState((*joined)["room"]["bin_int"])->phase == BOSS_BATTLE_PHASE_WAITING);
    CHECK(PumpUntil([] { return boss_battle_online_members() == 2; }));

    // the Demon Lord: the start waits for the lobby's answer, which follows the members' copy
    CHECK(boss_battle_online_host_start(19, 0) == 1 && boss_battle_online_start_ready() == 0);
    auto start = guest.Event("room.internal");
    const auto state = start ? BossState(start->body["bin_int"]) : std::nullopt;
    CHECK(state && state->phase == BOSS_BATTLE_PHASE_STARTING && state->boss == 19 && !state->fight_all);
    CHECK(PumpUntil([] { return boss_battle_online_start_ready() == 1; }));

    // in the fight the room takes nobody and leaves the Boss Battle search; back on the page it takes players again
    boss_battle_online_note_local(BOSS_BATTLE_LOCAL_TRAVELLING, 19, 0);
    CHECK(PumpUntil([&] { return BossRoomsFound(seeker) == 0; }));
    RawPlayer late(url, base, "BossLate");
    CHECK(!late.Call("room.join", RoomBody(room, true), &code) && code == "closed");
    auto fighting = guest.Event("room.internal");
    CHECK(fighting && BossState(fighting->body["bin_int"]) && BossState(fighting->body["bin_int"])->phase == BOSS_BATTLE_PHASE_FIGHTING);
    boss_battle_online_note_local(BOSS_BATTLE_LOCAL_CHECKPOINT, 0, 1);
    auto checkpoint = guest.Event("room.internal");
    CHECK(checkpoint && BossState(checkpoint->body["bin_int"]) &&
          BossState(checkpoint->body["bin_int"])->phase == BOSS_BATTLE_PHASE_CHECKPOINT);
    CHECK(boss_battle_online_room_wanted() && boss_battle_online_room_attr() == BOSS_BATTLE_ROOM_FIGHTING);
    boss_battle_online_note_local(BOSS_BATTLE_LOCAL_IDLE, -1, 0);
    CHECK(PumpUntil([&] { return BossRoomsFound(seeker) == 1; }));
    CHECK(late.Call("room.join", RoomBody(room, true)).has_value());
    CHECK(PumpUntil([] { return boss_battle_online_members() == 3; }));
    CHECK(late.Call("room.leave", RoomBody(room, false)).has_value());
    CHECK(PumpUntil([] { return boss_battle_online_members() == 2; }) && boss_battle_online_is_host());

    // leaving Boss Battle: the members hear it ended, and the room is a normal one again
    boss_battle_online_visit_end();
    bool ended = false;
    for (int i = 0; i < 4 && !ended; ++i) {
        auto update = guest.Event("room.internal");
        ended = update && BossState(update->body["bin_int"]) && BossState(update->body["bin_int"])->phase == BOSS_BATTLE_PHASE_ENDED;
    }
    CHECK(ended);
    CHECK(PumpUntil([&] { return BossRoomsFound(seeker) == 0; }) && !boss_battle_online_room_wanted());
    CHECK(seeker.Call("room.join", RoomBody(room, false)).has_value());

    // handed back to Early Story with its owner still in the opening: the room is the story session again, and the guest
    // follows the owner's step as it advances
    early_story_set_hosting(1);
    early_story_grant_access();
    early_story_note_own_step(3);
    early_story_session_room_handoff(1, 0);
    const auto story_state = [](int step) {
        return std::vector<std::pair<int64_t, std::string>>{{EARLY_STORY_STATE_ATTR, StoryStateHex(step)}};
    };
    bool resumed = false;
    for (int i = 0; i < 6 && !resumed; ++i) {
        auto update = guest.Event("room.internal");
        resumed = update && Pairs(update->body["bin_int"]) == story_state(3);
    }
    CHECK(resumed);
    early_story_note_own_step(4);
    auto repaired = guest.Event("room.internal");
    CHECK(repaired && Pairs(repaired->body["bin_int"]) == story_state(4));
    RawPlayer resumed_joiner(url, base, "StoryResumed");
    auto resumed_join = resumed_joiner.Call("room.join", RoomBody(room, false));
    CHECK(resumed_join && (*resumed_join)["room"]["ints"].dump().find("[32513,4]") != std::string::npos);
    early_story_set_hosting(0);
    early_story_session_reset();
    GameLeave(ctx, opt, room);
    std::printf("GROUP|boss-battle-host|%s\n", g_failures ? "FAIL" : "PASS");
}

// The runtime is a Boss Battle guest: the host's starts reach it in order (a stale one is ignored), it never hosts or
// starts, a normal room is refused from the Boss Battle page, and the host's leaving ends the session and clears the tag.
void TestBossBattleGuest(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2]) {
    RawPlayer normal_host(url, base, "BossNormalHost");
    net::Json normal = net::Json::Object();
    normal.set("world", int64_t(1));
    normal.set("slots", int64_t(4));
    auto normal_room = normal_host.Call("room.create", normal);
    boss_battle_online_visit_begin(1);
    CHECK(normal_room && GameJoin(ctx, opt, (*normal_room)["room"]["id"].as_u64()) == int32_t(0x80550ca2));
    CHECK(online::take_notice().find("not a Boss Battle session") != std::string::npos);

    RawPlayer host(url, base, "BossHost");
    net::Json create = normal;
    net::Json ints = net::Json::Array();
    ints.push(AttrPair(BOSS_BATTLE_ROOM_ATTR, int64_t(BOSS_BATTLE_ROOM_OPEN)));
    create.set("ints", std::move(ints));
    auto made = host.Call("room.create", create);
    CHECK(made.has_value());
    if (!made) return;
    const uint64_t room = (*made)["room"]["id"].as_u64();
    CHECK(GameJoin(ctx, opt, room) == 0);
    CHECK(boss_battle_online_is_guest() && boss_battle_online_boss_room() && boss_battle_online_slot() == 1 &&
          boss_battle_online_members() == 2 && !boss_battle_online_may_start() && !boss_battle_online_hosts_room());
    CHECK(!early_story_visiting() && !early_story_story_room_guest());

    const auto send = [&](BossBattlePhase phase, int boss, int fight_all, uint32_t sequence) {
        const BossBattleHostState state{phase, fight_all, boss, sequence};
        uint8_t bytes[BOSS_BATTLE_STATE_SIZE];
        boss_battle_state_encode(&state, bytes);
        CHECK(host.Call("room.set_internal", SetInternal(room, BinInt({{BOSS_BATTLE_STATE_ATTR, net::hex_encode(bytes, sizeof(bytes))}}))));
    };
    int boss = -1, fight_all = -1;
    send(BOSS_BATTLE_PHASE_STARTING, 0, 0, 1);
    CHECK(PumpUntil([&] { return boss_battle_online_take_follow(&boss, &fight_all) == 1; }) && boss == 0 && fight_all == 0);
    send(BOSS_BATTLE_PHASE_STARTING, 7, 0, 0);
    PumpUntil([] { return false; }, 300);
    CHECK(boss_battle_online_host_state().sequence == 1 && !boss_battle_online_take_follow(&boss, &fight_all));
    send(BOSS_BATTLE_PHASE_STARTING, 0, 1, 2);
    CHECK(PumpUntil([&] { return boss_battle_online_take_follow(&boss, &fight_all) == 1; }) && boss == 0 && fight_all == 1);
    const size_t internal_before = RoomEvents(0x1106);
    PumpUntil([] { return false; }, 300);
    CHECK(RoomEvents(0x1106) == internal_before);

    // the host leaves: the runtime owns a room that is no Boss Battle session any more
    RawPlayer seeker(url, base, "BossGuestSeeker");
    CHECK(BossRoomsFound(seeker) == 1);
    CHECK(host.Call("room.leave", RoomBody(room, false)).has_value());
    CHECK(PumpUntil([] { return boss_battle_online_is_host(); }));
    CHECK(boss_battle_online_state() == BOSS_BATTLE_ONLINE_ENDED && !boss_battle_online_room_wanted());
    CHECK(PumpUntil([&] { return BossRoomsFound(seeker) == 0; }));
    auto after_owner = seeker.Call("room.join", RoomBody(room, false));
    CHECK(after_owner && (*after_owner)["room"]["ints"].dump().find("32515") == std::string::npos &&
          !BossState((*after_owner)["room"]["bin_int"]));
    CHECK(seeker.Call("room.leave", RoomBody(room, false)).has_value());
    GameLeave(ctx, opt, room);
    boss_battle_online_visit_end();

    // a guest whose Boss Battle setting is off still joins a Boss Battle room and becomes its visitor for the session
    const int story_hosting = early_story_hosting();
    early_story_set_hosting(0);
    boss_battle_online_set_hosting(0);
    CHECK(!boss_battle_online_visit_begin(1) && !boss_battle_online_selected() && !boss_battle_online_hosts_room());
    RawPlayer host2(url, base, "BossHostTwo");
    auto made2 = host2.Call("room.create", create);
    CHECK(made2.has_value());
    if (made2) {
        const uint64_t room2 = (*made2)["room"]["id"].as_u64();
        CHECK(GameJoin(ctx, opt, room2) == 0);
        CHECK(boss_battle_online_visitor() && boss_battle_online_selected() && boss_battle_online_is_guest() &&
              boss_battle_online_state() == BOSS_BATTLE_ONLINE_GUEST && !boss_battle_online_may_start() &&
              !boss_battle_online_hosts_room() && !boss_battle_online_hosting());
        const BossBattleHostState start{BOSS_BATTLE_PHASE_STARTING, 0, 3, 1};
        uint8_t bytes[BOSS_BATTLE_STATE_SIZE];
        boss_battle_state_encode(&start, bytes);
        CHECK(host2.Call("room.set_internal", SetInternal(room2, BinInt({{BOSS_BATTLE_STATE_ATTR, net::hex_encode(bytes, sizeof(bytes))}}))));
        CHECK(PumpUntil([&] { return boss_battle_online_take_follow(&boss, &fight_all) == 1; }) && boss == 3);
        CHECK(host2.Call("room.leave", RoomBody(room2, false)).has_value());
        CHECK(PumpUntil([] { return boss_battle_online_is_host(); }));
        CHECK(!boss_battle_online_visitor() && !boss_battle_online_selected() && boss_battle_online_state() == BOSS_BATTLE_ONLINE_OFF);
        GameLeave(ctx, opt, room2);
    }

    // an untagged room still holding a former owner's Boss Battle state: a normal join stays a normal guest
    RawPlayer stale_host(url, base, "BossStaleHost");
    auto stale = stale_host.Call("room.create", normal);
    CHECK(stale.has_value());
    if (stale) {
        const uint64_t room3 = (*stale)["room"]["id"].as_u64();
        const BossBattleHostState left{BOSS_BATTLE_PHASE_WAITING, 0, 2, 4};
        uint8_t bytes[BOSS_BATTLE_STATE_SIZE];
        boss_battle_state_encode(&left, bytes);
        CHECK(stale_host.Call("room.set_internal", SetInternal(room3, BinInt({{BOSS_BATTLE_STATE_ATTR, net::hex_encode(bytes, sizeof(bytes))}}))));
        const int own_step = early_story_own_step();
        early_story_note_own_step(EARLY_STORY_ORIGINAL_STEP);
        CHECK(GameJoin(ctx, opt, room3) == 0);
        CHECK(!boss_battle_online_visitor() && !boss_battle_online_boss_room() && !boss_battle_online_selected() &&
              !boss_battle_online_search_wanted());
        GameLeave(ctx, opt, room3);
        early_story_note_own_step(own_step);
    }
    boss_battle_online_set_hosting(1);
    early_story_set_hosting(story_hosting);
    std::printf("GROUP|boss-battle-guest|%s\n", g_failures ? "FAIL" : "PASS");
}

// The runtime is a story room's owner: each new step of its own reaches the members as the private internal attribute
// through room.set_internal, once, in order; the game's own internal updates go out untouched.
void TestStoryHost(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2]) {
    early_story_set_hosting(1);
    early_story_grant_access();
    early_story_note_own_step(0);
    CHECK(early_story_hosts_story_room(0));

    const std::vector<uint8_t> info(0x78, 0x31), info2(0x78, 0x32);
    uint8_t bin_internal[0x18] = {}, ints[8 * 8] = {};
    Wr<uint16_t>(bin_internal, 0, 0x57);
    Wr<const uint8_t*>(bin_internal, 8, info.data());
    Wr<uint64_t>(bin_internal, 0x10, info.size());
    for (int i = 0; i < 8; ++i) Wr<uint16_t>(ints, size_t(i * 8), uint16_t(0x4c + i));
    Wr<uint32_t>(ints, 1 * 8 + 4, 9);
    uint8_t create[0xc0] = {};
    Wr<uint16_t>(create, 0, 4);
    Wr<uint32_t>(create, 8, 0x86000000u);
    Wr<uint32_t>(create, 0xc, 1);
    Wr<uint8_t*>(create, 0x60, bin_internal);
    Wr<uint64_t>(create, 0x68, 1);
    Wr<uint8_t*>(create, 0x70, ints);
    Wr<uint64_t>(create, 0x78, 8);
    uint32_t created = 0;
    CHECK(Fn<Request>("sceNpMatching2CreateJoinRoomA")(ctx, create, opt, &created) == 0);
    const Seen::Request* made = Await(created);
    CHECK(made && made->error == 0 && made->internal_ids == std::vector<uint16_t>{0x57});
    if (!made || made->error) return;
    const uint64_t room = made->room;

    RawPlayer guest(url, base, "StoryGuest");
    net::Json join = net::Json::Object();
    join.set("room", net::u64_text(room));
    auto joined = guest.Call("room.join", join);
    CHECK(joined && Pairs((*joined)["room"]["bin_int"]) == (std::vector<std::pair<int64_t, std::string>>{{0x57, net::hex_encode(info.data(), info.size())}}));
    CHECK(joined && (*joined)["room"]["ints"].dump().find("[32513,1]") != std::string::npos);
    const int64_t flags = joined ? (*joined)["room"]["flags"].as_int() : -1;

    for (int step = 1; step <= 4; ++step) {
        early_story_note_own_step(step);
        auto update = guest.Event("room.internal");
        CHECK(update && Pairs(update->body["bin_int"]) == (std::vector<std::pair<int64_t, std::string>>{{EARLY_STORY_STATE_ATTR, StoryStateHex(step)}}));
        CHECK(update && update->body["flags"].as_int() == flags);
    }
    // the same step again, and the game's own update: no story traffic, the game's attribute alone
    early_story_note_own_step(4);
    const uint32_t game_update = GameSetInternal(ctx, opt, room, info2, 0x54000000u, 0x04000000u);
    CHECK(Await(game_update) && Await(game_update)->error == 0);
    auto ordinary = guest.Event("room.internal");
    CHECK(ordinary && Pairs(ordinary->body["bin_int"]) == (std::vector<std::pair<int64_t, std::string>>{{0x57, net::hex_encode(info2.data(), info2.size())}}));
    CHECK(!guest.Event("room.internal", 400));

    // a later joiner gets the live state with the join, after the game's attribute
    RawPlayer late(url, base, "StoryLate");
    auto late_join = late.Call("room.join", join);
    CHECK(late_join && Pairs((*late_join)["room"]["bin_int"]) ==
                           (std::vector<std::pair<int64_t, std::string>>{{0x57, net::hex_encode(info2.data(), info2.size())},
                                                                         {EARLY_STORY_STATE_ATTR, StoryStateHex(4)}}));

    uint8_t leave[16] = {};
    Wr<uint64_t>(leave, 0, room);
    uint32_t left = 0;
    CHECK(Fn<Request>("sceNpMatching2LeaveRoom")(ctx, leave, opt, &left) == 0);
    CHECK(Await(left) && Await(left)->error == 0);
    early_story_note_own_step(5);
    CHECK(!guest.Event("room.internal", 400));
    early_story_set_hosting(0);
    std::printf("GROUP|story-host|%s\n", g_failures ? "FAIL" : "PASS");
}

// A host past the game's own unlock, in Hydeland: the town keeps a normal public room there (no story attribute, no
// hidden flag) and a friend past the same unlock joins it as a normal guest.
void TestTownHostPastOpening(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2]) {
    early_story_set_hosting(1);
    early_story_grant_access();
    early_story_note_own_step(EARLY_STORY_ORIGINAL_STEP);
    CHECK(early_story_host_keeps_town_room(EARLY_STORY_ORIGINAL_STEP) && early_story_hosting());
    CHECK(!early_story_hosts_story_room(EARLY_STORY_ORIGINAL_STEP));

    uint8_t bin_internal[0x18] = {}, ints[8 * 8] = {};
    Wr<uint16_t>(bin_internal, 0, 0x57);
    const std::vector<uint8_t> info(0x78, 0x51);
    Wr<const uint8_t*>(bin_internal, 8, info.data());
    Wr<uint64_t>(bin_internal, 0x10, info.size());
    for (int i = 0; i < 8; ++i) Wr<uint16_t>(ints, size_t(i * 8), uint16_t(0x4c + i));
    Wr<uint32_t>(ints, 1 * 8 + 4, 9);
    uint8_t create[0xc0] = {};
    Wr<uint16_t>(create, 0, 4);
    Wr<uint32_t>(create, 8, 0x86000000u);
    Wr<uint32_t>(create, 0xc, 1);
    Wr<uint8_t*>(create, 0x60, bin_internal);
    Wr<uint64_t>(create, 0x68, 1);
    Wr<uint8_t*>(create, 0x70, ints);
    Wr<uint64_t>(create, 0x78, 8);
    uint32_t created = 0;
    CHECK(Fn<Request>("sceNpMatching2CreateJoinRoomA")(ctx, create, opt, &created) == 0);
    const Seen::Request* made = Await(created);
    CHECK(made && made->error == 0 && made->internal_ids == std::vector<uint16_t>{0x57});
    if (!made || made->error) return;
    const uint64_t room = made->room;

    RawPlayer guest(url, base, "TownGuest", true, false, true);
    net::Json join = net::Json::Object();
    join.set("room", net::u64_text(room));
    auto joined = guest.Call("room.join", join);
    CHECK(joined && Pairs((*joined)["room"]["bin_int"]) ==
                        (std::vector<std::pair<int64_t, std::string>>{{0x57, net::hex_encode(info.data(), info.size())}}));
    CHECK(joined && (*joined)["room"]["ints"].dump().find("[32513,0]") == std::string::npos);
    CHECK(joined && ((*joined)["room"]["flags"].as_int() & int64_t(EARLY_STORY_ROOM_HIDDEN)) == 0);

    // The host sends its private combat totals to the room; the lobby relays them to the member.
    const uint8_t remote_payload[] = {1, 1, 2, 3, 4, 5, 6, 7, 8, 5, 0};
    CHECK(combat_remote_publish(remote_payload, sizeof(remote_payload)));
    bool relayed = false;
    for (int attempt = 0; attempt < 5 && !relayed; ++attempt) {
        auto event = guest.Event("room.internal", 500);
        if (!event) break;
        relayed = Pairs(event->body["bin_int"]) ==
                  (std::vector<std::pair<int64_t, std::string>>{
                      {0x7f05, net::hex_encode(remote_payload, sizeof(remote_payload))}});
    }
    CHECK(relayed);

    uint8_t leave[16] = {};
    Wr<uint64_t>(leave, 0, room);
    uint32_t left = 0;
    CHECK(Fn<Request>("sceNpMatching2LeaveRoom")(ctx, leave, opt, &left) == 0);
    CHECK(Await(left) && Await(left)->error == 0);
    early_story_set_hosting(0);
    std::printf("GROUP|town-host-past-opening|%s\n", g_failures ? "FAIL" : "PASS");
}

// The runtime is a story room's guest: the owner's live state is read from the join answer and from room.internal and is
// never given to the game; the game's own attributes and flags reach it as before. When the owner leaves, the story
// session ends and the new owner (the runtime) publishes no story state and clears the room's story attribute.
void TestStoryGuest(const std::string& url, const fs::path& base, uint16_t ctx, void* opt[2]) {
    early_story_note_own_step(0);
    const std::vector<uint8_t> info(0x78, 0x41), info2(0x78, 0x42);
    const std::string info_hex = net::hex_encode(info.data(), info.size()), info2_hex = net::hex_encode(info2.data(), info2.size());

    RawPlayer host(url, base, "StoryHost");
    net::Json create = net::Json::Object();
    create.set("world", 1);
    create.set("slots", 4);
    net::Json room_ints = net::Json::Array();
    room_ints.push(AttrPair(0x4d, int64_t(9)));
    room_ints.push(AttrPair(EARLY_STORY_ROOM_ATTR, int64_t(1)));
    create.set("ints", std::move(room_ints));
    create.set("bin_int", BinInt({{0x57, info_hex}}));
    auto made = host.Call("room.create", create);
    CHECK(made);
    if (!made) return;
    const uint64_t room = (*made)["room"]["id"].as_u64();
    const std::string code = (*made)["room"]["code"].as_string();
    // the host is already at step 1 when the guest joins (the failed run's order)
    CHECK(host.Call("room.set_internal", SetInternal(room, BinInt({{EARLY_STORY_STATE_ATTR, StoryStateHex(1)}}))));

    const size_t internal_events = RoomEvents(0x1106);
    uint8_t join[16] = {};
    Wr<uint64_t>(join, 0, room);
    uint32_t joined = 0;
    CHECK(Fn<Request>("sceNpMatching2JoinRoomA")(ctx, join, opt, &joined) == 0);
    const Seen::Request* seat = Await(joined);
    CHECK(seat && seat->error == 0 && seat->copy == info && seat->internal_ids == std::vector<uint16_t>{0x57});
    const uint16_t me = seat ? seat->me : 0;
    CHECK(early_story_session_host_step() == 1 && early_story_visiting());

    CHECK(host.Call("room.set_internal", SetInternal(room, BinInt({{EARLY_STORY_STATE_ATTR, StoryStateHex(2)}}))));
    CHECK(PumpUntil([] { return early_story_session_host_step() == 2; }));
    PumpUntil([] { return false; }, 300);
    CHECK(RoomEvents(0x1106) == internal_events);

    CHECK(host.Call("room.set_internal", SetInternal(room, BinInt({{0x57, info2_hex}, {EARLY_STORY_STATE_ATTR, StoryStateHex(3)}}))));
    CHECK(PumpUntil([&] { return RoomEvents(0x1106) == internal_events + 1; }));
    CHECK(!g_seen.rooms.empty() && g_seen.rooms.back().event == 0x1106 && g_seen.rooms.back().attrs.size() == 1 &&
          g_seen.rooms.back().attrs[0].first == 0x57 && g_seen.rooms.back().attrs[0].second == info2);
    CHECK(early_story_session_host_step() == 3);

    // flags alone still reach the game as before; a stale replicated host record moves nothing back
    CHECK(host.Call("room.set_internal", SetInternal(room, net::Json::Array(), 0x04000000u, 0x04000000u)));
    CHECK(PumpUntil([&] { return RoomEvents(0x1106) == internal_events + 2; }));
    CHECK(!g_seen.rooms.empty() && g_seen.rooms.back().attrs.empty() && (g_seen.rooms.back().flags & 0x04000000u));
    early_story_note_host_step(0);
    CHECK(early_story_session_host_step() == 3);
    early_story_note_own_step(7);
    CHECK(early_story_session_host_step() == 3 && early_story_visiting());

    // the owner leaves: the runtime is the next owner, the story session is over and it never speaks for the story
    RawPlayer watcher(url, base, "StoryWatcher");
    net::Json by_id = net::Json::Object();
    by_id.set("room", net::u64_text(room));
    CHECK(watcher.Call("room.join", by_id));
    net::Json leave = net::Json::Object();
    leave.set("room", net::u64_text(room));
    const size_t owner_events = RoomEvents(0x1105);
    CHECK(host.Call("room.leave", leave));
    CHECK(PumpUntil([&] { return RoomEvents(0x1105) > owner_events; }));
    const auto owner_event = std::find_if(g_seen.rooms.rbegin(), g_seen.rooms.rend(), [](const Seen::Room& r) { return r.event == 0x1105; });
    CHECK(owner_event != g_seen.rooms.rend() && owner_event->next == me);
    CHECK(!early_story_visiting() && early_story_session_host_step() == EARLY_STORY_NO_STEP);
    early_story_note_own_step(8);
    const uint32_t game_update = GameSetInternal(ctx, opt, room, info, 0x54000000u, 0x04000000u);
    CHECK(Await(game_update) && Await(game_update)->error == 0);
    auto ordinary = watcher.Event("room.internal");
    CHECK(ordinary && Pairs(ordinary->body["bin_int"]) == (std::vector<std::pair<int64_t, std::string>>{{0x57, info_hex}}));
    CHECK(!watcher.Event("room.internal", 400));
    uint8_t search_ints[8] = {};
    Wr<uint16_t>(search_ints, 0, 0x4d);
    Wr<uint32_t>(search_ints, 4, 9);
    uint8_t external[0x38] = {};
    Wr<uint64_t>(external, 0, room);
    Wr<uint8_t*>(external, 8, search_ints);
    Wr<uint64_t>(external, 0x10, 1);
    uint32_t set_external = 0;
    CHECK(Fn<Request>("sceNpMatching2SetRoomDataExternal")(ctx, external, opt, &set_external) == 0);
    CHECK(Await(set_external) && Await(set_external)->error == 0);
    net::Json by_code = net::Json::Object();
    by_code.set("code", code);
    auto found = watcher.Call("room.search", by_code);
    CHECK(found && found->dump().find("[32513,0]") != std::string::npos);
    CHECK(!watcher.Event("room.external", 300));

    uint8_t leave_request[16] = {};
    Wr<uint64_t>(leave_request, 0, room);
    uint32_t left = 0;
    CHECK(Fn<Request>("sceNpMatching2LeaveRoom")(ctx, leave_request, opt, &left) == 0);
    CHECK(Await(left));
    std::printf("GROUP|story-guest|%s\n", g_failures ? "FAIL" : "PASS");
}

} // namespace

struct GuestCallRecord {
    uintptr_t function = 0;
    std::vector<uint64_t> args;
};
std::vector<GuestCallRecord> g_guest_calls;

uint64_t RecordGuestCall(uintptr_t function, const uint64_t* args, unsigned count) {
    g_guest_calls.push_back({function, std::vector<uint64_t>(args, args + count)});
    return 0;
}

int g_native_calls = 0;
void SYSV NativeContext(uint16_t, uint16_t event, uint8_t, int32_t error, void*) {
    g_native_calls += event == 0x6f02 && error == -1;
}

// Matching2's game callbacks are guest code: under a translator they must reach guest_hook_call with SysV argument
// widths, and natively stay a direct call (Windows, Linux, Steam Deck).
void TestGuestCallbackRouting() {
    using ContextCallback = void(SYSV*)(uint16_t, uint16_t, uint8_t, int32_t, void*);
    using RequestCallback = void(SYSV*)(uint16_t, uint32_t, uint16_t, int32_t, const void*, void*);
    using SignalingCallback = void(SYSV*)(uint16_t, uint64_t, uint16_t, uint16_t, int32_t, void*);
    const ContextCallback context = NativeContext;
    guest_hook_invoke(context, uint16_t(1), uint16_t(0x6f02), uint8_t(0), int32_t(-1), static_cast<void*>(nullptr));
    CHECK(g_native_calls == 1 && g_guest_calls.empty());

    guest_hooks_set_guest_call(RecordGuestCall);
    int marker = 0;
    guest_hook_invoke(context, uint16_t(1), uint16_t(0x6f02), uint8_t(0), int32_t(-1), static_cast<void*>(&marker));
    const auto request = reinterpret_cast<RequestCallback>(uintptr_t(0x800010000));
    guest_hook_invoke(request, uint16_t(1), uint32_t(7), uint16_t(0x0102), int32_t(0), static_cast<const void*>(nullptr),
                      static_cast<void*>(&marker));
    const auto signaling = reinterpret_cast<SignalingCallback>(uintptr_t(0x800020000));
    guest_hook_invoke(signaling, uint16_t(1), uint64_t(0x1122334455667788), uint16_t(3), uint16_t(0x5102),
                      int32_t(0), static_cast<void*>(nullptr));
    guest_hooks_set_guest_call(nullptr);
    CHECK(g_native_calls == 1 && g_guest_calls.size() == 3);
    if (g_guest_calls.size() == 3) {
        const uint64_t arg = uint64_t(reinterpret_cast<uintptr_t>(&marker));
        CHECK(g_guest_calls[0].function == reinterpret_cast<uintptr_t>(context) &&
              g_guest_calls[0].args == std::vector<uint64_t>({1, 0x6f02, 0, 0xffffffffull, arg}));
        CHECK(g_guest_calls[1].function == 0x800010000 && g_guest_calls[1].args == std::vector<uint64_t>({1, 7, 0x0102, 0, 0, arg}));
        CHECK(g_guest_calls[2].function == 0x800020000 &&
              g_guest_calls[2].args == std::vector<uint64_t>({1, 0x1122334455667788ull, 3, 0x5102, 0, 0}));
    }
    guest_hook_invoke(context, uint16_t(1), uint16_t(0x6f02), uint8_t(0), int32_t(-1), static_cast<void*>(nullptr));
    CHECK(g_native_calls == 2 && g_guest_calls.size() == 3);
}

int main(int argc, char** argv) {
    g_main_thread = std::this_thread::get_id();
    TestGuestCallbackRouting();
    const char* url = std::getenv("DCP_TEST_LOBBY");
    if (!url || !*url) {
        std::printf("skipped: set DCP_TEST_LOBBY to a running development lobby\n");
        return 0;
    }
    if ((argc == 3 || argc == 4) && std::strcmp(argv[1], "--endpoint-scenario") == 0)
        return RunEndpointScenario(url, argv[2], argc == 4 ? argv[3] : "");
    const RunFolder folder{"dcp-online-hle-tests"};
    if (folder.path.empty()) {
        std::printf("FAILED: no temporary folder of its own\n");
        return 1;
    }
    const fs::path& base = folder.path;
    UseHost(url, base);

    using Register = int32_t SYSV (*)(uint16_t, void*, void*);
    using Status = int32_t SYSV (*)(uint16_t, uint64_t, uint16_t, int32_t*, uint32_t*, uint16_t*);

    // The game declares its features at startup, before anything online.
    early_story_set_active(1);
    boss_battle_online_set_available(1);
    boss_battle_online_set_hosting(1);
    appearance_session_enable(AppearanceSet, AppearanceClear);
    const std::vector<uint8_t> my_look = {1, 0, 0, 2, 1, 2, 0x22, 0xaa, 0x55, 8, 1};
    appearance_session_set_local(0, my_look.data(), my_look.size());
    runtime_online_set_integrity_source(IntegrityProbe, 1);

    // Online without a room (a player at story step 45 in Hydeland): the friend list signs in to the lobby by itself.
    online::friends_fetch();
    CHECK(PumpUntil([] { return !online::friends_busy() && online::page_link().link == RUNTIME_ONLINE_LINK_UP; }));
    CHECK(online::page_link().link == RUNTIME_ONLINE_LINK_UP && online::friends_result(nullptr).empty());

    // Bring-up: context, start (lobby hello, story and Boss Battle session support declared), world list.
    CHECK(Fn<Init>("sceNpMatching2Initialize")(nullptr) == 0);
    uint16_t ctx = 0;
    CHECK(Fn<CreateContext>("sceNpMatching2CreateContextA")(nullptr, &ctx) == 0 && ctx == 1);
    Fn<RegisterCtx>("sceNpMatching2RegisterContextCallback")(reinterpret_cast<void*>(&OnContext), nullptr);
    CHECK(Fn<Start>("sceNpMatching2ContextStart")(ctx, 0) == 0);
    CHECK(PumpUntil([] { return !g_seen.context.empty(); }));
    CHECK(!g_seen.context.empty() && g_seen.context[0].first == 0x6f02 && g_seen.context[0].second == 0);
    void* opt[2] = {reinterpret_cast<void*>(&OnRequest), nullptr};
    uint32_t worlds = 0;
    uint8_t world_request[16] = {};
    CHECK(Fn<Request>("sceNpMatching2GetWorldInfoList")(ctx, world_request, opt, &worlds) == 0);
    CHECK(PumpUntil([&] { return RequestById(worlds); }));
    CHECK(RequestById(worlds) && RequestById(worlds)->error == 0 && RequestById(worlds)->count == 1);

    // CreateJoinRoomA as the game builds it: 4 slots, flags, world, the 0x78-byte room info, eight search attributes.
    std::vector<uint8_t> info(0x78);
    for (size_t i = 0; i < info.size(); ++i) info[i] = uint8_t(i);
    uint8_t bin_internal[0x18] = {}, bin_external[0x18] = {}, ints[8 * 8] = {};
    Wr<uint16_t>(bin_internal, 0, 0x57);
    Wr<const uint8_t*>(bin_internal, 8, info.data());
    Wr<uint64_t>(bin_internal, 0x10, info.size());
    Wr<uint16_t>(bin_external, 0, 0x55);
    Wr<const uint8_t*>(bin_external, 8, info.data());
    Wr<uint64_t>(bin_external, 0x10, info.size());
    for (int i = 0; i < 8; ++i) Wr<uint16_t>(ints, size_t(i * 8), uint16_t(0x4c + i)), Wr<uint32_t>(ints, size_t(i * 8 + 4), uint32_t(i));
    Wr<uint32_t>(ints, 7 * 8 + 4, 0x81102);
    uint8_t create[0xc0] = {};
    Wr<uint16_t>(create, 0, 4);
    Wr<uint32_t>(create, 8, 0x86000000u);
    Wr<uint32_t>(create, 0xc, 1);
    Wr<uint8_t*>(create, 0x60, bin_internal);
    Wr<uint64_t>(create, 0x68, 1);
    Wr<uint8_t*>(create, 0x70, ints);
    Wr<uint64_t>(create, 0x78, 8);
    Wr<uint8_t*>(create, 0x90, bin_external);
    Wr<uint64_t>(create, 0x98, 1);
    uint32_t created = 0;
    CHECK(Fn<Request>("sceNpMatching2CreateJoinRoomA")(ctx, create, opt, &created) == 0);
    CHECK(PumpUntil([&] { return RequestById(created); }));
    const Seen::Request* room = RequestById(created);
    CHECK(room && room->error == 0 && room->room >= 4096 && room->slots == 4 && room->me == 0x10 && room->first_member == 0x10);
    CHECK(room && room->copy == info);
    if (!room || room->error) {
        std::printf("FAILED (%d failures)\n", g_failures);
        return 1;
    }
    const uint64_t room_id = room->room;
    Fn<Register>("sceNpMatching2RegisterRoomEventCallback")(ctx, reinterpret_cast<void*>(&OnRoom), nullptr);
    Fn<Register>("sceNpMatching2RegisterSignalingCallback")(ctx, reinterpret_cast<void*>(&OnSignal), nullptr);

    // RudpMgr_OpenSocket: "RUDP_NetId", AF_INET, type 6, bound to the game's port (0 here: any).
    const int32_t sock = Fn<Socket>("sceNetSocket")("RUDP_NetId", 2, 6, 0);
    CHECK(sock > 0);
    uint8_t local[16] = {0x10, 2};
    Wr<uint16_t>(local, 8, uint16_t(0x2912)); // vport 4649, network order
    CHECK(Fn<Bind>("sceNetBind")(sock, local, 16) == 0);
    CHECK(Fn<Socket>("sceNetSocket")("other", 2, 1, 0) < 0);

    // The second player: the lobby protocol and its own peer socket.
    net::PeerSocket::Options options;
    options.bind_ip = kLoopback;
    std::string error;
    auto guest_socket = net::PeerSocket::open(options, &error);
    CHECK(guest_socket != nullptr);
    if (!guest_socket) return 1;
    const net::Identity guest_id = net::load_identity(base / "guest");
    net::LobbyLink::Options link_options;
    link_options.url = url;
    link_options.hello = [&] { return net::hello_body(guest_id, "GuestB", "HLE-TEST", true); };
    net::LobbyLink guest(link_options);
    guest.start();
    std::vector<net::LobbyMessage> guest_inbox;
    auto guest_next = [&](const std::function<bool(const net::LobbyMessage&)>& match) -> std::optional<net::LobbyMessage> {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < deadline) {
            online::pump();
            net::LobbyMessage m;
            while (guest.poll(m)) guest_inbox.push_back(std::move(m));
            for (size_t i = 0; i < guest_inbox.size(); ++i) {
                if (match(guest_inbox[i])) {
                    net::LobbyMessage found = std::move(guest_inbox[i]);
                    guest_inbox.erase(guest_inbox.begin() + ptrdiff_t(i));
                    return found;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return std::nullopt;
    };
    CHECK(guest_next([](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kUp; }));
    net::Json udp = net::Json::Object();
    udp.set("port", int64_t(guest_socket->port()));
    guest.request("udp", udp);
    net::Json search = net::Json::Object();
    search.set("world", 1);
    net::Json filter = net::Json::Array();
    filter.push(0x53);
    filter.push(1);
    filter.push(int64_t(0x81102));
    net::Json filters = net::Json::Array();
    filters.push(filter);
    search.set("filters", filters);
    const uint32_t search_seq = guest.request("room.search", search);
    auto found = guest_next([&](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kResponse && m.seq == search_seq; });
    CHECK(found && found->body["total"].as_int() == 1 && found->body["rooms"].items()[0]["id"].as_u64() == room_id);
    net::Json join = net::Json::Object();
    join.set("room", net::u64_text(room_id));
    const uint32_t join_seq = guest.request("room.join", join);
    auto joined = guest_next([&](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kResponse && m.seq == join_seq; });
    CHECK(joined && joined->code == "ok" && joined->body["me"].as_int() == 0x20);
    if (!joined) return 1;

    // The host sees the member join, reports its endpoint, and introduces the peer to the game.
    CHECK(PumpUntil([] { return !g_seen.rooms.empty(); }));
    CHECK(!g_seen.rooms.empty() && g_seen.rooms[0].event == 0x8101 && g_seen.rooms[0].member == 0x20 && g_seen.rooms[0].name == "GuestB");
    auto peer = guest_next([](const net::LobbyMessage& m) { return m.kind == net::LobbyMessage::Kind::kEvent && m.event == "peer"; });
    CHECK(peer && peer->body["member"].as_int() == 0x10 && peer->body["port"].as_int() > 0);
    CHECK(PumpUntil([] { return !g_seen.signals.empty(); }));
    CHECK(!g_seen.signals.empty() && g_seen.signals[0] == std::make_pair(uint16_t(0x20), uint16_t(0x5102)));
    int32_t status = 0;
    uint32_t peer_ip = 0;
    uint16_t peer_port = 0;
    CHECK(Fn<Status>("sceNpMatching2SignalingGetConnectionStatus")(ctx, room_id, 0x20, &status, &peer_ip, &peer_port) == 0);
    CHECK(status == 2 && __builtin_bswap32(peer_ip) == net::parse_ip("127.0.0.1") &&
          uint16_t(peer_port >> 8 | peer_port << 8) == guest_socket->port());

    // The guest's link to the host.
    net::RoomKey key{};
    std::vector<uint8_t> key_bytes;
    net::hex_decode(joined->body["room"]["key"].as_string(), key_bytes);
    CHECK(key_bytes.size() == key.size());
    std::memcpy(key.data(), key_bytes.data(), std::min(key.size(), key_bytes.size()));
    guest_socket->set_room(key, guest_id.account);
    std::vector<net::Endpoint> host_candidates = {{net::parse_ip(peer->body["ip"].as_string()), uint16_t(peer->body["port"].as_int())}};
    for (const net::Json& c : peer->body["lan"].items())
        host_candidates.push_back({net::parse_ip(c["ip"].as_string()), uint16_t(c["port"].as_int())});
    guest_socket->set_peer(g_settings.identity.account, host_candidates);
    const int guest_link = guest_socket->connect(g_settings.identity.account);

    // RudpMgr: context, bind (vport 20, mux 1), initiate to the signaled address, poll until writable.
    using RudpInit = int32_t SYSV (*)(void*, int32_t);
    using RudpCreate = int32_t SYSV (*)(void*, void*, int32_t*);
    using RudpBind = int32_t SYSV (*)(int32_t, int32_t, uint16_t, uint8_t);
    using RudpInitiate = int32_t SYSV (*)(int32_t, const uint8_t*, uint32_t, int32_t);
    using RudpPollCreate = int32_t SYSV (*)(uint64_t);
    using RudpPollControl = int32_t SYSV (*)(int32_t, int32_t, int32_t, uint16_t);
    using RudpPollWait = int32_t SYSV (*)(int32_t, void*, uint64_t, uint64_t);
    using RudpWrite = int32_t SYSV (*)(int32_t, const void*, uint64_t, uint8_t);
    using RudpRead = int32_t SYSV (*)(int32_t, void*, uint64_t, uint8_t, void*);
    using RudpOption = int32_t SYSV (*)(int32_t, int32_t, void*, uint32_t);
    CHECK(Fn<RudpInit>("sceRudpInit")(nullptr, 0x100000) == 0);
    int32_t rudp_ctx = 0;
    CHECK(Fn<RudpCreate>("sceRudpCreateContext")(nullptr, nullptr, &rudp_ctx) == 0 && rudp_ctx > 0);
    CHECK(Fn<RudpBind>("sceRudpBind")(rudp_ctx, sock, 20, 1) == 0);
    const int32_t poll = Fn<RudpPollCreate>("sceRudpPollCreate")(0x80);
    CHECK(Fn<RudpPollControl>("sceRudpPollControl")(poll, 1, rudp_ctx, 0xb) == 0);
    uint8_t remote[16] = {0x10, 2};
    Wr<uint16_t>(remote, 2, peer_port);
    Wr<uint32_t>(remote, 4, peer_ip);
    Wr<uint16_t>(remote, 8, uint16_t(0x2912));
    CHECK(Fn<RudpInitiate>("sceRudpInitiate")(rudp_ctx, remote, 16, 0) == 0);
    struct Event {
        int32_t ctx;
        uint16_t requested, returned;
    } events[8];
    uint16_t seen_events = 0;
    CHECK(PumpUntil([&] {
        const int32_t n = Fn<RudpPollWait>("sceRudpPollWait")(poll, events, 8, 0);
        for (int32_t i = 0; i < n; ++i) seen_events |= events[i].returned;
        return (seen_events & 2) != 0;
    }));
    uint32_t option = 1;
    CHECK(Fn<RudpOption>("sceRudpGetOption")(rudp_ctx, 0xe, &option, 4) == 0 && option == 0);
    CHECK(guest_socket->state(guest_link) == net::LinkState::kConnected);

    // Game messages both ways, whole and in order.
    const std::string hello_from_host(173, 'h');
    CHECK(Fn<RudpWrite>("sceRudpWrite")(rudp_ctx, hello_from_host.data(), hello_from_host.size(), 1) == int32_t(hello_from_host.size()));
    std::vector<uint8_t> got;
    CHECK(PumpUntil([&] { return guest_socket->receive(guest_link, got); }));
    CHECK(std::string(got.begin(), got.end()) == hello_from_host);
    const std::vector<uint8_t> big(0x30000, 0x5a);
    CHECK(guest_socket->send(guest_link, big.data(), big.size()));
    std::vector<uint8_t> buffer(0x40000);
    int32_t read = -1;
    CHECK(PumpUntil([&] {
        Fn<RudpPollWait>("sceRudpPollWait")(poll, events, 8, 0);
        read = Fn<RudpRead>("sceRudpRead")(rudp_ctx, buffer.data(), buffer.size(), 1, nullptr);
        return read > 0;
    }));
    CHECK(read == int32_t(big.size()) && std::memcmp(buffer.data(), big.data(), big.size()) == 0);
    CHECK(Fn<RudpRead>("sceRudpRead")(rudp_ctx, buffer.data(), buffer.size(), 1, nullptr) == int32_t(0x80770016));

    // Player cards: this PC and every player the lobby reported show a platform and port version, never a PlayStation.
    const std::string here = net::system_type_text(net::host_platform(), net::port_version());
    CHECK(online::system_type("HostA") == here);
    CHECK(online::system_type("GuestB") == here);
    CHECK(online::system_type("Stranger") == "PC");

    // The guest leaves: the host's game hears it (signaling dead, member left); then the host goes offline.
    net::Json leave = net::Json::Object();
    leave.set("room", net::u64_text(room_id));
    guest.request("room.leave", leave);
    CHECK(PumpUntil([] {
        for (const auto& r : g_seen.rooms)
            if (r.event == 0x8102 && r.member == 0x20) return true;
        return false;
    }));
    CHECK(std::find(g_seen.signals.begin(), g_seen.signals.end(), std::make_pair(uint16_t(0x20), uint16_t(0x5101))) != g_seen.signals.end());

    // Two friends host rooms: OldC sends no online protocol (a build from before it), NewD the same protocol with
    // another port version on Linux. Only NewD's room reaches the game, by friends or by search; joining OldC's is
    // refused by the lobby before any endpoint is exchanged.
    net::LobbySession self;
    net::Json self_reply;
    std::string error_text;
    CHECK(self.open(url, net::hello_body(g_settings.identity, "HostA", "HLE-TEST", false), &self_reply, &error_text));
    auto host_friend = [&](net::LobbySession& session, const char* dir, const char* name, bool old) -> uint64_t {
        const net::Identity id = net::load_identity(base / dir);
        const net::Json current = net::hello_body(id, name, "HLE-TEST", true);
        net::Json hello = net::Json::Object();
        for (const auto& [key, value] : current.members())
            if (!old || (key != "online_protocol" && key != "version" && key != "platform" && key != "client")) hello.set(key, value);
        if (!old) hello.set("version", "9.9.9"), hello.set("platform", "Linux");
        std::string code;
        const bool opened = session.open(url, hello, nullptr, &error_text);
        if (!opened) std::printf("%s: %s\n", name, error_text.c_str());
        CHECK(opened);
        net::Json add = net::Json::Object();
        add.set("code", self_reply["friend_code"].as_string());
        CHECK(session.call("friends.add", add, &code) && code == "ok");
        net::Json accept = net::Json::Object();
        accept.set("account", net::u64_text(id.account));
        CHECK(self.call("friends.accept", accept, &code) && code == "ok");
        net::Json create = net::Json::Object();
        create.set("world", 1);
        create.set("slots", 4);
        auto made = session.call("room.create", create, &code);
        net::Json presence = net::Json::Object();
        presence.set("data", net::hex_encode(info.data(), info.size()));
        CHECK(session.call("presence.set", presence, &code) && code == "ok");
        return made ? (*made)["room"]["id"].as_u64() : 0;
    };
    net::LobbySession old_session, new_session;
    const uint64_t old_room = host_friend(old_session, "old", "OldC", true);
    const uint64_t new_room = host_friend(new_session, "new", "NewD", false);
    CHECK(old_room && new_room);
    online::take_notice();
    online::friends_fetch();
    CHECK(PumpUntil([] { return !online::friends_busy(); }));
    const std::vector<online::FriendRoom> friend_rooms = online::friends_result(nullptr);
    CHECK(friend_rooms.size() == 1 && friend_rooms[0].name == "NewD");
    CHECK(online::take_notice() == "This player is using an incompatible version of Dragon's Crown Pro PC.");
    CHECK(online::system_type("NewD") == net::system_type_text("Linux", "9.9.9"));
    online::friends_fetch();
    CHECK(PumpUntil([] { return !online::friends_busy(); }));
    CHECK(online::take_notice().empty());

    uint8_t leave_request[16] = {};
    Wr<uint64_t>(leave_request, 0, room_id);
    uint32_t left = 0;
    CHECK(Fn<Request>("sceNpMatching2LeaveRoom")(ctx, leave_request, opt, &left) == 0);
    CHECK(PumpUntil([&] { return RequestById(left); }));
    uint8_t search_request[0x30] = {};
    Wr<uint32_t>(search_request, 4, 1);
    Wr<uint32_t>(search_request, 0x10, 1);
    Wr<uint32_t>(search_request, 0x14, 20);
    uint32_t searched = 0;
    CHECK(Fn<Request>("sceNpMatching2SearchRoom")(ctx, search_request, opt, &searched) == 0);
    CHECK(PumpUntil([&] { return RequestById(searched); }));
    CHECK(RequestById(searched) && RequestById(searched)->count == 1 && RequestById(searched)->room == new_room);
    const size_t signals_before = g_seen.signals.size(), rooms_before = g_seen.rooms.size();
    uint8_t join_request[16] = {};
    Wr<uint64_t>(join_request, 0, old_room);
    uint32_t refused = 0;
    CHECK(Fn<Request>("sceNpMatching2JoinRoomA")(ctx, join_request, opt, &refused) == 0);
    CHECK(PumpUntil([&] { return RequestById(refused); }));
    CHECK(RequestById(refused) && RequestById(refused)->error == int32_t(0x80550ca2));
    CHECK(online::take_notice() == "This player is using an incompatible version of Dragon's Crown Pro PC.");
    PumpUntil([] { return false; }, 300);
    CHECK(g_seen.signals.size() == signals_before && g_seen.rooms.size() == rooms_before);
    old_session.close();
    new_session.close();
    self.close();

    TestStoryHost(url, base, ctx, opt);
    TestTownHostPastOpening(url, base, ctx, opt);
    TestStoryGuest(url, base, ctx, opt);
    TestBossBattleHost(url, base, ctx, opt);
    TestBossBattleGuest(url, base, ctx, opt);
    TestAppearance(url, base, ctx, opt, my_look);

    CHECK(Fn<Close>("sceRudpTerminate")(rudp_ctx) == 0);
    CHECK(Fn<Close>("sceNetSocketClose")(sock) == 0);
    CHECK(Fn<Stop>("sceNpMatching2ContextStop")(ctx) == 0);
    CHECK(PumpUntil([] { return g_seen.context.size() >= 2; }));
    CHECK(g_seen.context.size() >= 2 && g_seen.context.back().first == 0x6f03);
    guest.stop();
    CHECK(g_integrity_calls > 0 && g_integrity_under_lock == 0 && g_integrity_from_main == 0);
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures ? 1 : 0;
}
