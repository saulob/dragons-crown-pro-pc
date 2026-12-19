// Online custom looks without the game: the recipe codec and its stable part ids, the room session against an in-process
// lobby that behaves like server/lobby (late join, leave, resume), the remote textures and the seat-aware hooks.
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "appearance_hooks.h"
#include "appearance_net.h"
#include "appearance_remote.h"
#include "appearance_session.h"
#include "dcp_party.h"
#include "net/json.h"

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const char* what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

using namespace dcp;
namespace an = dcp::appearance_net;
using Bytes = std::vector<uint8_t>;

an::NetPart Colored(uint8_t id, uint8_t r, uint8_t g, uint8_t b) {
    return an::NetPart{id, false, std::array<uint8_t, 3>{r, g, b}};
}
an::NetPart Hidden(uint8_t id) { return an::NetPart{id, true, std::nullopt}; }

an::Recipe Make(int klass, int base, std::vector<an::NetPart> parts) {
    return an::Recipe{uint8_t(klass), uint8_t(base), std::move(parts)};
}

Bytes Encoded(const an::Recipe& recipe) {
    return an::Encode(*an::Normalized(recipe));
}

// Fighter, base 0: Armor green, Helmet hidden, Horns blue, Shield Accent red.
an::Recipe FighterA() {
    return Make(0, 0, {Colored(1, 0x22, 0xaa, 0x55), Hidden(8), Colored(7, 0x22, 0x55, 0xff), Colored(12, 0xdd, 0x22, 0x22)});
}
an::Recipe FighterRed() { return Make(0, 0, {Colored(1, 0xcc, 0x10, 0x10)}); }

// ---- the recipe ----

void TestPartIds() {
    // The wire ids of schema 1: never renumbered, whatever the Editor's labels or table order become.
    const std::map<int, std::vector<std::pair<int, std::string>>> golden = {
        {0, {{1, "armor"}, {2, "trim"}, {3, "leather"}, {4, "eye"}, {5, "crest"}, {6, "crest_accent"}, {7, "horns"}, {8, "helmet"},
             {9, "face"}, {10, "sword"}, {11, "shield"}, {12, "shield_accent"}}},
        {1, {{1, "hair"}, {2, "skin"}, {3, "tattoo"}, {4, "eye"}, {5, "feather"}, {6, "armor"}, {7, "bikini"}, {8, "axe"}}},
        {2, {{1, "hood"}, {2, "hair"}, {3, "skin"}, {4, "eye"}, {5, "tunic"}, {6, "belt"}, {7, "collar"}, {8, "shorts"}, {9, "gloves"},
             {10, "laces"}, {11, "boots"}, {12, "quiver"}, {13, "arrows"}, {14, "bow"}}},
        {3, {{1, "beard"}, {2, "cape"}, {3, "skin"}, {4, "helmet"}, {5, "eye"}, {6, "feather"}, {7, "wrist_guards"}, {8, "belt"},
             {9, "boots"}, {10, "hammers"}}},
        {4, {{1, "hair"}, {2, "skin"}, {3, "eye"}, {4, "dress"}, {5, "bodice"}, {6, "lace"}, {7, "frills"}, {8, "hat"}, {9, "hat_band"},
             {10, "boots"}, {11, "accessories"}, {12, "staff"}}},
        {5, {{1, "robe"}, {2, "hood"}, {3, "pendant"}, {4, "hair"}, {5, "skin"}, {6, "gloves"}, {7, "belt"}, {8, "trousers"},
             {9, "boots"}, {10, "staff"}}},
    };
    for (const auto& [klass, expected] : golden) {
        const std::span<const an::PartName> table = an::PartTable(klass);
        CHECK(table.size() == expected.size());
        for (size_t i = 0; i < expected.size() && i < table.size(); ++i)
            CHECK(table[i].id == expected[i].first && table[i].key == expected[i].second);
        CHECK(table.size() <= an::kMaxParts);
        // Every Editor part travels, and nothing else does.
        const std::span<const CustomPart> parts = CustomPartsOf(CharacterClass(klass));
        CHECK(parts.size() == table.size());
        for (const CustomPart& part : parts) {
            const int id = an::PartId(klass, part.key);
            CHECK(id > 0 && an::PartKey(klass, uint8_t(id)) == part.key);
            if (part.label != part.key) CHECK(an::PartId(klass, part.label) < 0);
        }
    }
    CHECK(an::PartId(0, "Engraved Trim") < 0 && an::PartId(0, "trim") == 2);
    CHECK(an::PartId(1, "Boots & Gauntlets") < 0 && an::PartId(1, "armor") == 6);
    CHECK(an::PartKey(1, 12).empty() && an::PartKey(6, 1).empty() && an::PartTable(9).empty());
}

void TestEncodeDecode() {
    const Bytes native = Encoded(Make(2, 3, {}));
    CHECK(native == Bytes({1, 2, 3, 0}));
    CHECK(an::Decode(native)->native());

    const Bytes one = Encoded(Make(0, 0, {Colored(1, 0x22, 0xaa, 0x55)}));
    CHECK(one == Bytes({1, 0, 0, 1, 1, 2, 0x22, 0xaa, 0x55}));
    const Bytes hidden = Encoded(Make(0, 0, {Hidden(8)}));
    CHECK(hidden == Bytes({1, 0, 0, 1, 8, 1}));
    const Bytes both = Encoded(Make(0, 0, {an::NetPart{4, true, std::array<uint8_t, 3>{1, 2, 3}}}));
    CHECK(both == Bytes({1, 0, 0, 1, 4, 3, 1, 2, 3}));

    const an::Recipe a = FighterA();
    const Bytes bytes = Encoded(a);
    CHECK(bytes.size() == 4 + 5 + 2 + 5 + 5);
    const std::optional<an::Recipe> back = an::Decode(bytes);
    CHECK(back && *back == *an::Normalized(a) && an::Encode(*back) == bytes);

    // Order on the wire does not matter; the normalized recipe and its hash are the same.
    Bytes shuffled = {1, 0, 0, 4, 12, 2, 0xdd, 0x22, 0x22, 8, 1, 1, 2, 0x22, 0xaa, 0x55, 7, 2, 0x22, 0x55, 0xff};
    const std::optional<an::Recipe> other = an::Decode(shuffled);
    CHECK(other && an::Encode(*other) == bytes && an::Hash(*other) == an::Hash(a));
    std::vector<an::NetPart> reversed(a.parts.rbegin(), a.parts.rend());
    CHECK(an::Hash(Make(0, 0, reversed)) == an::Hash(a));
    CHECK(an::Hash(FighterRed()) != an::Hash(a));
    CHECK(an::Hash(Make(0, 1, a.parts)) != an::Hash(a));
    CHECK(an::Hash(Make(1, 0, {Colored(1, 0x22, 0xaa, 0x55)})) != an::Hash(Make(0, 0, {Colored(1, 0x22, 0xaa, 0x55)})));
    CHECK(an::ShortHash(an::Hash(a)).size() == 8);

    // Normalizing drops what changes nothing and what the class lacks; Encode takes only normalized recipes.
    const std::optional<an::Recipe> tidy = an::Normalized(Make(0, 0, {an::NetPart{3, false, std::nullopt}, Colored(99, 1, 1, 1), Hidden(8)}));
    CHECK(tidy && tidy->parts.size() == 1 && tidy->parts[0].id == 8);
    CHECK(an::Encode(Make(0, 0, {Hidden(8), Colored(1, 1, 1, 1)})).empty());
    CHECK(!an::Normalized(Make(6, 0, {})) && !an::Normalized(Make(0, 5, {})));

    // The largest look: every part of the class with most parts, coloured and hidden.
    an::Recipe worst = Make(2, 4, {});
    for (const an::PartName& part : an::PartTable(2)) worst.parts.push_back(an::NetPart{part.id, true, std::array<uint8_t, 3>{255, 0, 255}});
    const Bytes largest = Encoded(worst);
    CHECK(largest.size() == 4 + 14 * 5 && largest.size() <= an::kMaxBytes && largest.size() <= APPEARANCE_RECIPE_BYTES);
    CHECK(an::Decode(largest) && an::Decode(largest)->parts.size() == 14);
    std::printf("recipe sizes: one colour %zu bytes, four parts %zu bytes, worst case %zu bytes (limit %zu)\n", one.size(),
                bytes.size(), largest.size(), an::kMaxBytes);
}

