/* DEBUG_SAULO: temporary Cooking Camp entry and diagnostics, US 1.00 only. */
#include "debug_cooking_camp.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "boss_battle.h"
#include "cooking_capture.h"

#define TAG "DEBUG_SAULO cooking camp: "

enum {
    US_IMAGE_BYTES = 18841696,
    US_ENTRY = 0x54c690,
    FN_REQUEST = 0x30c70,
    FN_INN_PARTY = 0x3ac840,
    FN_PLAY_DATA = 0x81810,
    FN_GENERATE = 0x89020,
    FN_TIER = 0x81980,
    FN_PLAN_SET_ID = 0x8bc50,
    FN_PLAN_SET_AI = 0x8bd10,
    TABLE_ROUND_NAMES = 0x6a9eff,
    TABLE_INGREDIENT_COUNTS = 0x6a98e8,
    TABLE_INGREDIENTS_A = 0xbdb1f0,
    TABLE_INGREDIENTS_B = 0xbdb580,
    TABLE_INGREDIENTS_C = 0xbdb890,
    INGREDIENT_RECORD = 0x3c
};

enum {
    CONTEXT_SAVE = 0xe8,
    CONTEXT_PARTY = 0x80,
    SCENE_ROUND = 0x108,
    SCENE_BOSS_BLOCK = 0x93b0,
    PLAY_LIST = 0xa480,
    PLAY_PLAN = 0xaf1e4,
    PLAY_TUTORIAL_SEEN = 0x2d,
    PLAN_BYTES = 0x28,
    LIST_RECORDS = 0x4a,
    LIST_RECORD_SIZE = 0x21d0,
    RECORD_LEVEL = 0x26,
    RECORD_CLASS = 0x27,
    RECORD_VOICE = 0x29,
    RECORD_ID = 0x1f6c,
    FIRST_ADVENTURER = 0x10,
    LAST_ADVENTURER = 0x2d,
    GENERATE_ATTEMPTS = 16,
    CLASSES = 6,
    PARTY_SEATS = 4,
    PARTY_SEAT_BASE = 0xa8,
    PARTY_SEAT_SIZE = 0x23b0,
    SEAT_KIND = 0x21e0,
    SEAT_FLAGS = 0x21e4,
    HOTKEY_FRESH_MS = 2000,
    CAMP_TIMEOUT_FRAMES = 900,
    LOG_CAP = 240,
    CAMP_ROUND_FIRST = 11,
    CAMP_ROUND_LAST = 13
};

typedef enum { STATE_OFF, STATE_READY, STATE_REQUESTED, STATE_CAMP, STATE_LEAVING } State;

#define ENTRY_SITE(name, at) {name, at, 6, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}}

static const DebugCookingSite kSites[] = {
    ENTRY_SITE("camp scene", 0x3772e0),
    ENTRY_SITE("camp manager", 0x378f50),
    ENTRY_SITE("camp message", 0x37b8e0),
    ENTRY_SITE("camp action", 0x38f380),
    ENTRY_SITE("camp eat", 0x38c0c0),
    ENTRY_SITE("camp reaction voice", 0x378660),
    {"camp cook stage", 0x38f726, 7, {0xc7, 0x43, 0x3c, 0x01, 0x00, 0x00, 0x00}},
    {"camp score", 0x37ba8f, 7, {0x45, 0x01, 0xb7, 0xec, 0x0a, 0x00, 0x00}},
    {"next round request", 0x430eae, 5, {0xe8, 0xbd, 0xfd, 0xbf, 0xff}},
};
enum { SITE_COUNT = sizeof(kSites) / sizeof(kSites[0]) };

typedef struct {
    uint32_t offset;
    uint8_t length;
    uint8_t bytes[18];
} Function;

static const Function kFunctions[] = {
    {FN_INN_PARTY, 18, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28, 0xe8}},
    {FN_GENERATE, 18, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x58, 0x23}},
    {FN_PLAY_DATA, 7, {0x0f, 0xb6, 0x87, 0x15, 0xeb, 0x20, 0x00}},
    {FN_TIER, 7, {0x8a, 0x87, 0x14, 0xeb, 0x20, 0x00, 0xc3}},
    {FN_PLAN_SET_ID, 7, {0x83, 0xfe, 0x03, 0x77, 0x34, 0x39, 0x17}},
    {FN_PLAN_SET_AI, 8, {0x83, 0xfe, 0x03, 0x77, 0x07, 0x48, 0x63, 0xc6}},
};

