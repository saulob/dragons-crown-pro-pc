#include "voice_hooks.h"

#include <stdio.h>
#include <string.h>

const uint8_t voice_res_acquire_site[VOICE_RES_ACQUIRE_SITE_LENGTH] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
const uint8_t voice_narrator_bank_site[VOICE_NARRATOR_BANK_SITE_LENGTH] = {0x48, 0x8b, 0x34, 0x03, 0x4c,
                                                                           0x8b, 0x74, 0x03, 0x08};
const uint8_t voice_narrator_base_site[VOICE_NARRATOR_BASE_SITE_LENGTH] = {0x44, 0x8d, 0xb4, 0x08,
                                                                           0xe0, 0xb1, 0xff, 0xff};
const uint8_t voice_narrator_helper_site[VOICE_NARRATOR_HELPER_SITE_LENGTH] = {0x8d, 0x84, 0x08, 0xe0,
                                                                               0xb1, 0xff, 0xff};
const uint8_t voice_actor_bank_site[DCP_VOICE_ACTOR_BANK_LENGTH] = {0x89, 0x45, 0xc8, 0x83, 0xf8, 0xff};
const uint8_t voice_camp_cue_site[DCP_VOICE_CAMP_CUE_LENGTH] = {0x8d, 0x04, 0x40, 0x8d, 0x0c, 0x8a};
static const uint8_t resource_release_site[DCP_VOICE_RESOURCE_RELEASE_LENGTH] = {0x48, 0x83, 0xbe, 0xf0, 0, 0, 0, 0x10};
static const uint8_t cue_result_site[DCP_VOICE_CUE_RESULT_LENGTH] = {0x4c, 0x89, 0xe0, 0x48, 0x83, 0xc4, 0x08};

static int language = DCP_VOICE_DEFAULT;
static unsigned available;
static int installed;
static int party_installed;
static char party_failure[96];
static const uint8_t *image_base;
static uint32_t resource_acquire_offset;

static uint32_t narrator_numbers[DCP_NARRATOR_BANKS];
static int narrator_prepared;
static int narrator_reason;

static const char *mode_language(int mode) {
    return mode == DCP_VOICE_MODE_ENGLISH ? "english" : "japanese";
}

void voice_hooks_configure(int requested, unsigned categories) {
    language = requested == DCP_VOICE_ENGLISH || requested == DCP_VOICE_JAPANESE ? requested : DCP_VOICE_DEFAULT;
    available = language == DCP_VOICE_DEFAULT ? 0 : categories & DCP_VOICE_ALL_CATEGORIES;
    installed = 0;
    party_installed = 0;
    party_failure[0] = 0;
    image_base = NULL;
    narrator_reason = DCP_NARRATOR_ROUTE_OK;
}

int voice_hooks_language(void) {
    return language;
}

unsigned voice_hooks_routed(void) {
    unsigned routed = available;
    if (installed && !party_installed) routed &= ~DCP_VOICE_CATEGORY_BIT(DCP_VOICE_PLAYER);
    if (!narrator_prepared) routed &= ~DCP_VOICE_CATEGORY_BIT(DCP_VOICE_NARRATOR);
    return routed;
}

static int routes(int category) {
    return category != DCP_VOICE_NONE && (voice_hooks_routed() & DCP_VOICE_CATEGORY_BIT(category)) != 0;
}

/* Telemetry: the first routed voice of each category and every tenfold count after it, and the first switch of each
 * bank family. */
enum { kFamilySlots = DCP_PLAYER_VOICE_FAMILY_COUNT + DCP_CAMP_VOICE_FAMILY_COUNT + DCP_GIMMICK_VOICE_FAMILY_COUNT +
                      DCP_NPC_ENEMY_BANK_FAMILY_COUNT + DCP_ENEMY_VOICE_FAMILY_COUNT + DCP_NARRATOR_COUNT };
static uint32_t route_counts[DCP_VOICE_CATEGORY_COUNT];
static uint8_t family_switched[kFamilySlots];
enum { kActorBank, kCampCue, kBankAcquire, kBankRelease, kCueMissing, kPartyEvents };
static uint32_t party_counts[kPartyEvents][2][DCP_PLAYER_VOICE_FAMILY_COUNT + DCP_CAMP_VOICE_FAMILY_COUNT][5];