void TestRefusals() {
    const auto refused = [](Bytes bytes, an::Refusal expected) {
        an::Refusal why = an::Refusal::kNone;
        return !an::Decode(bytes, &why) && why == expected;
    };
    CHECK(refused({}, an::Refusal::kEmpty));
    CHECK(refused({3, 0, 0, 0}, an::Refusal::kSchema));
    CHECK(refused({2, 0, 0, 0}, an::Refusal::kFlags));
    CHECK(refused({2, 2, 0, 1, 1, 4}, an::Refusal::kFlags));
    CHECK(refused({2, 5, 0, 1, 2, 5}, an::Refusal::kFlags));
    CHECK(refused({0, 0, 0, 0}, an::Refusal::kSchema));
    CHECK(refused({1, 0, 0}, an::Refusal::kTruncated));
    CHECK(refused({1, 6, 0, 0}, an::Refusal::kClass));
    CHECK(refused({1, 0xff, 0, 0}, an::Refusal::kClass));
    CHECK(refused({1, 0, 5, 0}, an::Refusal::kBase));
    CHECK(refused({1, 0, 0, uint8_t(an::kMaxParts + 1)}, an::Refusal::kCount));
    CHECK(refused({1, 0, 0, 1, 13, 1}, an::Refusal::kPart));
    CHECK(refused({1, 1, 0, 1, 12, 1}, an::Refusal::kPart)); // Shield Accent is no Amazon part
    CHECK(refused({1, 0, 0, 1, 0, 1}, an::Refusal::kPart));
    CHECK(refused({1, 0, 0, 2, 8, 1, 8, 1}, an::Refusal::kDuplicate));
    CHECK(refused({1, 0, 0, 2, 8, 1, 8, 2, 1, 2, 3}, an::Refusal::kDuplicate));
    CHECK(refused({1, 0, 0, 1, 8, 0}, an::Refusal::kFlags));
    CHECK(refused({1, 0, 0, 1, 8, 4}, an::Refusal::kFlags));
    CHECK(refused({1, 0, 0, 1, 8, 0x81}, an::Refusal::kFlags));
    CHECK(refused({1, 0, 0, 1, 8}, an::Refusal::kTruncated));
    CHECK(refused({1, 0, 0, 1, 1, 2, 0x22, 0xaa}, an::Refusal::kTruncated));
    CHECK(refused({1, 0, 0, 2, 8, 1}, an::Refusal::kTruncated));
    CHECK(refused({1, 0, 0, 1, 8, 1, 0}, an::Refusal::kTrailing));
    CHECK(refused({1, 0, 0, 0, 0}, an::Refusal::kTrailing));
    CHECK(refused(Bytes(an::kMaxBytes + 1, 1), an::Refusal::kTooLarge));
    for (int r = 0; r <= int(an::Refusal::kTrailing); ++r) CHECK(std::strlen(an::RefusalText(an::Refusal(r))) > 0);
}

void TestLookConversion() {
    for (const HoodStyle style : {HoodStyle::kUp, HoodStyle::kHidden}) {
        CustomLook wizard{true, 1, {}};
        wizard.SetWizardHoodStyle(style);
        const auto recipe = RecipeOfLook(CharacterClass::kWizard, 1, wizard);
        CHECK(recipe && !recipe->native());
        if (!recipe) continue;
        const auto wire = an::Encode(*recipe);
        CHECK(wire.size() == 6 && wire[0] == (style == HoodStyle::kHidden ? 1 : 2));
        CHECK(an::Decode(wire) == recipe && LookOfRecipe(*recipe) == wizard);
    }
    const auto legacy_down = an::Decode(Bytes{an::kHoodSchema, 5, 0, 1, 2, 8});
    CHECK(legacy_down && LookOfRecipe(*legacy_down).WizardHoodStyle() == HoodStyle::kOriginal);
    CustomLook look{true, 0, {}};
    look.SetPartColor("armor", Rgb{0x22, 0xaa, 0x55});
    look.SetPartHidden("helmet", true);
    look.SetPartColor("horns", Rgb{0x22, 0x55, 0xff});
    look.SetPartColor("shield_accent", Rgb{0xdd, 0x22, 0x22});
    look.parts.push_back(PartLook{"headgear", Rgb{1, 2, 3}, false}); // a key no class has any more
    const std::optional<an::Recipe> recipe = RecipeOfLook(CharacterClass::kFighter, 0, look);
    CHECK(recipe && an::Encode(*recipe) == Encoded(FighterA()));
    const CustomLook back = LookOfRecipe(*recipe);
    CHECK(back.enabled && back.base == 0 && back.parts.size() == 4);
    for (const char* key : {"armor", "helmet", "horns", "shield_accent"}) {
        const PartLook* original = look.Find(key);
        const PartLook* rebuilt = back.Find(key);
        CHECK(original && rebuilt && original->hidden == rebuilt->hidden && original->color == rebuilt->color);
    }
    CustomLook disabled = look;
    disabled.enabled = false;
    CHECK(!RecipeOfLook(CharacterClass::kFighter, 0, disabled));
    CHECK(!RecipeOfLook(CharacterClass::kFighter, 0, CustomLook{true, 0, {}}));
    CHECK(!RecipeOfLook(CharacterClass::kFighter, 7, look));
    CHECK(WeaponChanged(CharacterClass::kFighter, 1, back) && !WeaponChanged(CharacterClass::kFighter, 0, back));
}

// ---- the room ----

struct FakeSink {
    std::map<int, Bytes> looks;
    int sets = 0, clears = 0;
    std::vector<std::string> lines;
    appearance_session::Sink Make() {
        return {[this](int slot, const Bytes& recipe) {
                    looks[slot] = recipe;
                    ++sets;
                },
                [this](int slot) {
                    looks.erase(slot);
                    ++clears;
                },
                [this](const std::string& line) { lines.push_back(line); }};
    }
    bool Logged(const std::string& part) const {
        for (const std::string& line : lines)
            if (line.find(part) != std::string::npos) return true;
        return false;
    }
};

net::Json Look(const Bytes& bytes) {
    net::Json look = net::Json::Object();
    look.set("schema", int64_t(bytes.empty() ? 0 : bytes[0]));
    look.set("data", net::hex_encode(bytes.data(), bytes.size()));
    return look;
}

// The lobby's side of room.appearance, as server/lobby/src/lobby.js keeps it: per seat, relayed to the others, in the
// answers of a later join or a resume, gone with the seat.
struct MiniLobby {
    struct Seat {
        appearance_session::Session* session;
        std::string data;
    };
    uint64_t room = 4096;
    std::map<uint16_t, Seat> seats;
    uint16_t next_free() const {
        for (uint16_t id : {0x10, 0x20, 0x30, 0x40})
            if (!seats.count(id)) return id;
        return 0;
    }
    net::Json Answer(uint16_t me) const {
        net::Json list = net::Json::Array();
        for (const auto& [member, seat] : seats) {
            if (member == me || seat.data.empty()) continue;
            Bytes bytes;
            net::hex_decode(seat.data, bytes);
            net::Json entry = net::Json::Object();
            entry.set("member", int64_t(member));
            entry.set("appearance", Look(bytes));
            list.push(std::move(entry));
        }
        net::Json answer = net::Json::Object();
        answer.set("appearances", std::move(list));
        return answer;
    }
    uint16_t Join(appearance_session::Session& session) {
        const uint16_t me = next_free();
        seats[me] = Seat{&session, ""};
        session.SetCapable(true);
        session.Entered(room, me, Answer(me), false);
        return me;
    }
    void Leave(uint16_t member) {
        seats[member].session->Left();
        seats.erase(member);
        for (auto& [other, seat] : seats) seat.session->MemberLeft(member);
    }
    void Pump(uint16_t member, uint64_t now = 1000) {
        Seat& seat = seats[member];
        std::optional<net::Json> body = seat.session->TakePublish(now);
        if (!body) return;
        const net::Json& look = (*body)["appearance"];
        const std::string data = look.is_null() ? "" : look["data"].as_string();
        const bool changed = data != seat.data;
        seat.data = data;
        seat.session->PublishAnswered("ok", 0, now);
        if (!changed) return;
        for (auto& [other, peer] : seats)
            if (other != member) peer.session->Received(member, look);
    }
};

