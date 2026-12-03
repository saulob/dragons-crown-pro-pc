// The online party pass guard (DCP-KGKAMF): the two tests of a looked-up party slot in every build that has a local image,
// the patch, what it does for a slot that is missing and for one that exists, and every refusal.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "guest_hook.h"
#include "party_pass_guard.h"

namespace fs = std::filesystem;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(condition)) {                                             \
            ++g_failures;                                               \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition);    \
        }                                                               \
    } while (0)

using Bytes = std::vector<uint8_t>;

struct Build {
    const char* key;
    const char* folder;
    bool research;
    PartyPassGuardForm form;
    uint64_t sites[2];
    uint64_t lookups[2];
};

constexpr Build kBuilds[] = {
    {"CUSA10454-1.00", "v1.03", false, PARTY_PASS_GUARD_SEAT_TEST, {0x4293ae, 0x4295fd}, {0x429388, 0x4295d8}},
    {"CUSA10454-1.01", "CUSA10454-1.01", true, PARTY_PASS_GUARD_SEAT_TEST, {0x4293ae, 0x4295fd}, {0x429388, 0x4295d8}},
    {"CUSA07001-1.00", "CUSA07001-1.00", false, PARTY_PASS_GUARD_FLAGS_TEST, {0x428634, 0x4287ff}, {0x42860b, 0x4287d6}},
    {"CUSA07001-1.02", "CUSA07001-1.02", false, PartyPassGuardForm(0), {0, 0}, {0, 0}},
    {"CUSA07001-1.03", "CUSA07001-1.03", false, PartyPassGuardForm(0), {0, 0}, {0, 0}},
    {"CUSA10209-1.00", "CUSA10209-1.00", false, PartyPassGuardForm(0), {0, 0}, {0, 0}},
    {"CUSA10209-1.02", "CUSA10209-1.02", false, PartyPassGuardForm(0), {0, 0}, {0, 0}},
    {"CUSA10487-1.03", "CUSA10487-1.03", false, PartyPassGuardForm(0), {0, 0}, {0, 0}},
};

constexpr uint64_t kEntry = 0x54c690;

void GUEST_HOOK_ABI NoHandler(GuestRegs*) {}