static int slot_in(const uint32_t *families, int count, uint32_t family, int first) {
    for (int i = 0; i < count; ++i) {
        if (families[i] == family) return first + i;
    }
    return -1;
}

static int family_slot(uint32_t family) {
    int first = 0, slot;
    if ((slot = slot_in(kDcpPlayerVoiceFamilies, DCP_PLAYER_VOICE_FAMILY_COUNT, family, first)) >= 0) return slot;
    first += DCP_PLAYER_VOICE_FAMILY_COUNT;
    if ((slot = slot_in(kDcpCampVoiceFamilies, DCP_CAMP_VOICE_FAMILY_COUNT, family, first)) >= 0) return slot;
    first += DCP_CAMP_VOICE_FAMILY_COUNT;
    if ((slot = slot_in(kDcpGimmickVoiceFamilies, DCP_GIMMICK_VOICE_FAMILY_COUNT, family, first)) >= 0) return slot;
    first += DCP_GIMMICK_VOICE_FAMILY_COUNT;
    if ((slot = slot_in(kDcpNpcEnemyBankFamilies, DCP_NPC_ENEMY_BANK_FAMILY_COUNT, family, first)) >= 0) return slot;
    first += DCP_NPC_ENEMY_BANK_FAMILY_COUNT;
    if ((slot = slot_in(kDcpEnemyVoiceFamilies, DCP_ENEMY_VOICE_FAMILY_COUNT, family, first)) >= 0) return slot;
    first += DCP_ENEMY_VOICE_FAMILY_COUNT;
    if (dcp_narrator_base_valid(family)) {
        const uint32_t japanese = dcp_narrator_base_for(family, DCP_VOICE_JAPANESE);
        return first + (int)((japanese - DCP_NARRATOR_FIRST_BASE) / DCP_NARRATOR_BASE_STEP);
    }
    return -1;
}

static uint32_t sample_count(uint32_t *counter) {
    const uint32_t count = __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
    uint32_t mark = 1;
    while (mark < count && mark <= UINT32_MAX / 10) mark *= 10;
    return mark == count ? count : 0;
}

static void note_route(int category) {
    const uint32_t count = sample_count(&route_counts[category]);
    if (count) {
        printf("Voice telemetry: event=route_used category=%s language=%s count=%u\n", dcp_voice_category_name(category),
               dcp_voice_language_key(language), count);
    }
}

static void note_party(int event, uint32_t family, int mode, int player_slot, uint32_t cue) {
    static const char *const events[] = {"actor_bank", "camp_cue", "bank_acquire", "bank_release", "cue_missing"};
    static const char *const classes[] = {"fighter", "amazon", "elf", "dwarf", "sorceress", "wizard"};
    const int combat = slot_in(kDcpPlayerVoiceFamilies, DCP_PLAYER_VOICE_FAMILY_COUNT, family, 0);
    const int camp = slot_in(kDcpCampVoiceFamilies, DCP_CAMP_VOICE_FAMILY_COUNT, family, 0);
    if (combat < 0 && camp < 0) return;
    const unsigned slot = combat >= 0 ? (unsigned)combat : DCP_PLAYER_VOICE_FAMILY_COUNT + (unsigned)camp;
    const uint32_t count = sample_count(&party_counts[event][mode == DCP_VOICE_MODE_ENGLISH][slot][player_slot + 1]);
    if (!count) return;
    const char *bank_language = mode_language(mode);
    printf("Voice telemetry: event=%s category=player path=%s class=%s slot=%d family=%u cue=%u "
           "requested=%s effective=%s bank_language=%s count=%u\n",
           events[event], combat >= 0 ? "combat" : "cooking", classes[combat >= 0 ? combat : camp], player_slot,
           family, cue, dcp_voice_language_key(language), event == kCueMissing ? "unavailable" : bank_language,
           bank_language, count);
}

static void note_switch(int category, uint32_t family, const char *from) {
    const int slot = family_slot(family);
    if (slot < 0 || __atomic_exchange_n(&family_switched[slot], 1, __ATOMIC_RELAXED)) return;
    printf("Voice telemetry: event=bank_route category=%s family=%u from=%s to=%s count=1\n",
           dcp_voice_category_name(category), family, from, dcp_voice_language_key(language));
}

uint32_t voice_telemetry_count(int category) {
    return category >= 0 && category < DCP_VOICE_CATEGORY_COUNT ? __atomic_load_n(&route_counts[category], __ATOMIC_RELAXED)
                                                                : 0;
}