void TestSessionPublish() {
    FakeSink sink;
    appearance_session::Session session(sink.Make());
    session.SetLocal(0, Encoded(FighterA()));
    CHECK(!session.TakePublish(0)); // no room
    session.Entered(4096, 0x10, net::Json::Object(), false);
    CHECK(!session.TakePublish(0)); // the lobby never offered appearance
    session.SetCapable(true);
    std::optional<net::Json> body = session.TakePublish(0);
    CHECK(body && (*body)["room"].as_string() == "4096" && (*body)["appearance"]["schema"].as_int() == 1);
    CHECK(body && (*body)["appearance"]["data"].as_string() == net::hex_encode(Encoded(FighterA()).data(), Encoded(FighterA()).size()));
    CHECK(!session.TakePublish(0)); // one in flight
    session.PublishAnswered("ok", 0, 0);
    CHECK(sink.Logged("local publish member=0x10 class=Fighter schema=1 parts=4"));
    CHECK(!sink.Logged("22aa55") && !sink.Logged("22AA55"));
    CHECK(!session.TakePublish(10)); // unchanged
    session.SetLocal(0, Encoded(FighterA()));
    CHECK(!session.TakePublish(20));

    session.SetLocal(0, Encoded(FighterRed()));
    body = session.TakePublish(30);
    CHECK(body.has_value());
    session.PublishAnswered("limit", 30000, 30);
    CHECK(!session.TakePublish(1000));
    CHECK(session.TakePublish(30 + 30000).has_value());
    session.PublishAnswered("ok", 0, 30030);
    CHECK(!session.TakePublish(30040));

    // Native again: the lobby is told to clear.
    session.SetLocal(0, {});
    body = session.TakePublish(40000);
    CHECK(body && (*body)["appearance"].is_null());
    session.PublishAnswered("ok", 0, 40000);
    CHECK(!session.TakePublish(40001));

    // A resumed seat republishes (the lobby answers an unchanged look without spending budget); a new room starts native.
    session.SetLocal(0, Encoded(FighterA()));
    session.PublishAnswered("ok", 0, 0);
    body = session.TakePublish(50000);
    session.PublishAnswered("ok", 0, 50000);
    session.Entered(4096, 0x10, net::Json::Object(), true);
    CHECK(session.TakePublish(50001).has_value());
    session.PublishAnswered("bad_request", 0, 50001);
    CHECK(!session.TakePublish(50002)); // a refused look is not retried
    session.Left();
    CHECK(!session.TakePublish(50003));
    session.SetLocal(0, {});
    session.Entered(4097, 0x10, net::Json::Object(), false);
    CHECK(!session.TakePublish(50004));

    // A guest's own slot is what it publishes; before the game drew it there, the look it drew elsewhere.
    FakeSink guest_sink;
    appearance_session::Session guest(guest_sink.Make());
    guest.SetCapable(true);
    guest.SetLocal(0, Encoded(FighterRed()));
    guest.Entered(4096, 0x20, net::Json::Object(), false);
    body = guest.TakePublish(0);
    CHECK(body && (*body)["appearance"]["data"].as_string() == net::hex_encode(Encoded(FighterRed()).data(), Encoded(FighterRed()).size()));
    guest.PublishAnswered("ok", 0, 0);
    guest.SetLocal(1, Encoded(FighterA()));
    body = guest.TakePublish(1);
    CHECK(body && (*body)["appearance"]["data"].as_string() == net::hex_encode(Encoded(FighterA()).data(), Encoded(FighterA()).size()));
    guest.SetLocal(9, Encoded(FighterRed()));
}

void TestSessionReceive() {
    FakeSink sink;
    appearance_session::Session session(sink.Make());
    session.Received(0x20, Look(Encoded(FighterA()))); // no room yet: ignored
    CHECK(sink.sets == 0);
    session.SetCapable(true);
    session.Entered(4096, 0x10, net::Json::Object(), false);
    session.Received(0x20, Look(Encoded(FighterA())));
    CHECK(sink.looks.count(party::MemberSlot(0x20)) && sink.looks[1] == Encoded(FighterA()));
    CHECK(sink.Logged("remote member=0x20 slot=1 class=Fighter schema=1 parts=4"));
    const int sets = sink.sets;
    Bytes shuffled = {1, 0, 0, 4, 12, 2, 0xdd, 0x22, 0x22, 8, 1, 1, 2, 0x22, 0xaa, 0x55, 7, 2, 0x22, 0x55, 0xff};
    session.Received(0x20, Look(shuffled));
    CHECK(sink.sets == sets); // the same look in another order: nothing rebuilt
    session.Received(0x10, Look(Encoded(FighterRed())));
    CHECK(!sink.looks.count(0)); // our own seat is never a remote look
    session.Received(0x30, Look(Encoded(FighterRed())));
    CHECK(sink.looks[2] == Encoded(FighterRed()) && sink.looks[1] != sink.looks[2]);
    CHECK(session.PeerCount() == 2);

    // Anything invalid is native, and logged without its content.
    for (const Bytes& bad : {Bytes{1, 9, 0, 0}, Bytes{1, 0, 0, 1, 13, 1}, Bytes{1, 0, 0, 2, 8, 1, 8, 1}, Bytes{1, 0, 0, 1, 1, 2, 0x22}}) {
        session.Received(0x30, Look(Encoded(FighterRed())));
        CHECK(sink.looks.count(2));
        session.Received(0x30, Look(bad));
        CHECK(!sink.looks.count(2) && !session.PeerRecipe(0x30));
    }
    session.Received(0x30, Look(Encoded(FighterRed())));
    net::Json future = Look(Encoded(FighterRed()));
    future.set("schema", int64_t(2));
    session.Received(0x30, future);
    CHECK(!sink.looks.count(2) && sink.Logged("unknown schema"));
    session.Received(0x30, Look(Encoded(FighterRed())));
    net::Json garbage = net::Json::Object();
    garbage.set("schema", int64_t(1));
    garbage.set("data", "zz");
    session.Received(0x30, garbage);
    CHECK(!sink.looks.count(2));
    session.Received(0x30, Look(Encoded(FighterRed())));
    session.Received(0x30, net::Json());
    CHECK(!sink.looks.count(2));
    session.Received(0x30, Look(Encoded(Make(0, 0, {}))));
    CHECK(!sink.looks.count(2) && !session.PeerRecipe(0x30));
    const Bytes wizard_up{an::kHoodSchema, 5, 0, 1, 2, 4};
    session.Received(0x30, Look(wizard_up));
    CHECK(sink.looks[2] == wizard_up && sink.Logged("class=Wizard schema=2 parts=1"));
    session.Received(0x30, net::Json());
    session.Received(0x50, Look(Encoded(FighterRed()))); // not a member id
    session.Received(0x00, Look(Encoded(FighterRed())));
    CHECK(sink.looks.size() == 1);

    session.MemberLeft(0x20);
    CHECK(sink.looks.empty() && session.PeerCount() == 0);
    session.Received(0x20, Look(Encoded(FighterA())));
    session.Left();
    CHECK(sink.looks.empty());
    for (const std::string& line : sink.lines) CHECK(line.find("22aa55") == std::string::npos && line.find("dd2222") == std::string::npos);
}

// A and B in a room, C later: everyone draws everyone; a reconnect and a leave leave nothing stale.
void TestLateJoinAndReconnect() {
    FakeSink sa, sb, sc;
    appearance_session::Session a(sa.Make()), b(sb.Make()), c(sc.Make());
    MiniLobby lobby;
    a.SetLocal(0, Encoded(FighterA()));
    const uint16_t ma = lobby.Join(a);
    lobby.Pump(ma);
    b.SetLocal(0, {});
    const uint16_t mb = lobby.Join(b);
    lobby.Pump(mb);
    CHECK(ma == 0x10 && mb == 0x20);
    CHECK(sb.looks.size() == 1 && sb.looks[0] == Encoded(FighterA())); // B sees A from its join answer
    CHECK(sa.looks.empty());                                            // A sees B native

    // B customizes later: A gets the update.
    b.SetLocal(1, Encoded(FighterRed()));
    lobby.Pump(mb);
    CHECK(sa.looks.size() == 1 && sa.looks[1] == Encoded(FighterRed()));

    // C joins late with its own look: it gets A and B, they get C.
    const an::Recipe elf = Make(2, 1, {Hidden(1), Colored(14, 10, 200, 10)});
    c.SetLocal(2, Encoded(elf));
    const uint16_t mc = lobby.Join(c);
    CHECK(mc == 0x30 && sc.looks.size() == 2 && sc.looks[0] == Encoded(FighterA()) && sc.looks[1] == Encoded(FighterRed()));
    lobby.Pump(mc);
    CHECK(sa.looks[2] == Encoded(elf) && sb.looks[2] == Encoded(elf));

    // A drops and comes back as a new join: its old look goes, the new one arrives; nothing of the old seat stays.
    lobby.Leave(ma);
    CHECK(!sb.looks.count(0) && !sc.looks.count(0));
    CHECK(sa.looks.empty());
    a.SetLocal(0, Encoded(FighterRed()));
    const uint16_t again = lobby.Join(a);
    CHECK(again == 0x10 && sa.looks.size() == 2);
    lobby.Pump(again);
    CHECK(sb.looks[0] == Encoded(FighterRed()) && sc.looks[0] == Encoded(FighterRed()));

    // B's link drops while C leaves: B's resumed seat gets a snapshot without C, and B republishes its own look.
    lobby.seats.erase(mc);
    a.MemberLeft(mc);
    CHECK(sb.looks.count(2));
    b.Entered(lobby.room, mb, lobby.Answer(mb), true);
    CHECK(sb.looks.size() == 1 && sb.looks[0] == Encoded(FighterRed()) && !sb.looks.count(2));
    CHECK(b.TakePublish(5000).has_value());
}