static const char kRounds[DEBUG_COOKING_CAMPS][17] = {"round/Camp_A.brb", "round/Camp_B.brb", "round/Camp_C.brb"};
static const uint32_t kRoundNameAt[DEBUG_COOKING_CAMPS] = {TABLE_ROUND_NAMES, TABLE_ROUND_NAMES + 0x16, TABLE_ROUND_NAMES + 0x27};
static const uint32_t kIngredientsAt[DEBUG_COOKING_CAMPS] = {TABLE_INGREDIENTS_A, TABLE_INGREDIENTS_B, TABLE_INGREDIENTS_C};
static const uint32_t kIngredientCounts[DEBUG_COOKING_CAMPS] = {15, 13, 17};
static const char *const kClasses[CLASSES] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};
/* Per dungeon round, the route its boss ingredient needs; -1 where two ingredients use different routes. */
static const int8_t kBossValues[DEBUG_COOKING_BOSS_ROUNDS] = {2, 1, 1, 1, 1, 2, -1, 2, -1};

static const uint8_t *image_base;
static DebugCookingFunctions game;
static _Atomic int state = STATE_OFF;
static _Atomic int pending_camp = -1;
static _Atomic uint64_t pending_ms;
static int camp_variant, boss_route, session_solo, tutorial_kept;
static unsigned boss_rounds;
static unsigned requested_frames, session_number;
static uint64_t party_address, scene_address;
static uint8_t boss_block_backup[DEBUG_COOKING_BOSS_ROUNDS * 8];
static int boss_block_saved, boss_block_logged;

int debug_cooking_camp_enabled(const char *value) {
    return value && value[0] == '1' && !value[1];
}

int debug_cooking_camp_hotkey(int scancode, int modifiers) {
    if (scancode == DEBUG_COOKING_SOLO_SCANCODE) return modifiers == DEBUG_COOKING_MOD_CTRL ? DEBUG_COOKING_SOLO : -1;
    const int camp = scancode - DEBUG_COOKING_FIRST_SCANCODE;
    if (camp < 0 || camp >= DEBUG_COOKING_CAMPS) return -1;
    return modifiers == DEBUG_COOKING_MOD_CTRL ? camp : -1;
}

int debug_cooking_tutorial_keep(const char *value) {
    return value && value[0] == '1' && !value[1];
}

int debug_cooking_boss_route(const char *value) {
    if (!value || !value[0] || value[1]) return 1;
    return value[0] == '0' ? 0 : value[0] == '2' ? 2 : 1;
}

unsigned debug_cooking_boss_rounds(const char *value) {
    const unsigned all = (1u << DEBUG_COOKING_BOSS_ROUNDS) - 1u;
    if (!value || !value[0]) return all;
    if (!strcmp(value, "none")) return 0;
    if (strncmp(value, "only:", 5)) return all;
    unsigned mask = 0;
    for (const char *c = value + 5; *c; ++c) {
        if (*c == ',') continue;
        if (*c < '0' || *c >= '0' + DEBUG_COOKING_BOSS_ROUNDS) return all;
        mask |= 1u << (*c - '0');
    }
    return mask;
}

int debug_cooking_boss_value(int round, int route) {
    if (route < 1 || route > 2 || round < 0 || round >= DEBUG_COOKING_BOSS_ROUNDS) return 0;
    return kBossValues[round] > 0 ? kBossValues[round] : route;
}

int debug_cooking_camp_distinct(const DebugCookingAdventurer *pool, int count, int lead_class) {
    uint8_t seen[CLASSES] = {0};
    int distinct = 0;
    for (int i = 0; pool && i < count; ++i) {
        const int c = pool[i].class_index;
        if (c < 0 || c >= CLASSES || c == lead_class || seen[c]) continue;
        seen[c] = 1;
        ++distinct;
    }
    return distinct;
}

int debug_cooking_camp_pick(const DebugCookingAdventurer *pool, int count, int lead_class, int *picked, int want) {
    enum { MAX_POOL = 80 };
    if (!pool || !picked || count <= 0 || count > MAX_POOL || want <= 0) return 0;
    uint8_t used[MAX_POOL] = {0};
    uint8_t taken[CLASSES] = {0};
    if (lead_class >= 0 && lead_class < CLASSES) taken[lead_class] = 1;
    int n = 0;
    for (int i = 0; i < count && n < want; ++i) {
        const int c = pool[i].class_index;
        if (c < 0 || c >= CLASSES || taken[c]) continue;
        taken[c] = used[i] = 1;
        picked[n++] = i;
    }
    for (int i = 0; i < count && n < want; ++i) {
        const int c = pool[i].class_index;
        if (c < 0 || c >= CLASSES || used[i]) continue;
        used[i] = 1;
        picked[n++] = i;
    }
    return n;
}