bool ReadBootImage(const fs::path& path, Bytes* image) {
    std::ifstream in(path, std::ios::binary);
    auto read64 = [&in]() {
        uint64_t value = 0;
        in.read(reinterpret_cast<char*>(&value), 8);
        return value;
    };
    char magic[8] = {};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "DCPBOOT1", 8) != 0) return false;
    const uint64_t size = read64();
    read64();
    const uint64_t segments = read64(), relocations = read64(), imports = read64();
    read64();
    for (int i = 0; i < 5; ++i) read64();
    const uint64_t modules = read64();
    for (uint64_t i = 0; i < modules * 7; ++i) read64();
    const uint64_t bindings = read64();
    for (uint64_t i = 0; i < bindings * 3 + segments * 3; ++i) read64();
    in.seekg(static_cast<std::streamoff>(imports * 128 + relocations * 32), std::ios::cur);
    image->resize(size);
    in.read(reinterpret_cast<char*>(image->data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(in);
}

struct Patched {
    Bytes memory;
    uint64_t size = 0;
    uint8_t* stubs = nullptr;
    size_t stub_bytes = 0;
};

Patched Prepare(const Bytes& image) {
    Patched patched;
    patched.size = image.size();
    const size_t base = (image.size() + 0xfff) / 0x1000 * 0x1000;
    patched.stub_bytes = party_pass_guard_stub_bytes();
    patched.memory.assign(base + patched.stub_bytes + 0x1000, 0);
    std::copy(image.begin(), image.end(), patched.memory.begin());
    patched.stubs = patched.memory.data() + base;
    return patched;
}

bool Untouched(const Patched& patched, const Bytes& image) {
    return std::equal(image.begin(), image.end(), patched.memory.begin());
}

int Install(Patched& patched, const char* key) {
    return party_pass_guard_install(patched.memory.data(), patched.size, kEntry, key, patched.stubs, patched.stub_bytes);
}

int32_t Rel(const Bytes& image, uint64_t at) {
    int32_t value;
    std::memcpy(&value, image.data() + at, sizeof(value));
    return value;
}

// Where the branch after a slot test lands when the slot is not a local human.
uint64_t Branch(const Bytes& image, uint64_t at, uint8_t near_opcode, uint8_t far_second) {
    if (image[at] == near_opcode) return at + 2 + uint64_t(int64_t(int8_t(image[at + 1])));
    if (image[at] == 0x0f && image[at + 1] == far_second) return at + 6 + uint64_t(int64_t(Rel(image, at + 2)));
    return 0;
}

uint64_t SkipTarget(const Bytes& image, const PartyPassGuardSites& sites, int index) {
    const uint64_t site = sites.sites[index];
    if (sites.form == PARTY_PASS_GUARD_SEAT_TEST) {
        if (image[site + 5] != 0x84 || image[site + 6] != 0xc0) return 0;
        return Branch(image, site + 7, 0x74, 0x84);
    }
    return Branch(image, site + PARTY_PASS_GUARD_FLAGS_SITE_BYTES, 0x75, 0x85);
}

// The loop's own step to the next local player: increment, compare with four, branch back.
bool NextPlayer(const Bytes& image, uint64_t at) {
    return at + 9 <= image.size() && (image[at] & 0xf8) == 0x48 && image[at + 1] == 0xff && (image[at + 2] & 0xf8) == 0xc0 &&
           (image[at + 3] & 0xf8) == 0x48 && image[at + 4] == 0x83 && image[at + 6] == 0x04;
}

void CheckRealImage(const Build& build, const Bytes& image) {
    PartyPassGuardSites sites;
    const char* why = party_pass_guard_locate(image.data(), image.size(), &sites);
    CHECK(why == nullptr);
    if (why) {
        std::printf("party pass guard %s: %s\n", build.key, why);
        return;
    }
    if (build.form) {
        CHECK(sites.form == build.form && sites.sites[0] == build.sites[0] && sites.sites[1] == build.sites[1]);
    }
    for (int i = 0; i < 2; ++i) {
        const uint64_t target = SkipTarget(image, sites, i);
        CHECK(target != 0 && NextPlayer(image, target));
    }

    Patched patched = Prepare(image);
    CHECK(Install(patched, build.key) == 1);
    const uint64_t length = sites.form == PARTY_PASS_GUARD_SEAT_TEST ? 5 : PARTY_PASS_GUARD_FLAGS_SITE_BYTES;
    size_t changed_outside = 0;
    for (size_t at = 0; at < image.size(); ++at) {
        const bool site = (at >= sites.sites[0] && at < sites.sites[0] + length) || (at >= sites.sites[1] && at < sites.sites[1] + length);
        if (patched.memory[at] != image[at] && !site) ++changed_outside;
    }
    CHECK(changed_outside == 0);
    CHECK(patched.memory[sites.sites[0]] == 0xe9 && patched.memory[sites.sites[1]] == 0xe9);
    CHECK(Install(patched, build.key) == 0);

    // Another feature's hook on the lookups ahead of the tests neither hides them nor overlaps them.
    if (build.lookups[0]) {
        Patched beside = Prepare(image);
        GuestHook hooks[2];
        for (int i = 0; i < 2; ++i) {
            hooks[i] = {"lookup", uint32_t(build.lookups[i]), 5, {0}, NoHandler};
            std::memcpy(hooks[i].original, image.data() + build.lookups[i], 5);
        }
        size_t bad = 0;
        CHECK(guest_hooks_install(beside.memory.data(), beside.size, kEntry, nullptr, hooks, 2, beside.stubs, beside.stub_bytes,
                                  &bad) == GUEST_HOOK_OK);
        CHECK(party_pass_guard_install(beside.memory.data(), beside.size, kEntry, build.key, beside.stubs + beside.stub_bytes,
                                       beside.stub_bytes) == 1);
        CHECK(beside.memory[build.lookups[0]] == 0xe9 && beside.memory[sites.sites[0]] == 0xe9);
    }
}

// The pass as the game runs it for one local player's slot, with the game's own test: a null slot is a fault.
struct Model {
    bool faulted = false;
    bool processed = false;
};

constexpr uint32_t kAiFlag = 1;

struct Slot {
    int32_t owner;
    uint32_t flags;
};

bool NativeLocalHuman(const Slot* slot, Model* model) {
    if (!slot) {
        model->faulted = true;
        return false;
    }
    return slot->owner == 0 && !(slot->flags & kAiFlag);
}

// A slot as the game's lookup and its cmovbe leave it: null when there is no seat.
void SeatTestSite(const Slot* slot, bool guarded, Model* model) {
    GuestRegs regs{};
    regs.rdi = reinterpret_cast<uint64_t>(slot);
    if (guarded) party_pass_guard_seat_test(&regs);
    const bool human = regs.skip ? regs.rax != 0 : NativeLocalHuman(slot, model);
    model->processed = human;
}

// The inline test: flags at +0x21e4 of the slot, tested against the AI bit, a set bit skipping the player.
bool InlineAiFlag(uint64_t slot, Model* model) {
    if (!slot) {
        model->faulted = true;
        return true;
    }
    uint32_t flags;
    std::memcpy(&flags, reinterpret_cast<const uint8_t*>(slot) + PARTY_PASS_GUARD_SLOT_FLAGS, sizeof(flags));
    return (flags & kAiFlag) != 0;
}

void FlagsTestSite(const void* slot_base, bool guarded, Model* model) {
    GuestRegs regs{};
    regs.rdi = reinterpret_cast<uint64_t>(slot_base);
    if (guarded) party_pass_guard_flags_test(&regs);
    model->processed = !InlineAiFlag(regs.rdi, model);
}

uint64_t g_observed = 0;
void Observer(uint64_t count) {
    g_observed = count;
}

void CheckHandlers() {
    alignas(16) static uint8_t record[0x23b0];
    std::memset(record, 0, sizeof(record));
    const Slot local{0, 0}, ai{0, kAiFlag}, remote{1, 0}, empty{-1, 0};

    for (bool guarded : {true, false}) {
        Model model;
        SeatTestSite(nullptr, guarded, &model);
        CHECK(model.faulted == !guarded && !model.processed);
    }

    for (const Slot* slot : {&local, &ai, &remote, &empty}) {
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(slot);
        regs.rax = 0x1234;
        party_pass_guard_seat_test(&regs);
        CHECK(regs.skip == 0 && regs.rax == 0x1234 && regs.rdi == reinterpret_cast<uint64_t>(slot));
        Model model;
        SeatTestSite(slot, true, &model);
        CHECK(!model.faulted && model.processed == (slot == &local));
    }

    GuestRegs missing{};
    missing.rax = 0x55;
    missing.rbx = 7;
    missing.r13 = 3;
    party_pass_guard_seat_test(&missing);
    CHECK(missing.skip == 1 && missing.rax == 0 && missing.rbx == 7 && missing.r13 == 3 && missing.rdi == 0);

    // Four local players, two of them without a seat, one a full party's local human: the others are tested as before.
    const Slot* seats[4] = {nullptr, &remote, nullptr, &local};
    int processed = 0, faults = 0;
    for (const Slot* seat : seats) {
        Model model;
        SeatTestSite(seat, true, &model);
        processed += model.processed;
        faults += model.faulted;
    }
    CHECK(processed == 1 && faults == 0);

    party_pass_guard_set_observer(Observer);
    g_observed = 0;
    GuestRegs again{};
    party_pass_guard_seat_test(&again);
    CHECK(g_observed != 0);
    const uint64_t before = g_observed;
    party_pass_guard_seat_test(&again);
    CHECK(g_observed == before + 1);
    GuestRegs seated{};
    seated.rdi = reinterpret_cast<uint64_t>(&local);
    party_pass_guard_seat_test(&seated);
    CHECK(g_observed == before + 1);
    party_pass_guard_set_observer(nullptr);
    GuestRegs quiet{};
    party_pass_guard_seat_test(&quiet);
    CHECK(quiet.skip == 1);

    // The inline test: a missing slot is answered with one the AI bit skips, a slot that exists is read as it is.
    for (bool guarded : {true, false}) {
        Model model;
        FlagsTestSite(nullptr, guarded, &model);
        CHECK(model.faulted == !guarded && !model.processed);
    }
    for (uint32_t flags : {0u, 1u, 2u, 0xffffffffu}) {
        std::memset(record, 0, sizeof(record));
        std::memcpy(record + PARTY_PASS_GUARD_SLOT_FLAGS, &flags, sizeof(flags));
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(record);
        party_pass_guard_flags_test(&regs);
        CHECK(regs.rdi == reinterpret_cast<uint64_t>(record) && regs.skip == 0);
        Model model;
        FlagsTestSite(record, true, &model);
        CHECK(!model.faulted && model.processed == !(flags & kAiFlag));
    }
    GuestRegs flags_missing{};
    flags_missing.rax = 0x77;
    flags_missing.rbx = 9;
    party_pass_guard_flags_test(&flags_missing);
    CHECK(flags_missing.rdi != 0 && flags_missing.skip == 0 && flags_missing.rax == 0x77 && flags_missing.rbx == 9);
    uint32_t seen_flags, seen_owner;
    int32_t seen_pad;
    std::memcpy(&seen_flags, reinterpret_cast<const uint8_t*>(flags_missing.rdi) + PARTY_PASS_GUARD_SLOT_FLAGS, 4);
    std::memcpy(&seen_owner, reinterpret_cast<const uint8_t*>(flags_missing.rdi) + PARTY_PASS_GUARD_SLOT_OWNER, 4);
    std::memcpy(&seen_pad, reinterpret_cast<const uint8_t*>(flags_missing.rdi) + PARTY_PASS_GUARD_SLOT_PAD, 4);
    CHECK((seen_flags & kAiFlag) != 0 && seen_owner == 0xffffffffu && seen_pad == 0xff);
}

// A synthetic image with the two slot tests laid out as `form` has them.
struct Layout {
    PartyPassGuardForm form;
    bool second_register;
};

void Append(Bytes& out, std::initializer_list<uint8_t> bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void AppendRel(Bytes& out, int64_t target, uint64_t end_of_instruction_at) {
    const int32_t rel = int32_t(target - int64_t(end_of_instruction_at));
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&rel);
    out.insert(out.end(), p, p + 4);
}

constexpr uint64_t kLookupAt = 0x1000, kLocalHumanAt = 0x1100, kSiteFirst = 0x2000, kSiteSecond = 0x2200, kLoopAt = 0x2400;

void PlantFunctions(Bytes& image) {
    const Bytes lookup = {0x81, 0xfe, 0xff, 0x00, 0x00, 0x00, 0x75, 0x06, 0xb8, 0xff, 0xff, 0xff, 0xff, 0xc3};
    const Bytes human = {0x48, 0x8b, 0x8f, 0xe0, 0x21, 0x00, 0x00, 0x85, 0xc9, 0x75, 0x11, 0x48, 0x8d, 0x15, 0x6e, 0xe9, 0xbe, 0x00,
                         0x48, 0xc1, 0xe9, 0x20, 0xb0, 0x01, 0x85, 0x0a, 0x74, 0x02, 0x31, 0xc0, 0xc3};
    std::copy(lookup.begin(), lookup.end(), image.begin() + kLookupAt);
    std::copy(human.begin(), human.end(), image.begin() + kLocalHumanAt);
    const Bytes next = {0x49, 0xff, 0xc7, 0x49, 0x83, 0xff, 0x04, 0x0f, 0x85, 0, 0, 0, 0};
    std::copy(next.begin(), next.end(), image.begin() + kLoopAt);
}

// Returns the offset the guard hooks.
uint64_t PlantSite(Bytes& image, uint64_t at, const Layout& layout) {
    Bytes code;
    code.push_back(0xe8);
    AppendRel(code, kLookupAt, at + 5);
    Append(code, {0x48, 0x98});
    const bool seat_test = layout.form == PARTY_PASS_GUARD_SEAT_TEST;
    if (layout.second_register) {
        Append(code, {0x48, 0x69, 0xc8, 0xb0, 0x23, 0x00, 0x00, 0x83, 0xf8, 0x03, 0x49, 0x8d, 0x84, 0x0e, 0xa8, 0x00, 0x00, 0x00});
        if (seat_test) Append(code, {0xbb, 0x00, 0x00, 0x00, 0x00, 0x48, 0x0f, 0x46, 0xd8, 0x48, 0x89, 0xdf});
        else Append(code, {0x48, 0x0f, 0x46, 0xf8});
    } else {
        if (seat_test) Append(code, {0x41, 0xbd, 0x00, 0x00, 0x00, 0x00});
        else Append(code, {0xbf, 0x00, 0x00, 0x00, 0x00});
        Append(code, {0x48, 0x69, 0xc8, 0xb0, 0x23, 0x00, 0x00, 0x83, 0xf8, 0x03, 0x48, 0x8d, 0x84, 0x0b, 0xa8, 0x00, 0x00, 0x00});
        if (seat_test) Append(code, {0x4c, 0x0f, 0x46, 0xe8, 0x4c, 0x89, 0xef});
        else Append(code, {0x48, 0x0f, 0x46, 0xf8});
    }
    uint64_t site;
    if (seat_test) {
        site = at + code.size();
        code.push_back(0xe8);
        AppendRel(code, kLocalHumanAt, at + code.size() + 4);
        Append(code, {0x84, 0xc0, 0x0f, 0x84});
        AppendRel(code, kLoopAt, at + code.size() + 4);
    } else {
        Append(code, {0x48, 0x8d, 0x05, 0x10, 0x00, 0x00, 0x00});
        site = at + code.size();
        Append(code, {0x8b, 0x00, 0x85, 0x87, 0xe4, 0x21, 0x00, 0x00, 0x0f, 0x85});
        AppendRel(code, kLoopAt, at + code.size() + 4);
    }
    std::copy(code.begin(), code.end(), image.begin() + at);
    return site;
}

Bytes Synthetic(const Layout& first, const Layout& second, uint64_t* sites = nullptr) {
    Bytes image(0x4000, 0x90);
    PlantFunctions(image);
    const uint64_t a = PlantSite(image, kSiteFirst, first), b = PlantSite(image, kSiteSecond, second);
    if (sites) sites[0] = a, sites[1] = b;
    return image;
}

void CheckSynthetic(PartyPassGuardForm form) {
    const Layout a{form, false}, b{form, true};
    uint64_t planted[2];
    const Bytes image = Synthetic(a, b, planted);
    PartyPassGuardSites sites;
    CHECK(party_pass_guard_locate(image.data(), image.size(), &sites) == nullptr);
    CHECK(sites.form == form && sites.sites[0] == planted[0] && sites.sites[1] == planted[1]);
    for (int i = 0; i < 2; ++i) CHECK(NextPlayer(image, SkipTarget(image, sites, i)));

    Patched patched = Prepare(image);
    CHECK(Install(patched, "CUSA10454-1.01") == 1 && patched.memory[planted[0]] == 0xe9 && patched.memory[planted[1]] == 0xe9);

    // Anything not one of the supported builds is left alone.
    for (const char* key : {static_cast<const char*>(nullptr)}) {
        Patched unknown = Prepare(image);
        CHECK(Install(unknown, key) == 0 && Untouched(unknown, image));
    }

    // Too little stub space writes nothing.
    Patched cramped = Prepare(image);
    CHECK(party_pass_guard_install(cramped.memory.data(), cramped.size, kEntry, "CUSA10454-1.01", cramped.stubs,
                                   cramped.stub_bytes - 1) == 0);
    CHECK(Untouched(cramped, image));

    // One site, three sites, and sites too far apart are refused whole.
    {
        Bytes one = image;
        std::fill(one.begin() + kSiteSecond, one.begin() + kSiteSecond + 0x60, 0x90);
        Patched patched_one = Prepare(one);
        CHECK(party_pass_guard_locate(one.data(), one.size(), &sites) != nullptr && Install(patched_one, "CUSA10454-1.01") == 0 &&
              Untouched(patched_one, one));
    }
    {
        Bytes three = image;
        PlantSite(three, 0x2800, a);
        Patched patched_three = Prepare(three);
        CHECK(party_pass_guard_locate(three.data(), three.size(), &sites) != nullptr && Install(patched_three, "CUSA10454-1.01") == 0 &&
              Untouched(patched_three, three));
    }
    {
        Bytes far(0x4000 + 0x1000, 0x90);
        PlantFunctions(far);
        PlantSite(far, kSiteFirst, a);
        PlantSite(far, kSiteFirst + 0xe00, b);
        CHECK(party_pass_guard_locate(far.data(), far.size(), &sites) != nullptr);
    }
    {
        const Layout other{form == PARTY_PASS_GUARD_SEAT_TEST ? PARTY_PASS_GUARD_FLAGS_TEST : PARTY_PASS_GUARD_SEAT_TEST, true};
        Bytes mixed = image;
        std::fill(mixed.begin() + kSiteSecond, mixed.begin() + kSiteSecond + 0x60, 0x90);
        PlantSite(mixed, kSiteSecond, other);
        CHECK(party_pass_guard_locate(mixed.data(), mixed.size(), &sites) != nullptr);
    }

    // The bytes that make a slot address from the lookup's answer are all part of the match.
    static const uint8_t kImul[] = {0x48, 0x69, 0xc8, 0xb0, 0x23, 0x00, 0x00, 0x83, 0xf8, 0x03};
    const auto imul = std::search(image.begin() + kSiteFirst, image.end(), std::begin(kImul), std::end(kImul)) - image.begin();
    for (int offset : {0, 1, 3, 4, 9, 11, 12, 14, 15}) {
        Bytes mutated = image;
        mutated[size_t(imul + offset)] ^= 0x01;
        CHECK(party_pass_guard_locate(mutated.data(), mutated.size(), &sites) != nullptr);
    }

    // A predicate or lookup that is not the game's is not a site.
    Bytes no_predicate = image;
    no_predicate[kLocalHumanAt + 3] ^= 0x01;
    if (form == PARTY_PASS_GUARD_SEAT_TEST) CHECK(party_pass_guard_locate(no_predicate.data(), no_predicate.size(), &sites) != nullptr);
    Bytes no_lookup = image;
    no_lookup[kLookupAt + 2] ^= 0x01;
    CHECK(party_pass_guard_locate(no_lookup.data(), no_lookup.size(), &sites) != nullptr);

    // Another hook on the lookups ahead of the tests does not hide them.
    Bytes hooked = image;
    hooked[kSiteFirst] = 0xe9;
    hooked[kSiteSecond] = 0xe9;
    CHECK(party_pass_guard_locate(hooked.data(), hooked.size(), &sites) == nullptr && sites.sites[0] == planted[0]);
}

// The loader gives the guard only a known build's key and only while Online Play is active.
void CheckLoaderWiring() {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / "src" / "loader.c", std::ios::binary);
    const std::string loader((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(loader.find("party_pass_guard_install(image,size,entry,known_build ? build_key : NULL,") != std::string::npos);
    CHECK(loader.find("party_pass_guard_stub_area = known_build && runtime_online_active() ? party_pass_guard_stub_bytes() : 0") !=
          std::string::npos);
    std::ifstream boss(fs::path(DCP_SOURCE_DIR) / "src" / "boss_battle_hook.c", std::ios::binary);
    const std::string source((std::istreambuf_iterator<char>(boss)), std::istreambuf_iterator<char>());
    CHECK(source.find("party_pass_guard") == std::string::npos);
}

} // namespace

int main() {
    int images = 0;
    for (const Build& build : kBuilds) {
        Bytes image;
        const fs::path root = build.research ? fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image"
                                             : fs::path(DCP_SOURCE_DIR) / "build" / "image";
        if (!ReadBootImage(root / build.folder / "boot.bin", &image)) continue;
        ++images;
        CheckRealImage(build, image);
    }
    std::printf("party pass guard: %d local boot images checked\n", images);
    CheckHandlers();
    CheckSynthetic(PARTY_PASS_GUARD_SEAT_TEST);
    CheckSynthetic(PARTY_PASS_GUARD_FLAGS_TEST);
    CheckLoaderWiring();
    std::printf("party pass guard: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