// ---- the textures ----

struct FakeTextures {
    uint64_t now = 100000;
    std::map<std::string, std::vector<uint8_t>> served;
    std::vector<std::string> lines;
    int builds = 0;
    bool fail = false;
    size_t atlas_size = 64;
    RemoteLooks::Host Host() {
        RemoteLooks::Host host;
        host.threaded = false;
        host.now_ms = [this] { return now; };
        host.log = [this](const std::string& line) { lines.push_back(line); };
        host.serve = [this](const RemoteEntry& entry, const uint8_t* data) {
            if (data) served[entry.name] = std::vector<uint8_t>(data, data + entry.size);
            else served.erase(entry.name);
            return true;
        };
        host.build = [this](CharacterClass klass, int base, const CustomLook& look, std::string* error) -> std::optional<LookTextures> {
            ++builds;
            if (fail) {
                *error = "test failure";
                return std::nullopt;
            }
            const std::optional<an::Recipe> recipe = RecipeOfLook(klass, base, look);
            const uint8_t mark = recipe ? uint8_t(an::Hash(*recipe)) : 0;
            LookTextures textures{std::vector<uint8_t>(atlas_size, mark), {}};
            for (size_t w = 0; w < WeaponPacksOf(klass).size(); ++w)
                if (WeaponChanged(klass, WeaponPacksOf(klass)[w].weapon, look)) textures.weapons.emplace_back(w, std::vector<uint8_t>(16, uint8_t(mark + 1 + w)));
            return textures;
        };
        return host;
    }
};

std::vector<RemoteTextureSet> FakePlan() {
    std::vector<RemoteTextureSet> plan;
    for (int k = 0; k < an::kClassCount; ++k) {
        for (int base = 0; base < an::kBaseCount; ++base) {
            for (int i = 0; i < kRemoteLooksPerPreset; ++i) {
                RemoteTextureSet set{CharacterClass(k), base, i, {RemoteAtlasEntry(CharacterClass(k), base, i), 64, 0}, {}};
                for (size_t w = 0; w < WeaponPacksOf(CharacterClass(k)).size(); ++w)
                    set.weapons.push_back({RemoteWeaponEntry(CharacterClass(k), base, w, i), 16, 0});
                plan.push_back(set);
            }
        }
    }
    return plan;
}

void TestRemoteLooks() {
    CHECK(RemoteAtlasEntry(CharacterClass::kFighter, 0, 0) == "PLAYER/FIGHTER00_NET1.FTX");
    CHECK(RemoteAtlasEntry(CharacterClass::kSorceress, 4, 1) == "PLAYER/SORCERESS04_NET2.FTX");
    CHECK(RemoteWeaponEntry(CharacterClass::kFighter, 2, 1, 3) == "PLAYER/FIGHTER02_SHIELD01_NET4.FTX");
    CHECK(RemoteWeaponEntry(CharacterClass::kFighter, 2, 3, 3) == "PLAYER/FIGHTER02_SHIELD01_LOST_NET4.FTX");
    CHECK(RemoteWeaponEntry(CharacterClass::kAmazon, 0, 1, 0) == "PLAYER/AMAZON00_ARMS01_LOST_NET1.FTX");
    CHECK(RemoteWeaponEntry(CharacterClass::kElf, 0, 1, 0).empty());

    FakeTextures fake;
    RemoteLooks looks(FakePlan(), fake.Host());
    const Bytes a = Encoded(FighterA()), red = Encoded(FighterRed());
    looks.Set(1, a);
    CHECK(!looks.Of(1, 0, 0)); // not built yet: native
    looks.Drain();
    const AppearanceInstance* first = looks.Of(1, 0, 0);
    CHECK(first && std::string(first->entry) == "PLAYER/FIGHTER00_NET1.FTX" && first->remote != 0);
    CHECK(first && fake.served["PLAYER/FIGHTER00_NET1.FTX"] == std::vector<uint8_t>(64, uint8_t(an::Hash(FighterA()))));
    CHECK(first && std::string(first->weapons[1].entry) == "PLAYER/FIGHTER00_SHIELD01_NET1.FTX" &&
          std::string(first->weapons[1].native) == "PLAYER/FIGHTER00_SHIELD01.FTX" && first->weapons[0].entry[0] == 0);
    CHECK(first && Bytes(first->recipe, first->recipe + first->recipe_size) == a);
    CHECK(!looks.Of(1, 0, 1) && !looks.Of(1, 1, 0) && !looks.Of(0, 0, 0) && !looks.Of(7, 0, 0));

    // A second Fighter with another look: its own texture.
    looks.Set(2, red);
    looks.Drain();
    const AppearanceInstance* second = looks.Of(2, 0, 0);
    CHECK(second && std::string(second->entry) == "PLAYER/FIGHTER00_NET2.FTX" && second->weapons[1].entry[0] == 0);
    CHECK(fake.served["PLAYER/FIGHTER00_NET1.FTX"] != fake.served["PLAYER/FIGHTER00_NET2.FTX"]);
    CHECK(looks.Builds() == 2 && fake.builds == 2);

    // An identical recipe rebuilds nothing; the same look on another player shares the texture.
    looks.Set(1, a);
    looks.Set(3, a);
    looks.Drain();
    CHECK(fake.builds == 2 && looks.TextureOf(3) == looks.TextureOf(1) && looks.Of(3, 0, 0));
    CHECK(looks.BySerial(first->remote) == first);

    // A player leaves: its look goes, the other keeps the shared texture; an effect's old serial no longer resolves.
    const uint16_t old_serial = looks.Of(3, 0, 0)->remote;
    looks.Clear(3);
    CHECK(!looks.Of(3, 0, 0) && looks.Of(1, 0, 0) && !looks.BySerial(old_serial));

    // The same player back with the same look: no rebuild.
    looks.Set(3, a);
    looks.Drain();
    CHECK(fake.builds == 2 && looks.Of(3, 0, 0));

    // A look changing class.
    const an::Recipe dwarf = Make(3, 2, {Colored(10, 200, 0, 0)});
    looks.Set(3, Encoded(dwarf));
    looks.Drain();
    const AppearanceInstance* hammer = looks.Of(3, 3, 2);
    CHECK(hammer && std::string(hammer->entry) == "PLAYER/DWARF02_NET1.FTX" &&
          std::string(hammer->weapons[0].entry) == "PLAYER/DWARF02_ARMS01_NET1.FTX" && !looks.Of(3, 0, 0));
    // Another preset of a class has textures of its own.
    looks.Set(0, Encoded(Make(0, 3, {Colored(1, 1, 2, 3)})));
    looks.Drain();
    CHECK(looks.Of(0, 0, 3) && std::string(looks.Of(0, 0, 3)->entry) == "PLAYER/FIGHTER03_NET1.FTX");
    looks.Clear(0);

    // Released textures stay with their look for a while; a new look takes a texture never used.
    looks.Clear(1);
    looks.Clear(2);
    const an::Recipe blue = Make(0, 0, {Colored(1, 0, 0, 200)});
    looks.Set(1, Encoded(blue));
    looks.Drain();
    CHECK(looks.Of(1, 0, 0) && std::string(looks.Of(1, 0, 0)->entry) == "PLAYER/FIGHTER00_NET3.FTX");
    static_assert(kRemoteLooksPerPreset == 3);
    const an::Recipe gold = Make(0, 0, {Colored(1, 200, 160, 0)});
    looks.Set(2, Encoded(gold));
    looks.Drain();
    CHECK(!looks.Of(2, 0, 0)); // every free texture was drawn a moment ago
    fake.now += kRemoteReuseQuietMs - 1;
    looks.Drain();
    CHECK(!looks.Of(2, 0, 0));
    fake.now += 1;
    looks.Drain();
    CHECK(looks.Of(2, 0, 0) && std::string(looks.Of(2, 0, 0)->entry) == "PLAYER/FIGHTER00_NET1.FTX");
    const an::Recipe white = Make(0, 0, {Colored(1, 250, 250, 250)});
    looks.Set(0, Encoded(white));
    looks.Drain();
    CHECK(looks.Of(0, 0, 0) && std::string(looks.Of(0, 0, 0)->entry) == "PLAYER/FIGHTER00_NET2.FTX");
    looks.Clear(3);

    // Invalid recipes and failed builds leave the player native.
    looks.Set(1, Bytes{1, 0, 0, 1, 13, 1});
    CHECK(!looks.Of(1, 0, 0) && looks.TextureOf(1) < 0);
    fake.fail = true;
    looks.Set(1, Encoded(Make(4, 0, {Hidden(8)})));
    looks.Drain();
    CHECK(!looks.Of(1, 4, 0));
    fake.fail = false;
    fake.atlas_size = 65; // not the reserved size
    looks.Set(1, Encoded(Make(5, 0, {Hidden(2)})));
    looks.Drain();
    CHECK(!looks.Of(1, 5, 0));
    fake.atlas_size = 64;

    // A look nobody has worn for a while gives its memory back and is rebuilt if it returns.
    const an::Recipe green = Make(1, 4, {Colored(2, 0, 200, 0)});
    looks.Set(1, Encoded(green));
    looks.Drain();
    CHECK(fake.served.count("PLAYER/AMAZON04_NET1.FTX"));
    looks.Clear(1);
    fake.now += kRemoteKeepMs - 1;
    looks.Drain();
    CHECK(fake.served.count("PLAYER/AMAZON04_NET1.FTX"));
    fake.now += 1;
    looks.Drain();
    CHECK(!fake.served.count("PLAYER/AMAZON04_NET1.FTX"));
    const int before_return = fake.builds;
    looks.Set(1, Encoded(green));
    looks.Drain();
    CHECK(fake.builds == before_return + 1 && looks.Of(1, 1, 4));

    looks.Reset();
    for (int slot = 0; slot < kRemoteSeats; ++slot) CHECK(looks.TextureOf(slot) < 0);
    for (const std::string& line : fake.lines) CHECK(line.find("#") == std::string::npos);
}