size_t debug_cooking_camp_sites(const DebugCookingSite **sites) {
    if (sites) *sites = kSites;
    return SITE_COUNT;
}

int debug_cooking_camp_verify(const uint8_t *image, uint64_t size) {
    if (!image || size != US_IMAGE_BYTES) return 0;
    for (size_t i = 0; i < SITE_COUNT; ++i)
        if (memcmp(image + kSites[i].offset, kSites[i].original, kSites[i].length)) return 0;
    for (size_t i = 0; i < sizeof(kFunctions) / sizeof(kFunctions[0]); ++i)
        if (memcmp(image + kFunctions[i].offset, kFunctions[i].bytes, kFunctions[i].length)) return 0;
    for (int i = 0; i < DEBUG_COOKING_CAMPS; ++i) {
        if (memcmp(image + kRoundNameAt[i], kRounds[i], sizeof(kRounds[i]))) return 0;
        uint32_t count;
        memcpy(&count, image + TABLE_INGREDIENT_COUNTS + 4 * i, sizeof(count));
        if (count != kIngredientCounts[i]) return 0;
    }
    int32_t rel;
    memcpy(&rel, image + 0x430eae + 1, sizeof(rel));
    return 0x430eae + 5 + (int64_t)rel == FN_REQUEST;
}