void voice_telemetry_reset(void) {
    memset(route_counts, 0, sizeof(route_counts));
    memset(family_switched, 0, sizeof(family_switched));
    memset(party_counts, 0, sizeof(party_counts));
}

void voice_hooks_log_ready(const char *build_key, int requested) {
    const unsigned routed = installed ? voice_hooks_routed() : 0;
    const char *yes[2] = {"no", "yes"};
    printf("Voice telemetry: route_ready build=%s requested=%s effective=%s player=%s npc=%s enemy=%s narrator=%s\n",
           build_key && *build_key ? build_key : "unknown", dcp_voice_language_key(requested),
           dcp_voice_language_key(routed ? language : DCP_VOICE_DEFAULT),
           yes[(routed & DCP_VOICE_CATEGORY_BIT(DCP_VOICE_PLAYER)) != 0],
           yes[(routed & DCP_VOICE_CATEGORY_BIT(DCP_VOICE_NPC)) != 0],
           yes[(routed & DCP_VOICE_CATEGORY_BIT(DCP_VOICE_ENEMY)) != 0],
           yes[(routed & DCP_VOICE_CATEGORY_BIT(DCP_VOICE_NARRATOR)) != 0]);
    if (requested != DCP_VOICE_ENGLISH && requested != DCP_VOICE_JAPANESE) return;
    for (int category = DCP_VOICE_PLAYER; category < DCP_VOICE_CATEGORY_COUNT; ++category) {
        if (routed & DCP_VOICE_CATEGORY_BIT(category)) continue;
        const char *reason = "hooks";
        if (!build_key || !*build_key) reason = "unsupported_build";
        else if (language != DCP_VOICE_DEFAULT && !(available & DCP_VOICE_CATEGORY_BIT(category))) reason = "banks";
        else if (installed && category == DCP_VOICE_NARRATOR) reason = dcp_narrator_route_reason(narrator_reason);
        else if (installed && category == DCP_VOICE_PLAYER) reason = "party_sites";
        printf("Voice telemetry: capability_unavailable category=%s reason=%s count=1\n", dcp_voice_category_name(category),
               reason);
    }
    if (party_failure[0]) printf("Voice Language: party route unavailable: %s\n", party_failure);
}

/* The ACBs also have late class cues beyond the native mapper's 0..18 span. Their headers identify Amazon's
 * English cue 101127 as 101123. Canonicalize that alias before applying the verified class-specific bounds. */
static uint32_t extra_player_cue(uint32_t cue, int mode) {
    static const uint8_t last[] = {25, 26, 26, 24, 27, 28};
    if (mode == DCP_VOICE_MODE_ENGLISH) {
        if (cue == 101123) return 0;
        if (cue == 101127) return 1123;
        cue -= DCP_VOICE_ENGLISH_OFFSET;
    }
    if (cue < 1020 || cue > 1528) return 0;
    const uint32_t index = (cue - 1000) / 100, line = cue % 100;
    return line >= 20 && line <= last[index] ? cue : 0;
}

/* At a call or tail jump to the cue mapper (edi = cue, esi = mode): the voice's own cue in the chosen language. */
void GUEST_HOOK_ABI voice_cue_call_hook(GuestRegs *regs) {
    const uint32_t cue = (uint32_t)regs->rdi;
    if (routes(DCP_VOICE_PLAYER) && (cue <= 1528 || (cue >= 101000 && cue <= 101528))) {
        const int cue_mode = cue >= DCP_VOICE_ENGLISH_OFFSET ? DCP_VOICE_MODE_ENGLISH : DCP_VOICE_MODE_JAPANESE;
        uint32_t base = extra_player_cue(cue, cue_mode);
        if (!base && cue_mode == DCP_VOICE_MODE_ENGLISH && dcp_voice_cue_category(cue - DCP_VOICE_ENGLISH_OFFSET) == DCP_VOICE_PLAYER)
            base = cue - DCP_VOICE_ENGLISH_OFFSET;
        if (base) {
            const int wanted = dcp_voice_mode_of(language);
            const uint32_t target = wanted == DCP_VOICE_MODE_JAPANESE ? base
                                    : base == 1123 ? 101127 : base + DCP_VOICE_ENGLISH_OFFSET;
            regs->rdi = target;
            regs->rsi = DCP_VOICE_MODE_JAPANESE; /* pass the already resolved ID through the native mapper */
            note_route(DCP_VOICE_PLAYER);
            if (target != cue) note_switch(DCP_VOICE_PLAYER, base / 100 * 100, mode_language(cue_mode));
            return;
        }
    }
    const int category = dcp_voice_cue_category(cue);
    if (!routes(category)) return;
    const int native = (uint32_t)regs->rsi == DCP_VOICE_MODE_ENGLISH ? DCP_VOICE_MODE_ENGLISH : DCP_VOICE_MODE_JAPANESE;
    const int wanted = dcp_voice_mode_of(language);
    regs->rsi = (uint32_t)wanted;
    note_route(category);
    if (native != wanted) note_switch(category, dcp_voice_cue_family(cue), mode_language(native));
}