// ---- the hooks ----

struct FakeSeat {
    std::vector<uint8_t> record = std::vector<uint8_t>(0x2200, 0);
    std::vector<uint8_t> unit = std::vector<uint8_t>(0xb00, 0);
    std::vector<uint8_t> owner = std::vector<uint8_t>(0x3a00, 0);
    FakeSeat(int slot, int seat_owner, int klass, int color, uint8_t identity) {
        record[APPEARANCE_RECORD_CLASS] = uint8_t(klass);
        record[APPEARANCE_RECORD_COLOR] = uint8_t(color);
        std::memset(record.data() + APPEARANCE_RECORD_IDENTITY, identity, APPEARANCE_IDENTITY_BYTES);
        const int32_t owner_value = seat_owner;
        std::memcpy(record.data() + APPEARANCE_SEAT_OWNER, &owner_value, 4);
        unit[0xcb] = uint8_t(klass);
        unit[0xcc] = uint8_t(color);
        const int32_t slot_value = slot;
        std::memcpy(unit.data() + 0xa70, &slot_value, 4);
        const uint64_t unit_address = Address(unit);
        std::memcpy(owner.data() + 0x9b8, &unit_address, 8);
        const uint16_t class_word = uint16_t(klass);
        std::memcpy(owner.data() + 0x39e0, &class_word, 2);
    }
    static uint64_t Address(const std::vector<uint8_t>& bytes) { return uint64_t(uintptr_t(bytes.data())); }
};

std::vector<const FakeSeat*> g_seats;
RemoteLooks* g_remote = nullptr;
std::vector<std::pair<int, const AppearanceInstance*>> g_seen;

uint64_t SeatOfUnit(uint64_t unit) {
    for (const FakeSeat* seat : g_seats)
        if (FakeSeat::Address(seat->unit) == unit) return FakeSeat::Address(seat->record);
    return 0;
}
const AppearanceInstance* RemoteOf(int slot, int klass, int color) { return g_remote->Of(slot, klass, color); }
const AppearanceInstance* RemoteSerial(uint16_t serial) { return g_remote->BySerial(serial); }
void Seen(int slot, const AppearanceInstance* instance) { g_seen.emplace_back(slot, instance); }

const char* GUEST_HOOK_ABI FakeWeaponName(int klass, uint32_t item) {
    static std::string name;
    name = item == 0 ? WeaponAtlasName(CharacterClass(klass), WeaponTexturesOf(CharacterClass(klass))[0]) : "PLAYER/ITEM_ARMS77.FTX";
    return name.c_str();
}
const char* GUEST_HOOK_ABI FakeShieldName(int klass, uint32_t item) {
    static std::string name;
    name = item == 0 && klass == 0 ? "PLAYER/FIGHTER00_SHIELD01.FTX" : "PLAYER/ITEM_SHIELD77.FTX";
    return name.c_str();
}

std::string Atlas(const FakeSeat& seat) {
    GuestRegs regs{};
    regs.rax = FakeSeat::Address(seat.unit);
    regs.rdi = seat.unit[0xcb];
    regs.rsi = seat.unit[0xcc];
    appearance_unit_atlas(&regs);
    return regs.skip ? std::string(reinterpret_cast<const char*>(uintptr_t(regs.rax))) : "native";
}

std::string Weapon(const FakeSeat& seat, int which, uint32_t item) {
    GuestRegs regs{};
    regs.rax = FakeSeat::Address(seat.unit);
    regs.rdi = seat.unit[0xcb];
    regs.rsi = item;
    if (which) appearance_unit_shield(&regs);
    else appearance_unit_weapon(&regs);
    return regs.skip ? std::string(reinterpret_cast<const char*>(uintptr_t(regs.rax))) : "native";
}