static uint64_t u64_at(uint64_t address) {
    uint64_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static int32_t i32_at(uint64_t address) {
    int32_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static int16_t i16_at(uint64_t address) {
    int16_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static uint32_t u32_at(uint64_t address) {
    return (uint32_t)i32_at(address);
}

static uint8_t u8_at(uint64_t address) {
    return *(const uint8_t *)(uintptr_t)address;
}

static uint64_t now_ms(void) {
    struct timespec now;
    return timespec_get(&now, TIME_UTC) ? (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u : 0;
}

static const char *state_text(int value) {
    static const char *const names[] = {"off", "ready", "requested", "in camp", "leaving"};
    return value >= STATE_OFF && value <= STATE_LEAVING ? names[value] : "?";
}

const char *debug_cooking_camp_state_name(void) {
    return state_text(atomic_load(&state));
}

static unsigned created_logged, manager_logged, message_logged, action_logged, eat_logged, voice_logged, stage_logged,
    score_logged;

static int capped(unsigned *count) {
    return (*count)++ < LOG_CAP;
}

static void reset_session_logs(void) {
    created_logged = manager_logged = message_logged = action_logged = eat_logged = voice_logged = stage_logged =
        score_logged = 0;
}

static const char *seat_role(uint64_t seat) {
    const int32_t kind = i32_at(seat + SEAT_KIND);
    if (kind == -1) return "empty";
    if (kind != 0) return "remote";
    return u32_at(seat + SEAT_FLAGS) & 1 ? "AI" : "human";
}

static void log_party(const char *when, int *humans, int *ai) {
    int h = 0, a = 0;
    if (!party_address) return;
    printf(TAG "party %s:", when);
    for (int i = 0; i < PARTY_SEATS; ++i) {
        const uint64_t seat = party_address + PARTY_SEAT_BASE + (uint64_t)i * PARTY_SEAT_SIZE;
        const char *role = seat_role(seat);
        if (i32_at(seat + SEAT_KIND) == -1) {
            printf(" [%d empty]", i);
            continue;
        }
        h += !strcmp(role, "human");
        a += !strcmp(role, "AI");
        printf(" [%d %s class=%d level=%u voice=%u id=%d]", i, role, (int8_t)u8_at(seat + RECORD_CLASS),
               u8_at(seat + RECORD_LEVEL) + 1u, u8_at(seat + RECORD_VOICE), i32_at(seat + RECORD_ID));
    }
    putchar('\n');
    if (humans) *humans = h;
    if (ai) *ai = a;
}

static void log_ingredients(int variant) {
    if (!image_base || variant < 0 || variant >= DEBUG_COOKING_CAMPS) return;
    printf(TAG "ingredients of camp %c (item id/boss gate group, -1 always present):", 'A' + variant);
    for (uint32_t i = 0; i < kIngredientCounts[variant]; ++i) {
        const uint8_t *record = image_base + kIngredientsAt[variant] + (size_t)i * INGREDIENT_RECORD;
        int32_t id, gate;
        memcpy(&id, record, sizeof(id));
        memcpy(&gate, record + 4, sizeof(gate));
        printf(" %d/%d", id, gate);
    }
    putchar('\n');
}

static void apply_boss_block(uint64_t scene) {
    if (!boss_route || !scene) return;
    uint8_t *block = (uint8_t *)(uintptr_t)(scene + SCENE_BOSS_BLOCK);
    if (!boss_block_saved) {
        memcpy(boss_block_backup, block, sizeof(boss_block_backup));
        boss_block_saved = 1;
    }
    for (int round = 0; round < DEBUG_COOKING_BOSS_ROUNDS; ++round) {
        const int offered = boss_rounds >> round & 1u;
        const int32_t value = offered ? debug_cooking_boss_value(round, boss_route) : 0;
        memcpy(block + 8 * round, &value, sizeof(value));
        block[8 * round + 4] = (uint8_t)offered;
    }
    if (!boss_block_logged) printf(TAG "boss ingredients offered for rounds 0x%03x (route %d where a boss has two)\n", boss_rounds, boss_route);
    boss_block_logged = 1;
}

static void restore_boss_block(void) {
    if (boss_block_saved && scene_address)
        memcpy((void *)(uintptr_t)(scene_address + SCENE_BOSS_BLOCK), boss_block_backup, sizeof(boss_block_backup));
    boss_block_saved = boss_block_logged = 0;
}

static void GUEST_HOOK_ABI camp_scene_hook(GuestRegs *regs) {
    int expected = STATE_REQUESTED;
    atomic_compare_exchange_strong(&state, &expected, STATE_CAMP);
    if (debug_cooking_camp_active()) apply_boss_block(scene_address);
    if (!capped(&created_logged)) return;
    int humans = 0, ai = 0;
    printf(TAG "camp initialization: scene object %#llx, camp %c\n", (unsigned long long)regs->rdi, 'A' + camp_variant);
    log_party("at camp creation", &humans, &ai);
    const int wanted_ai = session_solo ? 0 : DEBUG_COOKING_COMPANIONS;
    printf(TAG "party initialization result: %d human, %d AI (wanted 1 and %d)%s\n", humans, ai, wanted_ai,
           humans == 1 && ai == wanted_ai ? "" : " MISMATCH");
    log_ingredients(camp_variant);
}

static void GUEST_HOOK_ABI camp_manager_hook(GuestRegs *regs) {
    if (!capped(&manager_logged)) return;
    printf(TAG "camp manager %#llx created\n", (unsigned long long)regs->rdi);
}

int debug_cooking_camp_message_type(uint64_t message) {
    return message ? i16_at(message + 0x10) : -1;
}

/* The camp handlers switch on the signed word at +0x10; the high word is not part of the type. */
static void GUEST_HOOK_ABI camp_message_hook(GuestRegs *regs) {
    static const char *const names[] = {"?", "?", "ADDSCORE_REQUEST", "ADDSCORE_NOTIFY", "ADDBUFFDISP_REQUEST",
                                        "ADDBUFFDISP_NOTIFY", "heartbeat", "REST_TIME_ZERO_REQUEST",
                                        "REST_TIME_ZERO_NOTIFY", "CURSOR_ON_OFF_REQUEST", "CURSOR_ON_OFF_NOTIFY",
                                        "EAT_UPDATE", "?", "COOK_STATE_SHARE"};
    const int type = debug_cooking_camp_message_type(regs->rsi);
    if (type >= 0 && type != 6) cooking_capture_message("camp manager 0x37b8e0", regs->rdi, regs->rsi);
    if (type < 0 || type == 6 || !capped(&message_logged)) return;
    printf(TAG "message type %d (%s)\n", type, (size_t)type < sizeof(names) / sizeof(names[0]) ? names[type] : "?");
}

/* The receiver is shared by every camp message class; only type 0, DC_CAMPCMD_REQUEST, holds the sub-command. */
static void GUEST_HOOK_ABI camp_action_hook(GuestRegs *regs) {
    const int type = debug_cooking_camp_message_type(regs->rsi);
    if (type >= 0 && type != 6) cooking_capture_message("camp receiver 0x38f380", regs->rdi, regs->rsi);
    if (type != 0 || !capped(&action_logged)) return;
    printf(TAG "camp action sub=%u\n", u8_at(regs->rsi + 0x2e));
}

static void GUEST_HOOK_ABI camp_eat_hook(GuestRegs *regs) {
    char fields[64];
    snprintf(fields, sizeof(fields), "\"character\":\"0x%llx\"", (unsigned long long)regs->rdi);
    cooking_capture_event("EAT_CALL", -1, fields);
    if (!capped(&eat_logged)) return;
    printf(TAG "eat: character %#llx\n", (unsigned long long)regs->rdi);
}

static void GUEST_HOOK_ABI camp_voice_hook(GuestRegs *regs) {
    char fields[48];
    const int seat = (int)(int32_t)regs->rsi;
    snprintf(fields, sizeof(fields), "\"reaction\":%d", (int)(int32_t)regs->rdx);
    cooking_capture_event("REACTION", seat >= 0 && seat < 4 ? seat : -1, fields);
    if (!capped(&voice_logged)) return;
    printf(TAG "reaction: seat %d reaction %d\n", (int)(int32_t)regs->rsi, (int)(int32_t)regs->rdx);
}

static void GUEST_HOOK_ABI camp_stage_hook(GuestRegs *regs) {
    if (!regs->rbx) return;
    char fields[48];
    const int seat = i32_at(regs->rbx + 8);
    snprintf(fields, sizeof(fields), "\"previous\":%d,\"stage\":1", i32_at(regs->rbx + 0x3c));
    cooking_capture_event("COOK_STAGE", seat >= 0 && seat < 4 ? seat : -1, fields);
    if (!capped(&stage_logged)) return;
    printf(TAG "cook stage of seat %d: %d -> 1\n", i32_at(regs->rbx + 8), i32_at(regs->rbx + 0x3c));
}

/* The site joins three paths and rax is a seat record only on one of them; the score message is in rbx. */
static void GUEST_HOOK_ABI camp_score_hook(GuestRegs *regs) {
    if (!regs->rbx) return;
    char fields[48];
    const int seat = i32_at(regs->rbx + 0x28);
    snprintf(fields, sizeof(fields), "\"amount\":%d,\"score_seat\":%d", (int)(int32_t)regs->r14, seat);
    cooking_capture_event("SCORE_ADDED", seat >= 0 && seat < 4 ? seat : -1, fields);
    if (!capped(&score_logged)) return;
    printf(TAG "score %+d, seat %d\n", (int)(int32_t)regs->r14, i32_at(regs->rbx + 0x28));
}

static void GUEST_HOOK_ABI next_round_hook(GuestRegs *regs) {
    if (atomic_load(&state) != STATE_CAMP) return;
    const uint64_t scene = regs->rbx;
    if (!scene || scene != scene_address) return;
    const int32_t round = i32_at(scene + SCENE_ROUND);
    if (round < CAMP_ROUND_FIRST || round > CAMP_ROUND_LAST) return;
    regs->rsi = (uint64_t)(uintptr_t)boss_battle_inn_entry.round;
    regs->rdx = (uint32_t)boss_battle_inn_entry.stage;
    regs->rcx = (uint32_t)boss_battle_inn_entry.entry;
    regs->r8 = (uint64_t)(uintptr_t)boss_battle_inn_entry.stage_name;
    regs->r9 = 0;
    atomic_store(&state, STATE_LEAVING);
    puts(TAG "camp completion: the next round request is redirected to the Inn");
}

static const GuestHookHandler kHandlers[SITE_COUNT] = {
    camp_scene_hook, camp_manager_hook, camp_message_hook, camp_action_hook, camp_eat_hook,
    camp_voice_hook, camp_stage_hook,   camp_score_hook,   next_round_hook};

const GuestHookHandler *debug_cooking_camp_handlers(void) {
    return kHandlers;
}

int debug_cooking_camp_town_return(void) {
    int expected = STATE_CAMP;
    if (!atomic_compare_exchange_strong(&state, &expected, STATE_LEAVING)) return 0;
    puts(TAG "camp completion: the return to Hydeland is redirected to the Inn");
    return 1;
}

int debug_cooking_camp_variant(void) {
    return debug_cooking_camp_active() ? camp_variant : -1;
}

int debug_cooking_camp_solo(void) {
    return debug_cooking_camp_active() && session_solo;
}

int debug_cooking_camp_tutorial_kept(void) {
    return debug_cooking_camp_active() && tutorial_kept;
}

int debug_cooking_camp_active(void) {
    const int now = atomic_load(&state);
    return now >= STATE_REQUESTED && now <= STATE_LEAVING;
}

size_t debug_cooking_camp_stub_bytes(const char *game_key) {
    if (!game_key || strcmp(game_key, "CUSA10454-1.00") || !debug_cooking_camp_enabled(getenv(DEBUG_COOKING_CAMP_ENV))) return 0;
    return SITE_COUNT * guest_hook_stub_size();
}

void debug_cooking_camp_arm(const DebugCookingFunctions *functions) {
    game = *functions;
    boss_route = debug_cooking_boss_route(getenv(DEBUG_COOKING_BOSS_ENV));
    boss_rounds = debug_cooking_boss_rounds(getenv(DEBUG_COOKING_BOSS_ENV));
    atomic_store(&pending_camp, -1);
    session_number = requested_frames = 0;
    boss_block_saved = boss_block_logged = 0;
    atomic_store(&state, STATE_READY);
    printf(TAG "debug hotkeys enabled: Ctrl+F3 camp A alone (reference capture, no AI), Ctrl+F4 camp A, Ctrl+F5 camp B, "
              "Ctrl+F6 camp C (one human and %d AI companions); boss ingredients %s; camp tutorial %s\n",
           DEBUG_COOKING_COMPANIONS,
           !boss_route ? "as the game has them" : !boss_rounds ? "none (every boss ingredient withheld)" : boss_rounds == 0x1ffu ? "all offered" : "offered for the chosen rounds only",
           debug_cooking_tutorial_keep(getenv(DEBUG_COOKING_TUTORIAL_ENV)) ? "kept" : "skipped");
}

int debug_cooking_camp_install(uint8_t *image, uint64_t size, uint64_t entry, const char *game_key, int online,
                               uint8_t *stubs, size_t stubs_size) {
    atomic_store(&state, STATE_OFF);
    if (!debug_cooking_camp_enabled(getenv(DEBUG_COOKING_CAMP_ENV))) return 0;
    if (!game_key || strcmp(game_key, "CUSA10454-1.00")) {
        printf(TAG "off: only CUSA10454 1.00 is supported (%s)\n", game_key ? game_key : "unknown build");
        return 0;
    }
    if (online) {
        puts(TAG "off: online play is active; the debug camp is offline only");
        return 0;
    }
    if (!debug_cooking_camp_verify(image, size) || entry != US_ENTRY) {
        puts(TAG "off: the image is not the verified US 1.00 executable");
        return 0;
    }
    GuestHook hooks[SITE_COUNT];
    for (size_t i = 0; i < SITE_COUNT; ++i) {
        hooks[i] = (GuestHook){kSites[i].name, kSites[i].offset, kSites[i].length, {0}, kHandlers[i]};
        memcpy(hooks[i].original, kSites[i].original, kSites[i].length);
    }
    const GuestImageId id = {US_IMAGE_BYTES, US_ENTRY};
    size_t bad = 0;
    const GuestHookStatus status = guest_hooks_install(image, size, entry, &id, hooks, SITE_COUNT, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        printf(TAG "off: hooks not installed: %s (%s)\n", guest_hook_status_text(status), hooks[bad].name);
        return 0;
    }
    image_base = image;
    const DebugCookingFunctions functions = {
        (DebugCookingRequestFn)(uintptr_t)(image + FN_REQUEST),     (DebugCookingInnPartyFn)(uintptr_t)(image + FN_INN_PARTY),
        (DebugCookingPlayDataFn)(uintptr_t)(image + FN_PLAY_DATA),  (DebugCookingGenerateFn)(uintptr_t)(image + FN_GENERATE),
        (DebugCookingTierFn)(uintptr_t)(image + FN_TIER),           (DebugCookingPlanFn)(uintptr_t)(image + FN_PLAN_SET_ID),
        (DebugCookingPlanFn)(uintptr_t)(image + FN_PLAN_SET_AI)};
    debug_cooking_camp_arm(&functions);
    return 1;
}

int debug_cooking_camp_key(int scancode, int repeat, int modifiers, int input_owned) {
    const int camp = debug_cooking_camp_hotkey(scancode, modifiers);
    const int now = atomic_load(&state);
    if (camp < 0 || now == STATE_OFF) return 0;
    if (repeat) return 1;
    if (input_owned) return 0;
    if (camp == DEBUG_COOKING_SOLO) puts(TAG "hotkey pressed: Ctrl+F3, camp A alone (reference capture)");
    else printf(TAG "hotkey pressed: Ctrl+F%d, camp %c\n", scancode - DEBUG_COOKING_FIRST_SCANCODE + 4, 'A' + camp);
    if (now != STATE_READY) {
        printf(TAG "ignored: a camp session is %s; finish it first\n", state_text(now));
        return 1;
    }
    atomic_store(&pending_ms, now_ms());
    atomic_store(&pending_camp, camp);
    return 1;
}

#define REJECT(why)                              \
    do {                                         \
        printf(TAG "not started: %s\n", (why));  \
        return;                                  \
    } while (0)

static void end_session(const char *why) {
    cooking_capture_end(why);
    restore_boss_block();
    printf(TAG "temporary party cleanup: seats and adventurers are discarded with the campaign snapshot (%s)\n", why);
    boss_battle_debug_session_end();
    puts(TAG "campaign and roster restored, saves released");
    atomic_store(&state, STATE_READY);
    printf(TAG "session %u finished; ready for another activation\n", session_number);
}

static int read_adventurers(const uint8_t *list, DebugCookingAdventurer *pool, int capacity) {
    int count = 0;
    for (int i = 0; i < LIST_RECORDS && count < capacity; ++i) {
        const uint8_t *record = list + (size_t)i * LIST_RECORD_SIZE;
        int32_t id;
        memcpy(&id, record + RECORD_ID, sizeof(id));
        if (id < FIRST_ADVENTURER || id > LAST_ADVENTURER || record[RECORD_CLASS] >= CLASSES) continue;
        pool[count].id = id;
        pool[count].class_index = record[RECORD_CLASS];
        pool[count].level = record[RECORD_LEVEL];
        ++count;
    }
    return count;
}

static const uint8_t *find_record(const uint8_t *list, int32_t id) {
    for (int i = 0; i < LIST_RECORDS; ++i) {
        const uint8_t *record = list + (size_t)i * LIST_RECORD_SIZE;
        int32_t found;
        memcpy(&found, record + RECORD_ID, sizeof(found));
        if (found == id) return record;
    }
    return NULL;
}

/* The game's own random adventurer generator fills a free list slot, as its NPC join does for an empty list. */
static int generate_companions(uint8_t *list, uint64_t context, uint64_t save, int lead_class, int lead_level,
                               DebugCookingAdventurer *pool, int *pool_count) {
    const int tier = (int8_t)game.tier(save);
    int created = 0;
    *pool_count = read_adventurers(list, pool, LIST_RECORDS);
    for (int attempt = 0; attempt < GENERATE_ATTEMPTS; ++attempt) {
        if (debug_cooking_camp_distinct(pool, *pool_count, lead_class) >= DEBUG_COOKING_COMPANIONS) break;
        if (game.generate(list, context, tier, lead_level, 0) < 0) break;
        ++created;
        *pool_count = read_adventurers(list, pool, LIST_RECORDS);
    }
    return created;
}

/* The game shows its camp tutorial while the play data's "seen" byte is 0 and sets it at the tutorial's end; the snapshot
 * taken before this write puts the original value back when the session ends. */
static void apply_tutorial_choice(uint8_t *play) {
    tutorial_kept = debug_cooking_tutorial_keep(getenv(DEBUG_COOKING_TUTORIAL_ENV));
    const uint8_t was = play[PLAY_TUTORIAL_SEEN];
    if (!tutorial_kept) play[PLAY_TUTORIAL_SEEN] = 1;
    printf(TAG "camp tutorial %s (seen flag was %u%s)\n", tutorial_kept ? "kept as the save has it" : "skipped natively", was,
           tutorial_kept ? "" : ", set to 1 inside the campaign snapshot");
}

static int seat_companions(uint8_t *list, uint8_t *plan, uint64_t context, uint64_t save, int lead_class, int lead_level) {
    DebugCookingAdventurer pool[LIST_RECORDS];
    int pool_count = read_adventurers(list, pool, LIST_RECORDS);
    printf(TAG "session %u: original adventurer count %d, lead %s level %d\n", session_number, pool_count,
           kClasses[lead_class], lead_level + 1);
    if (session_solo) {
        for (int seat = 1; seat <= DEBUG_COOKING_COMPANIONS; ++seat) {
            game.plan_id(plan, seat, -1);
            game.plan_ai(plan, seat, 0);
        }
        puts(TAG "solo reference party: the lead alone, recruited companions left out for this session");
        return 1;
    }
    const int created = generate_companions(list, context, save, lead_class, lead_level, pool, &pool_count);
    int picked[DEBUG_COOKING_COMPANIONS];
    const int companions = debug_cooking_camp_pick(pool, pool_count, lead_class, picked, DEBUG_COOKING_COMPANIONS);
    printf(TAG "temporary adventurers created: %d, companions chosen: %d\n", created, companions);
    if (companions < DEBUG_COOKING_COMPANIONS) {
        puts(TAG "not started: the game's generator did not provide three adventurers");
        return 0;
    }
    for (int seat = 1; seat <= DEBUG_COOKING_COMPANIONS; ++seat) {
        const DebugCookingAdventurer *chosen = &pool[picked[seat - 1]];
        game.plan_id(plan, seat, chosen->id);
        game.plan_ai(plan, seat, 0);
        printf(TAG "companion seat %d: adventurer %d, %s level %d\n", seat, chosen->id, kClasses[chosen->class_index],
               chosen->level + 1);
    }
    return 1;
}

static void start_session(const DebugCookingInn *inn, int request) {
    const int camp = request == DEBUG_COOKING_SOLO ? 0 : request;
    printf(TAG "requested camp %c%s\n", 'A' + camp, request == DEBUG_COOKING_SOLO ? " alone (reference capture)" : "");
    if (!inn->server || !inn->scene || !inn->context) REJECT("the Inn scene is not ready");
    if (inn->busy || boss_battle_session_active()) REJECT("a Boss Battle page or session is open");
    if (inn->online_room) REJECT("an online room is selected; the debug session is offline only");
    if (inn->local_seats || inn->remote_seats) REJECT("the party is already seated");
    const uint64_t save = u64_at(inn->context + CONTEXT_SAVE);
    uint8_t *play = game.play_data(save);
    if (!play) REJECT("the play data was not found");
    uint8_t *list = play + PLAY_LIST, *plan = play + PLAY_PLAN;
    int32_t lead_id;
    memcpy(&lead_id, plan, sizeof(lead_id));
    const uint8_t *lead = lead_id == -1 ? NULL : find_record(list, lead_id);
    if (!lead || lead[RECORD_CLASS] >= CLASSES) REJECT("the Inn has no lead character");
    const int lead_class = lead[RECORD_CLASS], lead_level = lead[RECORD_LEVEL];
    if (!boss_battle_debug_session_begin()) REJECT("the campaign could not be set aside");
    ++session_number;
    reset_session_logs();
    camp_variant = camp;
    session_solo = request == DEBUG_COOKING_SOLO;
    party_address = u64_at(inn->context + CONTEXT_PARTY);
    scene_address = inn->scene;

    uint8_t plan_backup[PLAN_BYTES];
    memcpy(plan_backup, plan, sizeof(plan_backup));
    if (!seat_companions(list, plan, inn->context, save, lead_class, lead_level)) {
        memcpy(plan, plan_backup, sizeof(plan_backup));
        end_session("failed party initialization");
        return;
    }
    apply_tutorial_choice(play);
    game.inn_party(inn->inn);
    memcpy(plan, plan_backup, sizeof(plan_backup));
    apply_boss_block(inn->scene);
    printf(TAG "native scene request: %s\n", kRounds[camp]);
    game.request(inn->server, kRounds[camp], -1, -1, NULL, NULL, 1, -1, -1, 0, NULL);
    requested_frames = 0;
    atomic_store(&state, STATE_REQUESTED);
}

int debug_cooking_camp_inn_frame(const DebugCookingInn *inn) {
    const int now = atomic_load(&state);
    if (now == STATE_READY) {
        const int camp = atomic_exchange(&pending_camp, -1);
        if (camp < 0) return 0;
        if (now_ms() - atomic_load(&pending_ms) > HOTKEY_FRESH_MS) {
            puts(TAG "hotkey ignored: it was pressed outside the Inn");
            return 0;
        }
        start_session(inn, camp);
        return atomic_load(&state) == STATE_REQUESTED;
    }
    if (now == STATE_REQUESTED && ++requested_frames > CAMP_TIMEOUT_FRAMES) end_session("the camp was not entered in time");
    return 0;
}

void debug_cooking_camp_inn_arrived(void) {
    if (!debug_cooking_camp_active()) return;
    end_session("back in the Inn");
}

void debug_cooking_camp_title_reached(void) {
    if (!debug_cooking_camp_active()) return;
    cooking_capture_end("the title was reached");
    boss_block_saved = 0;
    atomic_store(&state, STATE_READY);
    puts(TAG "the title was reached; the campaign guard ended with it, ready for another activation");
}