int voice_narrator_prepare(const uint32_t numbers[DCP_NARRATOR_BANKS]) {
    narrator_prepared = 0;
    if (!numbers) return 0;
    for (int i = 0; i < DCP_NARRATOR_BANKS; ++i) {
        if (!dcp_narrator_base_valid(numbers[i])) return 0;
        for (int other = DCP_VOICE_ENGLISH; other <= DCP_VOICE_JAPANESE; ++other) {
            const uint32_t twin = dcp_narrator_base_for(numbers[i], other);
            int found = 0;
            for (int j = 0; j < DCP_NARRATOR_BANKS; ++j) found += numbers[j] == twin;
            if (found != 1) return 0;
        }
    }
    memcpy(narrator_numbers, numbers, sizeof(narrator_numbers));
    narrator_prepared = 1;
    return 1;
}

int voice_narrator_target(int index) {
    if (!narrator_prepared || index < 0 || index >= DCP_NARRATOR_BANKS) return -1;
    if (language == DCP_VOICE_DEFAULT) return index;
    const uint32_t wanted = dcp_narrator_base_for(narrator_numbers[index], language);
    for (int j = 0; j < DCP_NARRATOR_BANKS; ++j) {
        if (narrator_numbers[j] == wanted) return j;
    }
    return -1;
}

/* Before the narrator manager reads its bank's ACB and AWB names (rbx = narrator index * 16). */
void GUEST_HOOK_ABI voice_narrator_bank_hook(GuestRegs *regs) {
    if (!routes(DCP_VOICE_NARRATOR) || regs->rbx % 16) return;
    const uint64_t index = regs->rbx / 16;
    if (index >= DCP_NARRATOR_BANKS) return;
    const int target = voice_narrator_target((int)index);
    if (target < 0 || target == (int)index) return;
    regs->rbx = (uint64_t)target * 16;
    note_switch(DCP_VOICE_NARRATOR, narrator_numbers[index],
                mode_language(narrator_numbers[index] >= DCP_VOICE_ENGLISH_OFFSET ? DCP_VOICE_MODE_ENGLISH
                                                                                  : DCP_VOICE_MODE_JAPANESE));
}

/* Before a narration cue is formed from the narrator's cue base (ecx): the same narrator's base in the chosen language,
 * which the bank above holds. */
void GUEST_HOOK_ABI voice_narrator_base_hook(GuestRegs *regs) {
    if (!routes(DCP_VOICE_NARRATOR)) return;
    const uint32_t base = (uint32_t)regs->rcx;
    if (!dcp_narrator_base_valid(base)) return;
    regs->rcx = dcp_narrator_base_for(base, language);
    note_route(DCP_VOICE_NARRATOR);
}

/* The NPC and enemy families whose chosen-language bank is pinned, the gimmick banks first. */
enum { kPinGimmickBanks = DCP_GIMMICK_VOICE_FAMILY_COUNT };
static char pin_names[2][VOICE_PIN_BANKS][32];
static int pinned_bank[VOICE_PIN_BANKS];
static int pinning;

static uint32_t pin_number(int index) {
    if (index < kPinGimmickBanks) return kDcpGimmickVoiceFamilies[index];
    if (index < VOICE_PIN_NPC_BANKS) return kDcpNpcEnemyBankFamilies[index - kPinGimmickBanks];
    return kDcpEnemyVoiceFamilies[index - VOICE_PIN_NPC_BANKS];
}