void TestHooks() {
    FakeTextures fake;
    RemoteLooks looks(FakePlan(), fake.Host());
    g_remote = &looks;
    const FakeSeat me(0, APPEARANCE_SEAT_LOCAL, 0, 0, 0x11), host_a(1, APPEARANCE_SEAT_REMOTE, 0, 0, 0x11),
        b(2, APPEARANCE_SEAT_REMOTE, 0, 0, 0x22), plain(3, APPEARANCE_SEAT_REMOTE, 2, 1, 0x33);
    g_seats = {&me, &host_a, &b, &plain};
    appearance_hooks_set_record_of_unit(SeatOfUnit);
    appearance_hooks_set_weapon_names(FakeWeaponName, FakeShieldName);
    AppearanceInstance mine{};
    std::memset(mine.identity, 0x11, sizeof(mine.identity));
    mine.klass = 0;
    mine.color = 0;
    std::snprintf(mine.entry, sizeof(mine.entry), "PLAYER/FIGHTER00_D1C01_AAAAAAAA.FTX");
    const Bytes my_recipe = Encoded(FighterRed());
    std::memcpy(mine.recipe, my_recipe.data(), my_recipe.size());
    mine.recipe_size = uint8_t(my_recipe.size());
    appearance_hooks_set_instances(&mine, 1);

    // Offline: the saved character's look follows its identity, as before.
    appearance_hooks_set_online(nullptr, nullptr, nullptr);
    CHECK(Atlas(me) == mine.entry && Atlas(host_a) == mine.entry && Atlas(b) == "native");

    // Online: remote seats wear their player's look, ours only in our seat, even for a copied save.
    appearance_hooks_set_online(RemoteOf, RemoteSerial, Seen);
    CHECK(Atlas(me) == mine.entry);
    CHECK(!g_seen.empty() && g_seen.back().first == 0 && g_seen.back().second == &mine);
    CHECK(Atlas(host_a) == "native" && Atlas(b) == "native" && Atlas(plain) == "native");
    looks.Set(1, Encoded(FighterA()));
    looks.Set(2, Encoded(Make(0, 0, {Colored(1, 200, 0, 0), Colored(10, 0, 0, 255)})));
    looks.Drain();
    CHECK(Atlas(host_a) == "PLAYER/FIGHTER00_NET1.FTX" && Atlas(b) == "PLAYER/FIGHTER00_NET2.FTX");
    CHECK(Atlas(plain) == "native");

    // Weapons: only where the game would draw the default one, as for a saved look.
    CHECK(Weapon(host_a, 1, 0) == "PLAYER/FIGHTER00_SHIELD01_NET1.FTX" && Weapon(host_a, 0, 0) == "native");
    CHECK(Weapon(host_a, 1, 5) == "native");
    CHECK(Weapon(b, 0, 0) == "PLAYER/FIGHTER00_ARMS01_NET2.FTX" && Weapon(b, 0, 7) == "native" && Weapon(b, 1, 0) == "native");

    // A native character in our seat is reported native.
    FakeSeat other_me(0, APPEARANCE_SEAT_LOCAL, 1, 2, 0x44);
    g_seats.push_back(&other_me);
    CHECK(Atlas(other_me) == "native" && g_seen.back().first == 0 && g_seen.back().second == nullptr);
    // A seat that is no other player's keeps the offline rule, and is not reported as ours.
    FakeSeat empty(1, -1, 0, 0, 0x11);
    g_seats.push_back(&empty);
    const size_t reported = g_seen.size();
    CHECK(Atlas(empty) == mine.entry && g_seen.size() == reported);

    // Effects follow their owner's look while that look is current.
    std::vector<uint8_t> effect(0x3900, 0);
    const uint64_t effect_address = FakeSeat::Address(effect);
    const auto copy_look = [&](const FakeSeat& owner) {
        GuestRegs regs{};
        regs.rdi = effect_address;
        regs.rsi = FakeSeat::Address(owner.owner);
        appearance_effect_copy(&regs);
        const uint16_t klass = owner.unit[0xcb], color = owner.unit[0xcc];
        std::memcpy(effect.data() + 0x38e8, &klass, 2);
        std::memcpy(effect.data() + 0x38ea, &color, 2);
    };
    const auto effect_atlas = [&]() -> std::string {
        GuestRegs regs{};
        regs.rdi = effect_address;
        appearance_effect_atlas(&regs);
        return regs.skip ? std::string(reinterpret_cast<const char*>(uintptr_t(regs.rax))) : "native";
    };
    copy_look(host_a);
    CHECK(effect_atlas() == "PLAYER/FIGHTER00_NET1.FTX");
    copy_look(me);
    CHECK(effect_atlas() == mine.entry);
    copy_look(b);
    CHECK(effect_atlas() == "PLAYER/FIGHTER00_NET2.FTX");
    // Issue #107: an effect given its actor's own class and preset (an Elf's arrow) wears the actor's seat look, remote ones too.
    const auto clone_look = [&](const FakeSeat& actor) {
        GuestRegs regs{};
        regs.rdi = effect_address;
        regs.r12 = FakeSeat::Address(actor.owner);
        regs.rsi = actor.unit[0xcb];
        regs.rdx = actor.unit[0xcc];
        appearance_effect_clone(&regs);
        appearance_effect_set(&regs);
        const uint16_t klass = actor.unit[0xcb], color = actor.unit[0xcc];
        std::memcpy(effect.data() + 0x38e8, &klass, 2);
        std::memcpy(effect.data() + 0x38ea, &color, 2);
    };
    clone_look(host_a);
    CHECK(effect_atlas() == "PLAYER/FIGHTER00_NET1.FTX");
    clone_look(me);
    CHECK(effect_atlas() == mine.entry);
    clone_look(plain);
    CHECK(effect_atlas() == "native");
    clone_look(b);
    CHECK(effect_atlas() == "PLAYER/FIGHTER00_NET2.FTX");
    // Teleport's second actor, in no seat, wears its caster's look while that player's look is current.
    FakeSeat twin(-1, -1, 0, 0, 0);
    const auto teleport = [&](const FakeSeat& caster) {
        GuestRegs regs{};
        regs.rdi = FakeSeat::Address(twin.unit) + 0x1e8;
        regs.rsi = FakeSeat::Address(caster.unit) + 0x1e8;
        appearance_double_equipment(&regs);
    };
    CHECK(Atlas(twin) == "native");
    teleport(host_a);
    CHECK(Atlas(twin) == "PLAYER/FIGHTER00_NET1.FTX" && Weapon(twin, 1, 0) == "PLAYER/FIGHTER00_SHIELD01_NET1.FTX");
    teleport(me);
    CHECK(Atlas(twin) == mine.entry);
    teleport(b);
    CHECK(Atlas(twin) == "PLAYER/FIGHTER00_NET2.FTX");
    // A weapon out of the hands: each player's own, never ours on a copied save.
    const auto lost = [](const FakeSeat& actor, const char* native) -> std::string {
        GuestRegs regs{};
        regs.rbx = FakeSeat::Address(actor.owner);
        regs.rdx = uint64_t(uintptr_t(native));
        appearance_lost_preload(&regs);
        return reinterpret_cast<const char*>(uintptr_t(regs.rdx));
    };
    const char* const sword = "player/fighter00_arms01_lost.ftx";
    const char* const shield = "player/fighter00_shield01_lost.ftx";
    CHECK(lost(host_a, shield) == "PLAYER/FIGHTER00_SHIELD01_LOST_NET1.FTX" && lost(host_a, sword) == sword);
    CHECK(lost(b, sword) == "PLAYER/FIGHTER00_ARMS01_LOST_NET2.FTX" && lost(b, shield) == shield);
    CHECK(lost(me, sword) == sword && lost(plain, sword) == sword);
    looks.Clear(2);
    CHECK(effect_atlas() == "native" && Atlas(b) == "native" && Atlas(twin) == "native" && lost(b, sword) == sword);
    GuestRegs made{};
    made.rbx = FakeSeat::Address(twin.unit);
    appearance_unit_slot_init(&made);

    appearance_hooks_set_online(nullptr, nullptr, nullptr);
    appearance_hooks_set_instances(nullptr, 0);
    appearance_hooks_set_record_of_unit(nullptr);
    appearance_hooks_set_weapon_names(nullptr, nullptr);
    g_seats.clear();
    g_remote = nullptr;
}

// Issue #107: weapons out of the hands online, through the game's own calls for their record and their owner.
int HoldRemote(uint16_t serial) { return g_remote->Hold(serial); }
const AppearanceInstance* HeldRemote(uint16_t serial) { return g_remote->Held(serial); }
void ReleaseRemote(uint16_t serial) { g_remote->Release(serial); }

struct GroundWeapon {
    std::vector<uint8_t> object = std::vector<uint8_t>(0x3c90, 0);
    uint64_t address() const { return FakeSeat::Address(object); }
};

struct Field {
    static constexpr const char* kTextures[] = {"player/fighter00_arms01_lost.ftx", "player/fighter00_shield01_lost.ftx", "player/fighter00_arms03_lost.ftx"};
    std::map<int, const FakeSeat*> players; // by the id the game gives the unit
    std::vector<uint8_t> table = std::vector<uint8_t>(0x178, 0), unit = std::vector<uint8_t>(0x10, 0), entry = std::vector<uint8_t>(0x1e8, 0),
                         link = std::vector<uint8_t>(0x98, 0), record = std::vector<uint8_t>(0x10, 0);
};
Field* g_field = nullptr;

void PutWord(std::vector<uint8_t>& block, size_t at, uint64_t value) { std::memcpy(block.data() + at, &value, 8); }
uint64_t GUEST_HOOK_ABI TextureRecord(int32_t index) {
    if (index < 0) return 0;
    PutWord(g_field->record, 8, uint64_t(uintptr_t(Field::kTextures[index])));
    return FakeSeat::Address(g_field->record);
}
uint64_t GUEST_HOOK_ABI ItemRecord(uint64_t item) {
    int32_t index = 0;
    std::memcpy(&index, reinterpret_cast<const void*>(uintptr_t(item)), 4);
    return TextureRecord(index);
}
uint64_t GUEST_HOOK_ABI UnitsOf(uint64_t unit) { return unit; }
uint64_t ActorOfId(int id) {
    const auto found = g_field->players.find(id);
    return found == g_field->players.end() ? 0 : FakeSeat::Address(found->second->owner);
}
uint64_t GUEST_HOOK_ABI ShotOwner(uint64_t shot) {
    int16_t id = 0;
    std::memcpy(&id, reinterpret_cast<const void*>(uintptr_t(shot + 0x392c)), 2);
    return ActorOfId(id);
}
uint64_t GUEST_HOOK_ABI UnitOfId(uint64_t, int32_t id) {
    const uint64_t actor = ActorOfId(id);
    if (!actor) return 0;
    PutWord(g_field->entry, 0x1e0, actor);
    PutWord(g_field->link, 0x90, FakeSeat::Address(g_field->entry));
    return FakeSeat::Address(g_field->link);
}

std::string Asked(void(GUEST_HOOK_ABI* handler)(GuestRegs*), const GroundWeapon& weapon) {
    GuestRegs regs{};
    regs.rdi = weapon.address();
    handler(&regs);
    return regs.skip ? std::string(reinterpret_cast<const char*>(uintptr_t(regs.rax))) : "native";
}
std::string Dropped(const GroundWeapon& weapon) { return Asked(appearance_lost_drop, weapon); }
std::string Thrown(const GroundWeapon& weapon) { return Asked(appearance_lost_shot, weapon); }
void Gone(const GroundWeapon& weapon) {
    GuestRegs regs{};
    regs.rdi = weapon.address();
    appearance_actor_resources(&regs);
}
std::string Drop(GroundWeapon& weapon, int32_t owner, int32_t index) {
    Gone(weapon);
    const uint64_t unit = FakeSeat::Address(g_field->unit);
    std::memcpy(weapon.object.data() + 0x9b8, &unit, 8);
    std::memcpy(weapon.object.data() + 0x2984, &index, 4);
    std::memcpy(weapon.object.data() + 0x29d8, &owner, 4);
    return Dropped(weapon);
}
std::string Throw(GroundWeapon& weapon, int16_t owner, int32_t index) {
    Gone(weapon);
    std::memcpy(weapon.object.data() + 0x392c, &owner, 2);
    std::memcpy(weapon.object.data() + 0x3c84, &index, 4);
    return Thrown(weapon);
}

void TestWeaponsOutliveTheirPlayer() {
    const an::Recipe blue = Make(0, 0, {Colored(10, 0, 0, 255), Colored(11, 0, 200, 0)}), red = Make(0, 0, {Colored(10, 255, 0, 0)}),
                     gold = Make(0, 0, {Colored(10, 200, 160, 0)}), white = Make(0, 0, {Colored(10, 250, 250, 250)});
    const std::string arms = "PLAYER/FIGHTER00_ARMS01_LOST_NET", shield = "PLAYER/FIGHTER00_SHIELD01_LOST_NET", ftx = ".FTX";
    FakeTextures fake;
    RemoteLooks looks(FakePlan(), fake.Host());
    g_remote = &looks;
    Field field;
    g_field = &field;
    PutWord(field.table, 0x170, uint64_t(uintptr_t(&UnitsOf)));
    PutWord(field.unit, 0, FakeSeat::Address(field.table));
    const FakeSeat me(0, APPEARANCE_SEAT_LOCAL, 0, 0, 0x11), a(1, APPEARANCE_SEAT_REMOTE, 0, 0, 0x22), b(2, APPEARANCE_SEAT_REMOTE, 0, 0, 0x22),
        c(3, APPEARANCE_SEAT_REMOTE, 0, 0, 0x44);
    g_seats = {&me, &a, &b, &c};
    field.players = {{0, &me}, {1, &a}, {2, &b}, {3, &c}};
    AppearanceInstance mine{};
    std::memset(mine.identity, 0x11, sizeof(mine.identity));
    std::snprintf(mine.entry, sizeof(mine.entry), "PLAYER/FIGHTER00_D1C01_AAAAAAAA.FTX");
    std::snprintf(mine.lost[0].native, sizeof(mine.lost[0].native), "PLAYER/FIGHTER00_ARMS01_LOST.FTX");
    std::snprintf(mine.lost[0].entry, sizeof(mine.lost[0].entry), "PLAYER/FIGHTER00_ARMS01_LOST_D1C01_AAAAAAAA.FTX");
    appearance_hooks_set_instances(&mine, 1);
    appearance_hooks_set_record_of_unit(SeatOfUnit);
    appearance_hooks_set_online(RemoteOf, RemoteSerial, Seen);
    const AppearanceLostCalls calls{TextureRecord, ShotOwner, ItemRecord, UnitOfId};
    appearance_hooks_set_lost_calls(&calls);
    const AppearanceRemoteHolds holds{HoldRemote, HeldRemote, ReleaseRemote};
    appearance_hooks_set_remote_holds(&holds);

    looks.Set(1, Encoded(blue));
    looks.Set(2, Encoded(red));
    looks.Drain();
    GroundWeapon sword, guard, second, other, local;
    CHECK(Drop(sword, 1, 0) == arms + "1" + ftx && Drop(guard, 1, 1) == shield + "1" + ftx && Throw(second, 1, 0) == arms + "1" + ftx);
    CHECK(Drop(other, 2, 0) == arms + "2" + ftx && Drop(local, 0, 0) == mine.lost[0].entry);

    // Its player leaves: every weapon already out keeps its look and the look's texture stays, however long it lies there.
    looks.Clear(1);
    field.players.erase(1);
    const auto all_kept = [&] {
        return Dropped(sword) == arms + "1" + ftx && Dropped(guard) == shield + "1" + ftx && Thrown(second) == arms + "1" + ftx &&
               Dropped(other) == arms + "2" + ftx && Dropped(local) == mine.lost[0].entry;
    };
    CHECK(Atlas(a) == "native" && all_kept());
    const std::vector<uint8_t> painted = fake.served[arms + "1" + ftx];
    CHECK(!painted.empty());
    fake.now += 3 * kRemoteKeepMs;
    looks.Drain();
    CHECK(all_kept() && fake.served[arms + "1" + ftx] == painted);

    // Another player takes the seat: the old weapons do not become theirs, theirs are their own, and the held texture is
    // not rewritten for a third look even when no other is free.
    field.players[1] = &a;
    looks.Set(1, Encoded(gold));
    looks.Set(3, Encoded(white));
    looks.Drain();
    CHECK(Atlas(a) == "PLAYER/FIGHTER00_NET3.FTX" && Atlas(c) == "native");
    fake.now += 3 * kRemoteKeepMs;
    looks.Drain();
    CHECK(Atlas(c) == "native" && all_kept() && fake.served[arms + "1" + ftx] == painted);
    GroundWeapon theirs;
    CHECK(Drop(theirs, 1, 0) == arms + "3" + ftx && all_kept());

    // The texture is given up only with the last weapon that wears it; then the look waiting for one is drawn.
    Gone(sword);
    Gone(guard);
    looks.Drain();
    CHECK(Atlas(c) == "native" && Thrown(second) == arms + "1" + ftx);
    Gone(second);
    Gone(second); // once per weapon, however often it is released
    looks.Drain();
    CHECK(Atlas(c) == "native"); // drawn a moment ago
    fake.now += kRemoteReuseQuietMs;
    looks.Drain();
    CHECK(Atlas(c) == "PLAYER/FIGHTER00_NET1.FTX");
    CHECK(Dropped(other) == arms + "2" + ftx && Dropped(theirs) == arms + "3" + ftx);
    // A new object at a released weapon's address starts over: a native weapon, another item, nobody's.
    CHECK(Drop(sword, 1, 2) == "native" && Drop(guard, 3, 1) == "native" && Throw(second, 7, 0) == "native" && Drop(second, -1, 0) == "native");

    // Reconnecting with the same look while a weapon lies there: the same texture, nothing rebuilt, one look each.
    const int builds = fake.builds;
    looks.Clear(2);
    CHECK(Dropped(other) == arms + "2" + ftx && Drop(sword, 2, 0) == "native");
    looks.Set(2, Encoded(red));
    looks.Drain();
    CHECK(fake.builds == builds && Atlas(b) == "PLAYER/FIGHTER00_NET2.FTX" && Drop(sword, 2, 0) == arms + "2" + ftx);
    Gone(other);
    looks.Clear(2);
    fake.now += 3 * kRemoteKeepMs;
    looks.Drain();
    CHECK(Dropped(sword) == arms + "2" + ftx && fake.served.count(arms + "2" + ftx));

    // Two players with one identical character share a texture; either one leaving takes nothing from the other's weapons.
    looks.Set(2, Encoded(gold));
    looks.Drain();
    CHECK(looks.TextureOf(1) == looks.TextureOf(2) && Drop(other, 2, 0) == arms + "3" + ftx);
    looks.Clear(1);
    CHECK(Dropped(theirs) == arms + "3" + ftx && Dropped(other) == arms + "3" + ftx);
    looks.Clear(2);
    Gone(theirs);
    fake.now += 3 * kRemoteKeepMs;
    looks.Drain();
    CHECK(Dropped(other) == arms + "3" + ftx && fake.served.count(arms + "3" + ftx));

    // A player changing looks: the weapon on the ground keeps the old one, the next one wears the new one.
    looks.Set(2, Encoded(red));
    looks.Drain();
    GroundWeapon before;
    CHECK(Drop(before, 2, 0) == arms + "2" + ftx);
    looks.Clear(3);
    fake.now += kRemoteReuseQuietMs;
    looks.Set(2, Encoded(blue));
    looks.Drain();
    CHECK(Dropped(before) == arms + "2" + ftx && Drop(guard, 2, 0) == arms + "1" + ftx);

    // Nothing is left behind once every weapon and player is gone.
    looks.Reset();
    for (const GroundWeapon* weapon : {&sword, &guard, &second, &other, &theirs, &before, &local}) Gone(*weapon);
    fake.now += kRemoteKeepMs;
    looks.Drain();
    CHECK(fake.served.empty());
    for (const uint16_t serial : {uint16_t(1), uint16_t(2), uint16_t(3)}) CHECK(!looks.Held(serial) && !looks.Hold(serial));
    CHECK(!looks.Hold(0) && !looks.Hold(0x7fff) && !looks.Held(0x7fff));
    looks.Release(1);

    // More weapons than the hooks track: some follow their player again, and no texture stays held.
    fake.now += kRemoteReuseQuietMs;
    looks.Set(1, Encoded(blue));
    looks.Drain();
    std::vector<GroundWeapon> many(400);
    for (GroundWeapon& weapon : many) CHECK(Drop(weapon, 1, 0) == arms + std::to_string(looks.TextureOf(1) % kRemoteLooksPerPreset + 1) + ftx);
    looks.Clear(1);
    for (const GroundWeapon& weapon : many) Gone(weapon);
    fake.now += kRemoteKeepMs;
    looks.Drain();
    CHECK(fake.served.empty());

    appearance_hooks_set_remote_holds(nullptr);
    appearance_hooks_set_lost_calls(nullptr);
    appearance_hooks_set_online(nullptr, nullptr, nullptr);
    appearance_hooks_set_instances(nullptr, 0);
    appearance_hooks_set_record_of_unit(nullptr);
    g_seats.clear();
    g_remote = nullptr;
    g_field = nullptr;
}