static void pin_names_fill(void) {
    if (pin_names[0][0][0]) return;
    for (int english = 0; english < 2; ++english) {
        for (int i = 0; i < VOICE_PIN_BANKS; ++i) {
            snprintf(pin_names[english][i], sizeof(pin_names[english][i]), "snd/se_%s%u_v.acb",
                     i < kPinGimmickBanks ? "gimmick" : "enemy", pin_number(i) + (english ? DCP_VOICE_ENGLISH_OFFSET : 0));
        }
    }
}

const char *voice_pin_bank_name(int index, int english) {
    if (index < 0 || index >= VOICE_PIN_BANKS) return NULL;
    pin_names_fill();
    return pin_names[english != 0][index];
}

static int ci_prefix(const char *text, const char *prefix) {
    for (; *prefix; ++text, ++prefix) {
        char a = *text, b = *prefix;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

/* Resource names are either the archive path or the manager's basename. The ordinary SFX ACB lacks _v. */
static uint32_t party_bank_family(const char *name, int *mode) {
    if (!name) return 0;
    if (ci_prefix(name, "snd/") || ci_prefix(name, "snd\\")) name += 4;
    const int camp = ci_prefix(name, "se_voice");
    if (!camp && !ci_prefix(name, "se_player")) return 0;
    name += camp ? sizeof("se_voice") - 1 : sizeof("se_player") - 1;
    if (*name < '1' || *name > '9') return 0;
    uint32_t number = 0;
    for (int digits = 0; *name >= '0' && *name <= '9'; ++digits, ++name) {
        if (digits == 6) return 0;
        number = number * 10 + (uint32_t)(*name - '0');
    }
    const char *suffix = camp ? ".acb" : "_v.acb";
    if (!ci_prefix(name, suffix) || name[strlen(suffix)]) return 0;
    *mode = number >= DCP_VOICE_ENGLISH_OFFSET ? DCP_VOICE_MODE_ENGLISH : DCP_VOICE_MODE_JAPANESE;
    const uint32_t family = number - (*mode == DCP_VOICE_MODE_ENGLISH ? DCP_VOICE_ENGLISH_OFFSET : 0);
    if (camp) return slot_in(kDcpCampVoiceFamilies, DCP_CAMP_VOICE_FAMILY_COUNT, family, 0) >= 0 ? family : 0;
    return slot_in(kDcpPlayerVoiceFamilies, DCP_PLAYER_VOICE_FAMILY_COUNT, family, 0) >= 0 ? family : 0;
}

/* DCP-EBJ9GG: r13/r15 are the actor's Japanese/English bank names. The original loader selects one and stores
 * its resource handle on the actor for the normal release path. Other types of actors use this loader too. */
void GUEST_HOOK_ABI voice_actor_bank_hook(GuestRegs *regs) {
    if (!routes(DCP_VOICE_PLAYER)) return;
    int jp = 0, en = 0;
    const uint32_t family = party_bank_family((const char *)(uintptr_t)regs->r13, &jp);
    if (!family || jp != DCP_VOICE_MODE_JAPANESE || family >= kDcpCampVoiceFamilies[0] ||
        party_bank_family((const char *)(uintptr_t)regs->r15, &en) != family || en != DCP_VOICE_MODE_ENGLISH) return;
    const int mode = dcp_voice_mode_of(language);
    regs->rax = (uint32_t)mode;
    note_party(kActorBank, family, mode, -1, 0);
}

/* The cooking actor computes 145 + class * 4 + reaction + language * 24 and plays that table entry directly.
 * edx is the reaction, ecx the speaker's class, eax the recorded voice mode and r13d the selected seat. */
void GUEST_HOOK_ABI voice_camp_cue_hook(GuestRegs *regs) {
    const uint32_t class_index = (uint32_t)regs->rcx;
    if (!routes(DCP_VOICE_PLAYER) || class_index >= DCP_CAMP_VOICE_FAMILY_COUNT || (uint32_t)regs->rdx >= 4) return;
    const int mode = dcp_voice_mode_of(language);
    regs->rax = (uint32_t)mode;
    const uint32_t slot = (uint32_t)regs->r13;
    const uint32_t family = kDcpCampVoiceFamilies[class_index];
    const uint32_t cue = family + (uint32_t)regs->rdx + (mode == DCP_VOICE_MODE_ENGLISH ? DCP_VOICE_ENGLISH_OFFSET : 0);
    note_party(kCampCue, family, mode, slot < 4 ? (int)slot : -1, cue);
    note_route(DCP_VOICE_PLAYER);
}

/* A live resource's normalized name uses the game's inline string layout. This observes the release request. */
static void GUEST_HOOK_ABI voice_resource_release_hook(GuestRegs *regs) {
    if (!routes(DCP_VOICE_PLAYER) || !regs->rsi) return;
    const uint8_t *resource = (const uint8_t *)(uintptr_t)regs->rsi;
    uint64_t capacity;
    memcpy(&capacity, resource + 0xf0, sizeof(capacity));
    const char *name = (const char *)resource + 0xd8;
    if (capacity >= 16) memcpy(&name, resource + 0xd8, sizeof(name));
    int mode = 0;
    const uint32_t family = party_bank_family(name, &mode);
    if (family) note_party(kBankRelease, family, mode, -1, 0);
}

/* At the sound system's loaded-ACB cue lookup return: r14d is the cue ID and r12 the resolved ACB handle. */
static void GUEST_HOOK_ABI voice_cue_result_hook(GuestRegs *regs) {
    if (regs->r12 || !routes(DCP_VOICE_PLAYER)) return;
    const uint32_t cue = (uint32_t)regs->r14;
    const int mode = cue >= DCP_VOICE_ENGLISH_OFFSET ? DCP_VOICE_MODE_ENGLISH : DCP_VOICE_MODE_JAPANESE;
    const uint32_t base = cue - (mode == DCP_VOICE_MODE_ENGLISH ? DCP_VOICE_ENGLISH_OFFSET : 0);
    const uint32_t extra = extra_player_cue(cue, mode);
    if (extra)
        note_party(kCueMissing, extra / 100 * 100, mode, -1, cue);
    else if (base >= 1000 && base <= 2953 && dcp_voice_cue_category(base) == DCP_VOICE_PLAYER)
        note_party(kCueMissing, dcp_voice_cue_family(base), mode, -1, cue);
}

/* Matches a bank name against either language's name of a pinned family, case-insensitively; -1 when it is neither. */
int voice_pin_target_index(const char *name, int *english) {
    static const char tail[] = "_v.acb";
    static const char *const prefixes[] = {"se_gimmick", "se_enemy"};
    if (english) *english = 0;
    if (!name) return -1;
    const char *at = NULL;
    const char *prefix = NULL;
    for (const char *c = name; *c; ++c) {
        for (size_t k = 0; k < sizeof(prefixes) / sizeof(prefixes[0]); ++k) {
            if (ci_prefix(c, prefixes[k])) {
                at = c;
                prefix = prefixes[k];
            }
        }
    }
    if (!at) return -1;
    const char *digits = at + strlen(prefix);
    unsigned number = 0;
    int count = 0;
    while (digits[count] >= '0' && digits[count] <= '9' && count < 7) {
        number = number * 10 + (unsigned)(digits[count] - '0');
        ++count;
    }
    if (!count || !ci_prefix(digits + count, tail) || digits[count + sizeof(tail) - 1]) return -1;
    const int is_english = number >= DCP_VOICE_ENGLISH_OFFSET;
    if (is_english) number -= DCP_VOICE_ENGLISH_OFFSET;
    for (int i = 0; i < VOICE_PIN_BANKS; ++i) {
        if (pin_number(i) == number && !strcmp(i < kPinGimmickBanks ? "se_gimmick" : "se_enemy", prefix)) {
            if (english) *english = is_english;
            return i;
        }
    }
    return -1;
}

uint64_t voice_pinned_mask(void) {
    uint64_t mask = 0;
    for (int i = 0; i < VOICE_PIN_BANKS; ++i) {
        if (pinned_bank[i]) mask |= UINT64_C(1) << i;
    }
    return mask;
}

void voice_pin_reset(void) {
    memset(pinned_bank, 0, sizeof(pinned_bank));
    pinning = 0;
}

int voice_pin_bank(int index, void *manager, ResourceAcquire acquire) {
    if (!acquire || !manager || index < 0 || index >= VOICE_PIN_BANKS || pinned_bank[index]) return 0;
    if (!routes(index < VOICE_PIN_NPC_BANKS ? DCP_VOICE_NPC : DCP_VOICE_ENEMY)) return 0;
    const char *name = voice_pin_bank_name(index, language == DCP_VOICE_ENGLISH);
    pinned_bank[index] = 1;
    pinning = 1;
    void *resource = GUEST_CALL(void *, acquire, manager, name);
    pinning = 0;
    if (!resource) pinned_bank[index] = 0;
    else printf("Voice Language: keeping %s loaded\n", name);
    return resource != NULL;
}

static VoiceAcquireObserver acquire_observer;
void voice_hooks_set_acquire_observer(VoiceAcquireObserver observer) {
    __atomic_store_n(&acquire_observer, observer, __ATOMIC_RELEASE);
}

/* At the entry of the resource acquire (rdi = manager, rsi = name): a request for either language's bank of a pinned
 * family also takes a reference on the chosen language's bank, through the same acquire. */
void GUEST_HOOK_ABI voice_res_acquire_hook(GuestRegs *regs) {
    const char *name = (const char *)(uintptr_t)regs->rsi;
    const VoiceAcquireObserver observe = __atomic_load_n(&acquire_observer, __ATOMIC_ACQUIRE);
    if (observe && name) observe(name, regs->rdi);
    if (!name || pinning) return;
    if (routes(DCP_VOICE_PLAYER)) {
        int mode = 0;
        const uint32_t family = party_bank_family(name, &mode);
        if (family) note_party(kBankAcquire, family, mode, -1, 0);
    }
    const int index = voice_pin_target_index(name, NULL);
    if (index < 0) return;
    const ResourceAcquire acquire =
        image_base ? (ResourceAcquire)(uintptr_t)(image_base + resource_acquire_offset) : NULL;
    voice_pin_bank(index, (void *)(uintptr_t)regs->rdi, acquire);
}

size_t voice_hooks_stub_bytes(void) {
    return VOICE_HOOK_COUNT * guest_hook_stub_size();
}

/* The narrator numbers of the bank table at image offset `table`; its entries point to the names, relocated or not. */
static int read_narrator_numbers(const uint8_t *image, uint64_t size, uint32_t table, uint32_t numbers[DCP_NARRATOR_BANKS]) {
    static const char prefix[] = "SND/NARRATION_GM";
    if ((uint64_t)table + DCP_NARRATOR_BANKS * 16 > size) return 0;
    for (int i = 0; i < DCP_NARRATOR_BANKS; ++i) {
        uint64_t name = 0;
        memcpy(&name, image + table + 16 * i, sizeof(name));
        if (name >= (uint64_t)(uintptr_t)image && name < (uint64_t)(uintptr_t)image + size) name -= (uint64_t)(uintptr_t)image;
        if (name + sizeof(prefix) + 12 > size || memcmp(image + name, prefix, sizeof(prefix) - 1)) return 0;
        uint32_t number = 0;
        const char *digits = (const char *)image + name + sizeof(prefix) - 1;
        int count = 0;
        while (count < 7 && digits[count] >= '0' && digits[count] <= '9') number = number * 10 + (uint32_t)(digits[count++] - '0');
        if (!count || digits[count] != '.') return 0;
        numbers[i] = number;
    }
    return 1;
}

int voice_hooks_install(uint8_t *image, uint64_t size, uint64_t entry, const DcpVoiceSites *sites, uint8_t *stubs,
                        size_t stubs_size) {
    installed = 0;
    party_installed = 0;
    narrator_prepared = 0;
    if (!image || !sites) return 0;
    narrator_reason = sites->narrator_route;
    if (narrator_reason == DCP_NARRATOR_ROUTE_OK) {
        uint32_t numbers[DCP_NARRATOR_BANKS];
        if (!read_narrator_numbers(image, size, sites->narrator_banks, numbers) || !voice_narrator_prepare(numbers))
            narrator_reason = DCP_NARRATOR_ROUTE_NAMES;
    }
    const int narrator = narrator_reason == DCP_NARRATOR_ROUTE_OK;
    size_t hook_count = DCP_VOICE_CUE_CALLS + 1;
    GuestHook hooks[VOICE_HOOK_COUNT];
    memset(hooks, 0, sizeof(hooks));
    for (int i = 0; i < DCP_VOICE_CUE_CALLS; ++i) {
        const uint32_t at = sites->cue_calls[i];
        if ((uint64_t)at + 5 > size || image[at] != (i == DCP_VOICE_CUE_TAIL_JUMP ? 0xe9 : 0xe8)) {
            printf("Voice Language: hooks not installed: cue mapper caller %d is not the located call\n", i);
            return 0;
        }
        hooks[i] = (GuestHook){"voice language cue call", at, 5, {0}, voice_cue_call_hook};
        memcpy(hooks[i].original, image + at, 5);
    }
    GuestHook *more = hooks + DCP_VOICE_CUE_CALLS;
    more[0] = (GuestHook){"voice language bank pin", sites->resource_acquire, VOICE_RES_ACQUIRE_SITE_LENGTH, {0},
                          voice_res_acquire_hook};
    memcpy(more[0].original, voice_res_acquire_site, sizeof(voice_res_acquire_site));
    more[1] = (GuestHook){"voice language narrator bank", sites->narrator_bank_select, VOICE_NARRATOR_BANK_SITE_LENGTH, {0},
                          voice_narrator_bank_hook};
    memcpy(more[1].original, voice_narrator_bank_site, sizeof(voice_narrator_bank_site));
    more[2] = (GuestHook){"voice language narrator cue", sites->narrator_cue_base, VOICE_NARRATOR_BASE_SITE_LENGTH, {0},
                          voice_narrator_base_hook};
    memcpy(more[2].original, voice_narrator_base_site, sizeof(voice_narrator_base_site));
    more[3] = (GuestHook){"voice language narrator preview cue", sites->narrator_cue_helper,
                          VOICE_NARRATOR_HELPER_SITE_LENGTH, {0}, voice_narrator_base_hook};
    memcpy(more[3].original, voice_narrator_helper_site, sizeof(voice_narrator_helper_site));
    if (narrator) hook_count += 3;

    const int party = sites->actor_voice_banks && sites->camp_voice_cue;
    const struct {
        const char *name;
        uint32_t at;
        uint8_t length;
        const uint8_t *original;
        GuestHookHandler handler;
    } extra[] = {
        {"actor voice banks", party ? sites->actor_voice_banks : 0, sizeof(voice_actor_bank_site), voice_actor_bank_site,
         voice_actor_bank_hook},
        {"camp voice cue", party ? sites->camp_voice_cue : 0, sizeof(voice_camp_cue_site), voice_camp_cue_site,
         voice_camp_cue_hook},
        {"voice bank release", party ? sites->resource_release : 0, sizeof(resource_release_site), resource_release_site,
         voice_resource_release_hook},
        {"voice cue lookup", party ? sites->cue_result : 0, sizeof(cue_result_site), cue_result_site, voice_cue_result_hook},
    };
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); ++i) {
        if (!extra[i].at) continue;
        GuestHook *hook = &hooks[hook_count++];
        *hook = (GuestHook){extra[i].name, extra[i].at, extra[i].length, {0}, extra[i].handler};
        memcpy(hook->original, extra[i].original, extra[i].length);
    }

    const GuestImageId id = {size, entry};
    size_t bad = 0;
    const GuestHookStatus status = guest_hooks_install(image, size, entry, &id, hooks, hook_count, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        printf("Voice Language: hooks not installed: %s (hook %zu: %s)\n", guest_hook_status_text(status), bad,
               hooks[bad].name);
        narrator_prepared = 0;
        return 0;
    }
    image_base = image;
    resource_acquire_offset = sites->resource_acquire;
    party_installed = party;
    snprintf(party_failure, sizeof(party_failure), "%s", sites->party_failure);
    installed = 1;
    if (narrator)
        printf("Voice Language: hooks installed at %d cue mapper callers (mapper 0x%x), bank pin 0x%x, narrator 0x%x, 0x%x, 0x%x\n",
               DCP_VOICE_CUE_CALLS, sites->cue_mapper, sites->resource_acquire, sites->narrator_bank_select,
               sites->narrator_cue_base, sites->narrator_cue_helper);
    else
        printf("Voice Language: hooks installed at %d cue mapper callers (mapper 0x%x), bank pin 0x%x; narrator off: %s\n",
               DCP_VOICE_CUE_CALLS, sites->cue_mapper, sites->resource_acquire,
               sites->narrator_failure[0] ? sites->narrator_failure : dcp_narrator_route_reason(narrator_reason));
    if (party)
        printf("Voice Language: actor banks 0x%x, cooking cue 0x%x, pointer release 0x%x, cue lookup 0x%x\n",
               sites->actor_voice_banks, sites->camp_voice_cue, sites->resource_release, sites->cue_result);
    return 1;
}