// The loaders wire the holds next to the online looks, on every platform.
void TestHoldsAreWired() {
    for (const char* file : {"src/loader.c", "android/native/game_patches_android.c"}) {
        std::ifstream in(std::string(DCP_SOURCE_DIR) + "/" + file, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("appearance_hooks_set_online(dcp_remote_appearance_of") != std::string::npos);
        CHECK(text.find("appearance_hooks_set_remote_holds(dcp_remote_appearance_holds());") != std::string::npos);
    }
}

// The game's seat lookup without record_of_unit, as in the shipped game: the unit's virtual 0xd0 returns the game,
// whose party holds the seats. On Android (FEX) that virtual is x86-64 code and must go through the guest call adapter;
// a direct call was the SIGILL in appearance_unit_weapon.
struct VtableGame {
    std::vector<uint8_t> game = std::vector<uint8_t>(0x100, 0);
    std::vector<uint8_t> seats = std::vector<uint8_t>(0xa8 + 4 * 0x23b0, 0);
    std::vector<uint8_t> vtable = std::vector<uint8_t>(0x100, 0);
    std::vector<uint8_t> unit = std::vector<uint8_t>(0xb00, 0);
};
VtableGame* g_vtable_game = nullptr;
int g_direct_game_of = 0;
std::vector<uintptr_t> g_adapter_calls;

uint64_t GUEST_HOOK_ABI GameOfUnit(uint64_t unit) {
    ++g_direct_game_of;
    return unit == FakeSeat::Address(g_vtable_game->unit) ? FakeSeat::Address(g_vtable_game->game) : 0;
}

uint64_t TranslatedCall(uintptr_t function, const uint64_t* args, unsigned count) {
    g_adapter_calls.push_back(function);
    if (function == uintptr_t(&GameOfUnit) && count == 1)
        return args[0] == FakeSeat::Address(g_vtable_game->unit) ? FakeSeat::Address(g_vtable_game->game) : 0;
    if (function == uintptr_t(&FakeWeaponName) && count == 2)
        return uint64_t(uintptr_t(FakeWeaponName(int(int32_t(args[0])), uint32_t(args[1]))));
    return 0;
}

void TestSeatLookupTranslated() {
    VtableGame world;
    g_vtable_game = &world;
    const uint64_t seats = FakeSeat::Address(world.seats), game_of = uint64_t(uintptr_t(&GameOfUnit));
    std::memcpy(world.game.data() + 0x80, &seats, 8);
    std::memcpy(world.vtable.data() + 0xd0, &game_of, 8);
    const uint64_t vtable = FakeSeat::Address(world.vtable);
    std::memcpy(world.unit.data(), &vtable, 8);
    const int32_t slot = 1;
    std::memcpy(world.unit.data() + 0xa70, &slot, 4);
    world.unit[0xcb] = 0;
    world.unit[0xcc] = 0;
    uint8_t* record = world.seats.data() + 0xa8 + slot * 0x23b0;
    record[APPEARANCE_RECORD_CLASS] = 0;
    record[APPEARANCE_RECORD_COLOR] = 0;
    std::memset(record + APPEARANCE_RECORD_IDENTITY, 0x5a, APPEARANCE_IDENTITY_BYTES);

    AppearanceInstance mine{};
    std::memset(mine.identity, 0x5a, sizeof(mine.identity));
    std::snprintf(mine.entry, sizeof(mine.entry), "PLAYER/FIGHTER00_D1C01_BBBBBBBB.FTX");
    std::snprintf(mine.weapons[0].entry, sizeof(mine.weapons[0].entry), "PLAYER/FIGHTER00_ARMS01_BBBBBBBB.FTX");
    std::snprintf(mine.weapons[0].native, sizeof(mine.weapons[0].native), "%s",
                  WeaponAtlasName(CharacterClass(0), WeaponTexturesOf(CharacterClass(0))[0]).c_str());
    appearance_hooks_set_instances(&mine, 1);
    appearance_hooks_set_online(nullptr, nullptr, nullptr);
    appearance_hooks_set_record_of_unit(nullptr);
    appearance_hooks_set_weapon_names(FakeWeaponName, FakeShieldName);

    g_direct_game_of = 0;
    g_adapter_calls.clear();
    guest_hooks_set_guest_call(TranslatedCall);
    GuestRegs regs{};
    regs.rax = FakeSeat::Address(world.unit);
    regs.rdi = 0;
    regs.rsi = 0;
    appearance_unit_weapon(&regs);
    const std::string weapon = regs.skip ? reinterpret_cast<const char*>(uintptr_t(regs.rax)) : "native";
    guest_hooks_set_guest_call(nullptr);
    CHECK(g_direct_game_of == 0);
    CHECK(!g_adapter_calls.empty() && g_adapter_calls.front() == uintptr_t(&GameOfUnit));
    CHECK(weapon == mine.weapons[0].entry);

    // Natively the same lookup is the plain call, once: the party is cached after it.
    appearance_hooks_set_record_of_unit(nullptr);
    for (int i = 0; i < 2; ++i) {
        GuestRegs atlas{};
        atlas.rax = FakeSeat::Address(world.unit);
        appearance_unit_atlas(&atlas);
        CHECK(atlas.skip && std::string(reinterpret_cast<const char*>(uintptr_t(atlas.rax))) == mine.entry);
    }
    CHECK(g_direct_game_of == 1);

    appearance_hooks_set_instances(nullptr, 0);
    appearance_hooks_set_record_of_unit(nullptr);
    appearance_hooks_set_weapon_names(nullptr, nullptr);
    g_vtable_game = nullptr;
}

// Session to textures to hooks, as the loader wires them: B draws A's look in A's seat.
void TestEndToEnd() {
    FakeTextures fake;
    RemoteLooks looks(FakePlan(), fake.Host());
    appearance_session::Session b(appearance_session::Sink{
        [&](int slot, const Bytes& recipe) { looks.Set(slot, recipe); },
        [&](int slot) { looks.Clear(slot); },
        nullptr});
    appearance_session::Session a(appearance_session::Sink{nullptr, nullptr, nullptr});
    MiniLobby lobby;
    a.SetLocal(0, Encoded(FighterA()));
    const uint16_t ma = lobby.Join(a);
    lobby.Pump(ma);
    const uint16_t mb = lobby.Join(b);
    looks.Drain();
    const FakeSeat seat_a(party::MemberSlot(ma), APPEARANCE_SEAT_REMOTE, 0, 0, 0x11);
    g_seats = {&seat_a};
    g_remote = &looks;
    appearance_hooks_set_record_of_unit(SeatOfUnit);
    appearance_hooks_set_online(RemoteOf, RemoteSerial, Seen);
    CHECK(Atlas(seat_a) == "PLAYER/FIGHTER00_NET1.FTX");
    CHECK(fake.served["PLAYER/FIGHTER00_NET1.FTX"] == std::vector<uint8_t>(64, uint8_t(an::Hash(FighterA()))));
    lobby.Leave(ma);
    CHECK(Atlas(seat_a) == "native");
    lobby.Leave(mb);
    appearance_hooks_set_online(nullptr, nullptr, nullptr);
    appearance_hooks_set_record_of_unit(nullptr);
    g_seats.clear();
    g_remote = nullptr;
}

} // namespace

int main() {
    TestPartIds();
    TestEncodeDecode();
    TestRefusals();
    TestLookConversion();
    TestSessionPublish();
    TestSessionReceive();
    TestLateJoinAndReconnect();
    TestRemoteLooks();
    TestHooks();
    TestWeaponsOutliveTheirPlayer();
    TestHoldsAreWired();
    TestSeatLookupTranslated();
    TestEndToEnd();
    std::printf("appearance online tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
