#include "appearance_hooks.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define ANY (-1)

enum {
    UNIT_CLASS = 0xcb,
    UNIT_COLOR = 0xcc,
    UNIT_PLAYER_SLOT = 0xa70,
    UNIT_CONTEXT_VIRTUAL = 0xd0,
    GAME_PARTY = 0x80,
    PARTY_SEATS = 0xa8,
    SEAT_SIZE = 0x23b0,
    SEAT_COUNT = 4,
    OWNER_UNIT = 0x9b8,
    OWNER_CLASS = 0x39e0,
    EFFECT_CLASS = 0x38e8,
    EFFECT_COLOR = 0x38ea,
    UNIT_EQUIPMENT = 0x1e8,
    UNIT_LIST_VIRTUAL = 0x170,
    LIST_ENTRY_ACTOR = 0x90,
    ENTRY_ACTOR = 0x1e0,
    SHOT_WEAPON_INDEX = 0x3c84,
    DROP_ITEM = 0x2984,
    DROP_OWNER_ID = 0x29d8,
    RECORD_TEXTURE = 8,
    HOLDER_ACTOR = 0x20,
    ACTOR_BASE = 0xa8
};

/* The class and preset from the unit, then a tail jump to the atlas name function. */
static const short kUnitGetter[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb, 0xe8, ANY,  ANY,  ANY,  ANY,  0x44, 0x0f,
    0xbe, 0xb0, 0xcb, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf, 0xe8, ANY,  ANY,  ANY,  ANY,  0x0f, 0xb6, 0xb0,
    0xcc, 0x00, 0x00, 0x00, 0x44, 0x89, 0xf7, 0x5b, 0x41, 0x5e, 0x5d, 0xe9, ANY,  ANY,  ANY,  ANY,
};
enum { kUnitGetterFirstCall = 10, kUnitGetterSecondCall = 26, kUnitGetterJump = 45 };

/* The Edit character preview: class and preset from the record in rax, then the atlas name call. */
static const short kSelectPreview[] = {
    0x49, 0x8b, 0x86, 0xa8, 0x00, 0x00, 0x00, 0x45, 0x31, 0xe4, 0x48, 0x85, 0xc0, 0x74, ANY, 0x0f,
    0xbe, 0x78, 0x27, 0x0f, 0xb6, 0x70, 0x28, 0xe8, ANY,  ANY,  ANY,  ANY,  0x49, 0x89, 0xc4,
};
enum { kSelectCall = 23 };

/* An effect takes its owner's look: class from the owner, preset from its unit, into three descriptors. */
static const short kEffectCopy[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x49, 0x89, 0xf6, 0x48, 0x89, 0xfb, 0x4d, 0x85, 0xf6, 0x74, ANY,
    0x4c, 0x89, 0xf7, 0xe8, ANY,  ANY,  ANY,  ANY,  0x48, 0x85, 0xc0, 0x74, ANY,  0x41, 0x0f, 0xb7, 0x8e, 0xe0,
    0x39, 0x00, 0x00, 0x0f, 0xb6, 0x80, 0xcc, 0x00, 0x00, 0x00, 0xc6, 0x83, 0xe0, 0x38, 0x00, 0x00, 0x02,
};
enum { kEffectCopyCall = 21, kEffectCopyLength = 7 };

/* The atlas descriptor set from an explicit class and preset. */
static const short kEffectSet[] = {
    0xc6, 0x87, 0xe6, 0x38, 0x00, 0x00, 0x02, 0x66, 0x89, 0xb7, 0xe8, 0x38,
    0x00, 0x00, 0x66, 0x89, 0x97, 0xea, 0x38, 0x00, 0x00, 0xc3,
};
enum { kEffectSetLength = 7 };

/* An actor's effect (the Elf's arrows and phials) given the actor's own class and preset: the
 * actor in r12, the class in esi, the preset in edx, then the explicit set call. */
static const short kEffectClone[] = {
    0x41, 0x0f, 0xbf, 0x94, 0x24, 0xb8, 0x07, 0x00, 0x00, 0x4c, 0x89, 0xf7, 0xe8, ANY,  ANY,
    ANY,  ANY,  0x8b, 0x55, ANY,  0x4c, 0x89, 0xf7, 0x44, 0x89, 0xee, 0xe8, ANY,  ANY,  ANY,  ANY,
};
enum { kEffectCloneCall = 26 };

/* The Wizard's and Sorceress's Teleport draws a second actor whose new unit gets only the caster's class, preset and
 * equipment: the equipment copy, from the caster's unit (rsi) to the double's (rdi). */
static const short kDoubleEquipment[] = {0x4c, 0x89, 0xf7, 0x48, 0x8d, 0x98, 0xe8, 0x01, 0x00, 0x00, 0xe8, ANY,  ANY,  ANY,  ANY,
                                         0x48, 0x8d, 0xb8, 0xe8, 0x01, 0x00, 0x00, 0x48, 0x89, 0xde, 0xe8, ANY,  ANY,  ANY,  ANY};
enum { kDoubleUnitCall = 10, kDoubleEquipmentCall = 25 };
/* A unit's creation: no seat yet. */
static const short kUnitSlotInit[] = {0xc7, 0x83, 0x70, 0x0a, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
                                      0xc7, 0x83, 0x80, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
enum { kUnitSlotInitLength = 10 };

/* A thrown weapon's texture name, by its index; the actor that threw it. */
static const short kLostShot[] = {0x55, 0x48, 0x89, 0xe5, 0x8b, 0xbf, 0x84, 0x3c, 0x00, 0x00, 0xe8, ANY,  ANY,  ANY,  ANY, 0x48,
                                  0x89, 0xc1, 0x31, 0xc0, 0x48, 0x85, 0xc9, 0x74, 0x04, 0x48, 0x8b, 0x41, 0x08, 0x5d, 0xc3};
static const short kShotOwner[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb, 0xe8, ANY,  ANY,  ANY,  ANY,  0x0f, 0xbf, 0xb3,
                                   0x2c, 0x39, 0x00, 0x00, 0x48, 0x89, 0xc7, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x5d, 0xe9, ANY,  ANY,  ANY,  ANY};
enum { kLostShotCall = 10, kShotOwnerUnitCall = 9 };
/* The same weapon on the ground: its item's texture name; the lookup of the unit that dropped it by the item's id. */
static const short kLostDrop[] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xc7, 0x84, 0x29, 0x00, 0x00, 0xe8, ANY,  ANY,  ANY,  ANY,
                                  0x48, 0x89, 0xc1, 0x31, 0xc0, 0x48, 0x85, 0xc9, 0x74, 0x04, 0x48, 0x8b, 0x41, 0x08, 0x5d, 0xc3};
static const short kDropOwner[] = {0x48, 0x8b, 0x08, 0x48, 0x89, 0xc7, 0xff, 0x91, 0x70, 0x01, 0x00, 0x00, 0x8b, 0xb3, 0xd8, 0x29,
                                   0x00, 0x00, 0x48, 0x89, 0xc7, 0xe8, ANY,  ANY,  ANY,  ANY,  0x48, 0x85, 0xc0};
enum { kLostDropCall = 11, kDropOwnerCall = 21 };
/* A player actor loading the model, texture and motion names its weapon is thrown with; the texture in rdx. */
static const short kLostPreload[] = {0x48, 0x8b, 0x30, 0x48, 0x8b, 0x50, 0x08, 0x48, 0x8b, 0x48, 0x10, 0x48, 0x89, 0x75, 0xd0, 0x48, 0x89, 0x55,
                                     0xc8, 0x48, 0x89, 0x4d, 0xc0, 0x48, 0x89, 0xdf, 0x48, 0x8b, 0x03, 0xff, 0x90, 0xb8, 0x0a, 0x00, 0x00};
enum { kLostPreloadStore = 11 };
/* The holder that preloads another equipped item (r13, its actor's base at +0x20): the item's model, texture and motion
 * names, the texture in r14. */
static const short kHeldPreload[] = {0x4c, 0x8b, 0x38, 0x4c, 0x8b, 0x70, 0x08, 0x48, 0x8b, 0x48, 0x10, 0x48, 0x89, 0x4d, 0xc0,
                                     0x31, 0xc0, 0x4d, 0x8b, 0x65, 0x20, 0x48, 0x89, 0x45, 0xc8, 0x4d, 0x85, 0xe4};
enum { kHeldPreloadStore = 11, kHeldPreloadLength = 6 };
/* Every actor (rdi) loading the resources its name functions give, and releasing them. */
static const short kActorLoad[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec,
                                   0x28, 0x4c, 0x8b, 0x25, ANY,  ANY,  ANY,  ANY,  0x49, 0x89, 0xfe, 0x49, 0x8b, 0x04, 0x24, 0x48,
                                   0x89, 0x45, 0xd0, 0x49, 0x8b, 0x06, 0xff, 0x90, 0x78, 0x0a, 0x00, 0x00};
static const short kActorRelease[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x49,
                                      0x89, 0xfe, 0x49, 0x83, 0xbe, 0xd0, 0x0a, 0x00, 0x00, 0x00, 0x74};
enum { kActorResourcesLength = 6 };

/* The atlas descriptor's name: class and preset words, then a tail jump to the atlas name function. */
static const short kEffectAtlas[] = {0x8b, 0xb7, 0xe8, 0x38, 0x00, 0x00, 0x0f, 0xbf, 0xfe, 0xc1, 0xfe, 0x10, 0xe9, ANY, ANY, ANY, ANY};
enum { kEffectAtlasJump = 12, kEffectAtlasLength = 9 };

/* A weapon or shield texture name: the unit's equipped item, its class, then a tail jump to the name function. */
static const short kWeaponGetter[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb, 0xe8, ANY,  ANY,  ANY,  ANY,  0x48, 0x85, 0xc0, 0x74, ANY,
    0x48, 0x05, 0xe8, 0x01, 0x00, 0x00, 0x48, 0x89, 0xc7, 0xe8, ANY,  ANY,  ANY,  ANY,  0x48, 0x85, 0xc0, 0x74, ANY,  0x44,
    0x8b, 0x70, 0x40, 0x48, 0x89, 0xdf, 0x41, 0x81, 0xe6, 0xff, 0xff, 0xff, 0x01, 0xe8, ANY,  ANY,  ANY,  ANY,  0x0f, 0xbe,
    0xb8, 0xcb, 0x00, 0x00, 0x00, 0x44, 0x89, 0xf6, 0x5b, 0x41, 0x5e, 0x5d, 0xe9, ANY,  ANY,  ANY,  ANY,
};
enum { kWeaponGetterFirstCall = 10, kWeaponGetterSecondCall = 53, kWeaponGetterJump = 72 };

/* The Edit character preview's weapon and shield: item and class from the record, then the name call. */
static const short kWeaponSelect[] = {0x49, 0x8b, 0x8e, 0xa8, 0x00, 0x00, 0x00, 0xbe, 0xff, 0xff, 0xff, 0x01,
                                      0x23, 0x70, 0x40, 0x0f, 0xbe, 0x79, 0x27, 0xe8, ANY,  ANY,  ANY,  ANY};
enum { kWeaponSelectCall = 19 };

/* The default texture each name function falls back to, by the class 0 name it loads. */
static const char *const kWeaponDefault[APPEARANCE_WEAPON_COUNT] = {"PLAYER/FIGHTER00_ARMS01.FTX", "PLAYER/FIGHTER00_SHIELD01.FTX"};

static const short kAtlasName[] = {0x31, 0xc0, 0x89, 0xf9, 0x83, 0xff, 0x05, 0x77, ANY, 0x48, 0x8d, 0x05};
static const short kUnitOf[] = {0x48, 0x8b, 0x87, 0xb8, 0x09, 0x00, 0x00, 0xc3};

static const short kMenuPortraitName[] = {0x83, 0xff, 0x05, 0x77, 0x0f, 0x48, 0x63, 0xc7, 0x48, 0x8d, 0x0d, ANY, ANY, ANY, ANY,
                                          0x48, 0x8b, 0x04, 0xc1, 0xc3, 0x31, 0xc0, 0xc3};
static const short kMenuUnitCall[] = {0x48, 0x8b, 0x83, 0x00, 0x01, 0x00, 0x00, 0x0f, 0xbe, 0xb8, 0xcb, 0, 0, 0,
                                       0xe8, ANY, ANY, ANY, ANY, 0x49, 0x89, 0xc7, 0x4d, 0x85, 0xff};
static const short kMenuUnitJump[] = {0x0f, 0xbe, 0xb8, 0xcb, 0, 0, 0, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d,
                                       0xe9, ANY, ANY, ANY, ANY, 0x31, 0xc0};
static const short kMenuRecordCall[] = {0x48, 0x0f, 0x46, 0xc1, 0x0f, 0xbe, 0x78, 0x27, 0xe8, ANY, ANY, ANY, ANY,
                                         0x49, 0x89, 0xc4, 0x4d, 0x85, 0xe4};

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static int shape_at(const uint8_t *image, uint64_t size, uint64_t at, const short *shape, size_t count) {
    if (at > size || size - at < count) return 0;
    for (size_t i = 0; i < count; ++i)
        if (shape[i] != ANY && image[at + i] != (uint8_t)shape[i]) return 0;
    return 1;
}

static int64_t branch_target(const uint8_t *image, uint64_t at) {
    int32_t rel;
    memcpy(&rel, image + at + 1, sizeof(rel));
    return (int64_t)at + 5 + rel;
}

static int reaches(const uint8_t *image, uint64_t size, uint64_t at, const short *shape, size_t count, int64_t *target) {
    *target = branch_target(image, at);
    return *target >= 0 && shape_at(image, size, (uint64_t)*target, shape, count);
}

static void locate_menu_portraits(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    const struct { const short *bytes; size_t length; uint8_t branch; } shapes[] = {
        {kMenuUnitCall, COUNT(kMenuUnitCall), 14},
        {kMenuUnitJump, COUNT(kMenuUnitJump), 17},
        {kMenuRecordCall, COUNT(kMenuRecordCall), 8},
    };
    int64_t getter = -1;
    uint64_t found[COUNT(shapes)] = {0};
    for (uint64_t i = 0; i + 24 <= size; ++i) {
        if (image[i] != 0x48 && image[i] != 0x0f) continue;
        for (size_t s = 0; s < COUNT(shapes); ++s) {
            if (!shape_at(image, size, i, shapes[s].bytes, shapes[s].length)) continue;
            const uint64_t call = i + shapes[s].branch;
            int64_t target;
            if (!reaches(image, size, call, kMenuPortraitName, COUNT(kMenuPortraitName), &target)) continue;
            if (found[s] || (getter >= 0 && target != getter)) return;
            getter = target;
            found[s] = call;
        }
    }
    for (size_t s = 0; s < COUNT(shapes); ++s) if (!found[s]) return;
    memcpy(sites->menu_portrait, found, sizeof(found));
}

/* Optional: without all of them an actor's own-look effects stay native, as before. */
static void locate_effect_clones(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    uint64_t found[APPEARANCE_CLONE_HOOK_COUNT] = {0};
    size_t count = 0;
    for (uint64_t at = 0; at + COUNT(kEffectClone) <= size; ++at) {
        if (image[at] != 0x41 || !shape_at(image, size, at, kEffectClone, COUNT(kEffectClone))) continue;
        if (branch_target(image, at + kEffectCloneCall) != (int64_t)sites->effect_set) continue;
        if (count == COUNT(found)) return;
        found[count++] = at + kEffectCloneCall;
    }
    if (count == COUNT(found)) memcpy(sites->effect_clone, found, sizeof(found));
}

/* The only place of a shape in the image, or 0. */
static uint64_t only_shape(const uint8_t *image, uint64_t size, const short *shape, size_t count) {
    uint64_t found = 0;
    for (uint64_t at = 1; at + count <= size; ++at) {
        if (image[at] != (uint8_t)shape[0] || !shape_at(image, size, at, shape, count)) continue;
        if (found) return 0;
        found = at;
    }
    return found;
}

static uint64_t function_of_call(const uint8_t *image, uint64_t size, uint64_t call) {
    const int64_t target = branch_target(image, call);
    return target > 0 && (uint64_t)target < size ? (uint64_t)target : 0;
}

/* Optional groups, each whole or absent: without them the Teleport double, or the thrown weapons, stay native. */
static void locate_double(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    const uint64_t copy = only_shape(image, size, kDoubleEquipment, COUNT(kDoubleEquipment));
    const uint64_t init = only_shape(image, size, kUnitSlotInit, COUNT(kUnitSlotInit));
    int64_t target;
    if (!copy || !init || !reaches(image, size, copy + kDoubleUnitCall, kUnitOf, COUNT(kUnitOf), &target)) return;
    sites->double_equipment = copy + kDoubleEquipmentCall;
    sites->unit_slot_init = init;
}

static void locate_lost_weapons(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    const uint64_t shot = only_shape(image, size, kLostShot, COUNT(kLostShot));
    const uint64_t owner = only_shape(image, size, kShotOwner, COUNT(kShotOwner));
    const uint64_t drop = only_shape(image, size, kLostDrop, COUNT(kLostDrop));
    const uint64_t lookup = only_shape(image, size, kDropOwner, COUNT(kDropOwner));
    const uint64_t preload = only_shape(image, size, kLostPreload, COUNT(kLostPreload));
    const uint64_t load = only_shape(image, size, kActorLoad, COUNT(kActorLoad));
    const uint64_t release = only_shape(image, size, kActorRelease, COUNT(kActorRelease));
    int64_t target;
    if (!shot || !owner || !drop || !lookup || !preload || !load || !release ||
        !reaches(image, size, owner + kShotOwnerUnitCall, kUnitOf, COUNT(kUnitOf), &target))
        return;
    const uint64_t shot_record = function_of_call(image, size, shot + kLostShotCall);
    const uint64_t drop_record = function_of_call(image, size, drop + kLostDropCall);
    const uint64_t drop_unit = function_of_call(image, size, lookup + kDropOwnerCall);
    if (!shot_record || !drop_record || !drop_unit) return;
    sites->lost_shot = shot;
    sites->lost_drop = drop;
    sites->lost_preload = preload + kLostPreloadStore;
    sites->actor_load = load;
    sites->actor_release = release;
    sites->lost_shot_record = shot_record;
    sites->lost_shot_owner = owner;
    sites->lost_drop_record = drop_record;
    sites->lost_drop_unit = drop_unit;
}

static void locate_held_preload(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    const uint64_t names = only_shape(image, size, kHeldPreload, COUNT(kHeldPreload));
    if (names) sites->held_preload = names + kHeldPreloadStore;
}

/* Which weapon name function starts at `function`: the one that loads that default texture name, or -1. */
static int weapon_of_function(const uint8_t *image, uint64_t size, int64_t function) {
    if (function < 0 || (uint64_t)function + 0x140 > size) return -1;
    for (uint64_t at = (uint64_t)function; at < (uint64_t)function + 0x140 - 7; ++at) {
        if ((image[at] != 0x48 && image[at] != 0x4c) || image[at + 1] != 0x8d || (image[at + 2] & 0xc7) != 0x05) continue;
        int32_t rel;
        memcpy(&rel, image + at + 3, sizeof(rel));
        const int64_t text = (int64_t)at + 7 + rel;
        for (int w = 0; w < APPEARANCE_WEAPON_COUNT; ++w) {
            const size_t length = strlen(kWeaponDefault[w]) + 1;
            if (text >= 0 && (uint64_t)text + length <= size && !memcmp(image + text, kWeaponDefault[w], length)) return w;
        }
    }
    return -1;
}

/* A weapon site: which name function it reaches, consistent with the ones found before. */
static int weapon_site(const uint8_t *image, uint64_t size, uint64_t call, AppearanceSites *sites) {
    const int64_t target = branch_target(image, call);
    const int weapon = weapon_of_function(image, size, target);
    if (weapon < 0) return -1;
    if (sites->weapon_name[weapon] && sites->weapon_name[weapon] != (uint64_t)target) return -1;
    sites->weapon_name[weapon] = (uint64_t)target;
    return weapon;
}

static int locate_main(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    int units = 0, selects = 0, copies = 0, sets = 0, atlases = 0;
    int weapon_units[APPEARANCE_WEAPON_COUNT] = {0}, weapon_selects[APPEARANCE_WEAPON_COUNT] = {0};
    int64_t atlas = -1, target;
    for (uint64_t at = 0; at + 64 <= size; ++at) {
        switch (image[at]) {
        case 0x55:
            if (shape_at(image, size, at, kUnitGetter, COUNT(kUnitGetter))) {
                if (!reaches(image, size, at + kUnitGetterFirstCall, kUnitOf, COUNT(kUnitOf), &target) ||
                    !reaches(image, size, at + kUnitGetterSecondCall, kUnitOf, COUNT(kUnitOf), &target) ||
                    !reaches(image, size, at + kUnitGetterJump, kAtlasName, COUNT(kAtlasName), &target) ||
                    (atlas >= 0 && target != atlas))
                    return 0;
                atlas = target;
                if (units < 2) sites->unit_atlas[units] = at + kUnitGetterJump;
                ++units;
            } else if (shape_at(image, size, at, kEffectCopy, COUNT(kEffectCopy))) {
                if (!reaches(image, size, at + kEffectCopyCall, kUnitOf, COUNT(kUnitOf), &target)) return 0;
                sites->effect_copy = at;
                ++copies;
            } else if (shape_at(image, size, at, kWeaponGetter, COUNT(kWeaponGetter))) {
                if (!reaches(image, size, at + kWeaponGetterFirstCall, kUnitOf, COUNT(kUnitOf), &target) ||
                    !reaches(image, size, at + kWeaponGetterSecondCall, kUnitOf, COUNT(kUnitOf), &target))
                    return 0;
                const int weapon = weapon_site(image, size, at + kWeaponGetterJump, sites);
                if (weapon < 0) return 0;
                if (weapon_units[weapon] < 2) sites->unit_weapon[weapon][weapon_units[weapon]] = at + kWeaponGetterJump;
                ++weapon_units[weapon];
            }
            break;
        case 0x49:
            if (shape_at(image, size, at, kSelectPreview, COUNT(kSelectPreview))) {
                if (!reaches(image, size, at + kSelectCall, kAtlasName, COUNT(kAtlasName), &target) ||
                    (atlas >= 0 && target != atlas))
                    return 0;
                atlas = target;
                sites->select_atlas = at + kSelectCall;
                ++selects;
            } else if (shape_at(image, size, at, kWeaponSelect, COUNT(kWeaponSelect))) {
                const int weapon = weapon_site(image, size, at + kWeaponSelectCall, sites);
                if (weapon < 0) return 0;
                sites->select_weapon[weapon] = at + kWeaponSelectCall;
                ++weapon_selects[weapon];
            }
            break;
        case 0xc6:
            if (shape_at(image, size, at, kEffectSet, COUNT(kEffectSet))) {
                sites->effect_set = at;
                ++sets;
            }
            break;
        case 0x8b:
            if (shape_at(image, size, at, kEffectAtlas, COUNT(kEffectAtlas))) {
                if (!reaches(image, size, at + kEffectAtlasJump, kAtlasName, COUNT(kAtlasName), &target) ||
                    (atlas >= 0 && target != atlas))
                    return 0;
                atlas = target;
                sites->effect_atlas = at;
                ++atlases;
            }
            break;
        }
    }
    int weapons_found = 1;
    for (int w = 0; w < APPEARANCE_WEAPON_COUNT; ++w)
        weapons_found &= weapon_units[w] == 2 && weapon_selects[w] == 1 && sites->weapon_name[w] != 0;
    return units == 2 && selects == 1 && copies == 1 && sets == 1 && atlases == 1 && weapons_found;
}

int appearance_hooks_locate(const uint8_t *image, uint64_t size, AppearanceSites *sites) {
    memset(sites, 0, sizeof(*sites));
    if (!locate_main(image, size, sites)) {
        memset(sites, 0, sizeof(*sites));
        return 0;
    }
    locate_menu_portraits(image, size, sites);
    locate_effect_clones(image, size, sites);
    locate_double(image, size, sites);
    locate_lost_weapons(image, size, sites);
    locate_held_preload(image, size, sites);
    return 1;
}

static const AppearanceInstance *instances;
static size_t instance_count;
static AppearanceRecordOfUnit record_of_unit;
static AppearanceCampaign campaign;
static AppearanceWeaponName weapon_names[APPEARANCE_WEAPON_COUNT];
static AppearanceLostCalls lost_calls;
static _Atomic uint64_t party;
static AppearanceRemoteOf remote_of;
static AppearanceRemoteSerial remote_serial;
static AppearanceLocalSeen local_seen;
static AppearanceRemoteHolds remote_holds;
static AppearanceNote note_sink;
enum { kRemoteNumber = 0x8000 };

static uint64_t guest_u64(uint64_t address) {
    uint64_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static int32_t guest_i32(uint64_t address) {
    int32_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static int16_t guest_i16(uint64_t address) {
    int16_t value;
    memcpy(&value, (const void *)(uintptr_t)address, sizeof(value));
    return value;
}

static uint8_t guest_u8(uint64_t address) {
    return *(const uint8_t *)(uintptr_t)address;
}

/* The party is made once at game start; its seats hold the records the players play. */
static uint64_t seat_record(uint64_t unit) {
    typedef uint64_t (GUEST_HOOK_ABI *GameOf)(uint64_t unit);
    const int32_t slot = guest_i32(unit + UNIT_PLAYER_SLOT);
    if (slot < 0 || slot >= SEAT_COUNT) return 0;
    uint64_t seats = atomic_load(&party);
    if (!seats) {
        const GameOf game_of = (GameOf)(uintptr_t)guest_u64(guest_u64(unit) + UNIT_CONTEXT_VIRTUAL);
        const uint64_t game = game_of ? GUEST_CALL(uint64_t, game_of, unit) : 0;
        seats = game ? guest_u64(game + GAME_PARTY) : 0;
        if (!seats) return 0;
        atomic_store(&party, seats);
    }
    return seats + PARTY_SEATS + (uint64_t)slot * SEAT_SIZE;
}

void appearance_hooks_set_instances(const AppearanceInstance *list, size_t count) {
    instances = list;
    instance_count = list ? count : 0;
}

void appearance_hooks_set_record_of_unit(AppearanceRecordOfUnit function) {
    record_of_unit = function;
    atomic_store(&party, 0);
}

void appearance_hooks_set_campaign(AppearanceCampaign function) { campaign = function; }

void appearance_hooks_set_online(AppearanceRemoteOf of, AppearanceRemoteSerial serial, AppearanceLocalSeen seen) {
    remote_of = of;
    remote_serial = serial;
    local_seen = seen;
}

static int hooks_active(void) {
    return instance_count || remote_of;
}

/* Local instances are 1..count, remote looks kRemoteNumber | serial. */
static uint64_t instance_number(const AppearanceInstance *instance) {
    if (!instance) return 0;
    if (instance->remote) return kRemoteNumber | instance->remote;
    return (uint64_t)(instance - instances) + 1;
}

static const AppearanceInstance *instance_of_number(uint64_t number) {
    if (number & kRemoteNumber) return remote_serial ? remote_serial((uint16_t)(number & (kRemoteNumber - 1))) : NULL;
    return number >= 1 && number <= instance_count ? &instances[number - 1] : NULL;
}

/* Guest objects wearing a character's look, by address: each entry packs the object's address with the instance number
 * above bit 48, so a remote look whose player changed or left is no longer found by its number. */
enum { kBindingSlots = 256, kBindingProbes = 8 };
typedef _Atomic uint64_t Bindings[kBindingSlots];
static Bindings effect_bindings, unit_bindings, lost_bindings;
static const uint64_t kAddressMask = (1ull << 48) - 1;

static size_t binding_slot(uint64_t object, int probe) {
    return (size_t)(((object >> 4) ^ (object >> 12)) + (uint64_t)probe) % kBindingSlots;
}

/* The number the object was bound to, or 0. */
static uint64_t unbind(Bindings bindings, uint64_t object) {
    uint64_t number = 0;
    for (int p = 0; p < kBindingProbes; ++p) {
        _Atomic uint64_t *slot = &bindings[binding_slot(object, p)];
        uint64_t packed = atomic_load(slot);
        if (packed && (packed & kAddressMask) == object && atomic_compare_exchange_strong(slot, &packed, 0)) number = packed >> 48;
    }
    return number;
}

/* The number of another object that had to make room, or 0. */
static uint64_t bind_number(Bindings bindings, uint64_t object, uint64_t number) {
    unbind(bindings, object);
    if (!number) return 0;
    const uint64_t packed = object | number << 48;
    for (int p = 0; p < kBindingProbes; ++p) {
        uint64_t expected = 0;
        if (atomic_compare_exchange_strong(&bindings[binding_slot(object, p)], &expected, packed)) return 0;
    }
    return atomic_exchange(&bindings[binding_slot(object, 0)], packed) >> 48;
}

static uint64_t bound_number(Bindings bindings, uint64_t object) {
    for (int p = 0; p < kBindingProbes; ++p) {
        const uint64_t packed = atomic_load(&bindings[binding_slot(object, p)]);
        if (packed && (packed & kAddressMask) == object) return packed >> 48;
    }
    return 0;
}

static const AppearanceInstance *bound_instance(Bindings bindings, uint64_t object) {
    return instance_of_number(bound_number(bindings, object));
}

/* A unit of no seat: a player's double wears its player's look. */
static const AppearanceInstance *instance_of_double(uint64_t unit, int klass, int color) {
    const AppearanceInstance *instance = bound_instance(unit_bindings, unit);
    return instance && instance->klass == klass && instance->color == color ? instance : NULL;
}

/* Online, another player's seat wears that player's look from the room, never one of ours (a copied save has our
 * identity); every other seat keeps the offline rule. */
static const AppearanceInstance *instance_of_unit(uint64_t unit, int klass, int color) {
    const uint64_t record = record_of_unit ? record_of_unit(unit) : seat_record(unit);
    if (!record) return instance_of_double(unit, klass, color);
    if (!remote_of) return appearance_instance_of_record(record, klass, color);
    const int32_t owner = guest_i32(record + APPEARANCE_SEAT_OWNER);
    const int32_t slot = guest_i32(unit + UNIT_PLAYER_SLOT);
    if (owner == APPEARANCE_SEAT_REMOTE) return remote_of(slot, klass, color);
    const AppearanceInstance *instance = appearance_instance_of_record(record, klass, color);
    if (owner == APPEARANCE_SEAT_LOCAL && local_seen) local_seen(slot, instance);
    return instance;
}

void appearance_hooks_set_weapon_names(AppearanceWeaponName weapon, AppearanceWeaponName shield) {
    weapon_names[0] = weapon;
    weapon_names[1] = shield;
}

int appearance_same_identity(const uint8_t *a, const uint8_t *b) {
    return !memcmp(a, b, 6) && !memcmp(a + 8, b + 8, APPEARANCE_IDENTITY_BYTES - 8);
}

static int instance_in_campaign(const AppearanceInstance *instance) {
    if (instance->remote || !instance->title_id[0] || !instance->save_dir[0] || !campaign) return 1;
    char title[APPEARANCE_SAVE_TITLE_BYTES], dir[APPEARANCE_SAVE_DIR_BYTES];
    if (!campaign(title, sizeof(title), dir, sizeof(dir))) return 0;
    return !strcmp(title, instance->title_id) && !strcmp(dir, instance->save_dir);
}

const AppearanceInstance *appearance_instance_of_record(uint64_t record, int klass, int color) {
    if (!record || !instance_count) return NULL;
    if (guest_u8(record + APPEARANCE_RECORD_CLASS) != klass || guest_u8(record + APPEARANCE_RECORD_COLOR) != color) return NULL;
    const uint8_t *identity = (const uint8_t *)(uintptr_t)(record + APPEARANCE_RECORD_IDENTITY);
    for (size_t i = 0; i < instance_count; ++i) {
        const AppearanceInstance *instance = &instances[i];
        if (instance->klass == klass && instance->color == color && instance_in_campaign(instance) &&
            appearance_same_identity(instance->identity, identity))
            return instance;
    }
    return NULL;
}

static void answer(GuestRegs *regs, const AppearanceInstance *instance) {
    regs->rax = (uint64_t)(uintptr_t)instance->entry;
    regs->skip = 1;
}

void GUEST_HOOK_ABI appearance_unit_atlas(GuestRegs *regs) {
    const uint64_t unit = regs->rax;
    const int klass = (int)(int32_t)regs->rdi, color = (int)(uint32_t)regs->rsi;
    if (!unit || !hooks_active()) return;
    const AppearanceInstance *instance = instance_of_unit(unit, klass, color);
    if (instance) answer(regs, instance);
}

void GUEST_HOOK_ABI appearance_select_atlas(GuestRegs *regs) {
    const uint64_t record = regs->rax;
    const int klass = (int)(int32_t)regs->rdi, color = (int)(uint32_t)regs->rsi;
    const AppearanceInstance *instance = appearance_instance_of_record(record, klass, color);
    if (instance) answer(regs, instance);
}

static void answer_menu_portrait(GuestRegs *regs, const AppearanceInstance *instance) {
    if (!instance || !instance->wizard_menu_portrait) return;
    regs->rax = (uint64_t)(uintptr_t)APPEARANCE_WIZARD_MENU_ENTRY;
    regs->skip = 1;
}

void GUEST_HOOK_ABI appearance_unit_menu_portrait(GuestRegs *regs) {
    const uint64_t unit = regs->rax;
    if (regs->rdi == 5 && unit && hooks_active())
        answer_menu_portrait(regs, instance_of_unit(unit, 5, guest_u8(unit + UNIT_COLOR)));
}

void GUEST_HOOK_ABI appearance_record_menu_portrait(GuestRegs *regs) {
    const uint64_t record = regs->rax;
    if (regs->rdi == 5 && record && instance_count)
        answer_menu_portrait(regs, appearance_instance_of_record(record, 5, guest_u8(record + APPEARANCE_RECORD_COLOR)));
}

/* The custom weapon only where the game would draw the default one: the native name is asked first. */
static void answer_weapon(GuestRegs *regs, const AppearanceInstance *instance, int weapon) {
    if (!instance || !instance->weapons[weapon].entry[0] || !weapon_names[weapon]) return;
    const char *native = GUEST_CALL(const char *, weapon_names[weapon], (int)(int32_t)regs->rdi, (uint32_t)regs->rsi);
    if (!native || strcmp(native, instance->weapons[weapon].native) != 0) return;
    regs->rax = (uint64_t)(uintptr_t)instance->weapons[weapon].entry;
    regs->skip = 1;
}

static void unit_weapon(GuestRegs *regs, int weapon) {
    const uint64_t unit = regs->rax;
    if (!unit || !hooks_active()) return;
    answer_weapon(regs, instance_of_unit(unit, (int)(int32_t)regs->rdi, guest_u8(unit + UNIT_COLOR)), weapon);
}

static void select_weapon(GuestRegs *regs, int weapon) {
    const uint64_t record = regs->rcx;
    if (!record || !instance_count) return;
    answer_weapon(regs, appearance_instance_of_record(record, (int)(int32_t)regs->rdi, guest_u8(record + APPEARANCE_RECORD_COLOR)),
                  weapon);
}

void GUEST_HOOK_ABI appearance_unit_weapon(GuestRegs *regs) {
    unit_weapon(regs, 0);
}

void GUEST_HOOK_ABI appearance_unit_shield(GuestRegs *regs) {
    unit_weapon(regs, 1);
}

void GUEST_HOOK_ABI appearance_select_weapon(GuestRegs *regs) {
    select_weapon(regs, 0);
}

void GUEST_HOOK_ABI appearance_select_shield(GuestRegs *regs) {
    select_weapon(regs, 1);
}

/* Effect objects live briefly and are reused: each look copy binds the object to its owner's instance, and an explicit
 * look unbinds it. */
void GUEST_HOOK_ABI appearance_effect_copy(GuestRegs *regs) {
    const uint64_t effect = regs->rdi, owner = regs->rsi;
    if (!effect || effect > kAddressMask || !hooks_active()) return;
    const uint64_t unit = owner ? guest_u64(owner + OWNER_UNIT) : 0;
    const AppearanceInstance *instance = unit ? instance_of_unit(unit, guest_i16(owner + OWNER_CLASS), guest_u8(unit + UNIT_COLOR)) : NULL;
    bind_number(effect_bindings, effect, instance_number(instance));
}

/* Set by a clone site just before its explicit set call on the same thread, consumed by that call: a number, not a
 * pointer, so a remote look that changes in between is looked up again when drawn. */
static _Thread_local struct {
    uint64_t effect, number;
} pending_clone;

void GUEST_HOOK_ABI appearance_effect_clone(GuestRegs *regs) {
    const uint64_t effect = regs->rdi, actor = regs->r12;
    pending_clone.effect = 0;
    if (!effect || effect > kAddressMask || !actor || !hooks_active()) return;
    const uint64_t unit = guest_u64(actor + OWNER_UNIT);
    const AppearanceInstance *instance = unit ? instance_of_unit(unit, (int16_t)regs->rsi, (int16_t)regs->rdx) : NULL;
    if (!instance) return;
    pending_clone.effect = effect;
    pending_clone.number = instance_number(instance);
}

void GUEST_HOOK_ABI appearance_effect_set(GuestRegs *regs) {
    const uint64_t effect = regs->rdi;
    const uint64_t clone = pending_clone.effect == effect ? pending_clone.number : 0;
    pending_clone.effect = 0;
    if (!effect || effect > kAddressMask) return;
    bind_number(effect_bindings, effect, clone);
}

void GUEST_HOOK_ABI appearance_effect_atlas(GuestRegs *regs) {
    const uint64_t effect = regs->rdi;
    if (!effect || effect > kAddressMask || !hooks_active()) return;
    const AppearanceInstance *instance = bound_instance(effect_bindings, effect);
    if (!instance || instance->klass != guest_i16(effect + EFFECT_CLASS) || instance->color != guest_i16(effect + EFFECT_COLOR))
        return;
    answer(regs, instance);
}

void GUEST_HOOK_ABI appearance_double_equipment(GuestRegs *regs) {
    const uint64_t unit = regs->rdi - UNIT_EQUIPMENT, owner = regs->rsi - UNIT_EQUIPMENT;
    if (regs->rdi <= UNIT_EQUIPMENT || regs->rsi <= UNIT_EQUIPMENT || unit > kAddressMask) return;
    const AppearanceInstance *instance =
        hooks_active() ? instance_of_unit(owner, guest_u8(owner + UNIT_CLASS), guest_u8(owner + UNIT_COLOR)) : NULL;
    bind_number(unit_bindings, unit, instance_number(instance));
}

/* Every unit starts here, so a new one at a double's address never inherits its look. */
void GUEST_HOOK_ABI appearance_unit_slot_init(GuestRegs *regs) {
    if (regs->rbx && regs->rbx <= kAddressMask) unbind(unit_bindings, regs->rbx);
}

void appearance_hooks_set_lost_calls(const AppearanceLostCalls *calls) {
    lost_calls = calls ? *calls : (AppearanceLostCalls){0};
}

/* The game keeps these names in lower case, the archive in upper. */
static int same_texture(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b) {
        const char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a, y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

static const AppearanceInstance *instance_of_actor(uint64_t actor) {
    const uint64_t unit = actor ? guest_u64(actor + OWNER_UNIT) : 0;
    return unit ? instance_of_unit(unit, guest_u8(unit + UNIT_CLASS), guest_u8(unit + UNIT_COLOR)) : NULL;
}

/* A weapon away from its owner's hands: custom only for that player's own default weapon. */
static const char *lost_entry(const AppearanceInstance *instance, const char *native) {
    for (int w = 0; instance && native && w < APPEARANCE_WEAPON_COUNT; ++w)
        if (instance->lost[w].entry[0] && same_texture(instance->lost[w].native, native)) return instance->lost[w].entry;
    return NULL;
}

void appearance_hooks_set_remote_holds(const AppearanceRemoteHolds *holds) {
    remote_holds = holds ? *holds : (AppearanceRemoteHolds){0};
}

static void let_go(uint64_t number) {
    if ((number & kRemoteNumber) && remote_holds.release) remote_holds.release((uint16_t)(number & (kRemoteNumber - 1)));
}

static const char *record_texture(uint64_t record) {
    return record ? (const char *)(uintptr_t)guest_u64(record + RECORD_TEXTURE) : NULL;
}

static int answer_name(GuestRegs *regs, const char *entry) {
    if (!entry) return 0;
    regs->rax = (uint64_t)(uintptr_t)entry;
    regs->skip = 1;
    return 1;
}

/* The game loads a weapon object's texture by name, then asks the name again until that one is loaded: the first answer
 * stands for the object's life, whoever leaves meanwhile. */
static int answer_bound_lost(GuestRegs *regs, uint64_t object, const char *native) {
    const uint64_t number = bound_number(lost_bindings, object);
    const AppearanceInstance *instance = !(number & kRemoteNumber) ? instance_of_number(number)
                                         : remote_holds.held       ? remote_holds.held((uint16_t)(number & (kRemoteNumber - 1)))
                                                                   : NULL;
    return answer_name(regs, lost_entry(instance, native));
}

static void answer_lost(GuestRegs *regs, uint64_t object, uint64_t actor, const char *native) {
    const AppearanceInstance *instance = instance_of_actor(actor);
    if (!answer_name(regs, lost_entry(instance, native)) || object > kAddressMask) return;
    if (instance->remote && !(remote_holds.hold && remote_holds.hold(instance->remote))) return;
    let_go(unbind(lost_bindings, object));
    let_go(bind_number(lost_bindings, object, instance_number(instance)));
}

void GUEST_HOOK_ABI appearance_actor_resources(GuestRegs *regs) {
    if (regs->rdi && regs->rdi <= kAddressMask) let_go(unbind(lost_bindings, regs->rdi));
}

void GUEST_HOOK_ABI appearance_lost_shot(GuestRegs *regs) {
    const uint64_t shot = regs->rdi;
    if (!shot || !hooks_active() || !lost_calls.shot_record || !lost_calls.shot_owner) return;
    const char *native = record_texture(GUEST_CALL(uint64_t, lost_calls.shot_record, guest_i32(shot + SHOT_WEAPON_INDEX)));
    if (native && !answer_bound_lost(regs, shot, native))
        answer_lost(regs, shot, GUEST_CALL(uint64_t, lost_calls.shot_owner, shot), native);
}

/* The owner is found as the game links a dropped weapon back to it. */
static uint64_t drop_owner(uint64_t drop) {
    typedef uint64_t(GUEST_HOOK_ABI *UnitList)(uint64_t unit);
    const int32_t id = guest_i32(drop + DROP_OWNER_ID);
    const uint64_t unit = guest_u64(drop + OWNER_UNIT);
    if (id < 0 || !unit) return 0;
    const UnitList list_of = (UnitList)(uintptr_t)guest_u64(guest_u64(unit) + UNIT_LIST_VIRTUAL);
    const uint64_t units = list_of ? GUEST_CALL(uint64_t, list_of, unit) : 0;
    const uint64_t owner = units ? GUEST_CALL(uint64_t, lost_calls.unit_of_id, units, id) : 0;
    const uint64_t entry = owner ? guest_u64(owner + LIST_ENTRY_ACTOR) : 0;
    return entry ? guest_u64(entry + ENTRY_ACTOR) : 0;
}

void GUEST_HOOK_ABI appearance_lost_drop(GuestRegs *regs) {
    const uint64_t drop = regs->rdi;
    if (!drop || !hooks_active() || !lost_calls.drop_record || !lost_calls.unit_of_id) return;
    const char *native = record_texture(GUEST_CALL(uint64_t, lost_calls.drop_record, drop + DROP_ITEM));
    if (native && !answer_bound_lost(regs, drop, native)) answer_lost(regs, drop, drop_owner(drop), native);
}

void GUEST_HOOK_ABI appearance_lost_preload(GuestRegs *regs) {
    if (!hooks_active()) return;
    const char *entry = lost_entry(instance_of_actor(regs->rbx), (const char *)(uintptr_t)regs->rdx);
    if (entry) regs->rdx = (uint64_t)(uintptr_t)entry;
}

void GUEST_HOOK_ABI appearance_held_preload(GuestRegs *regs) {
    const uint64_t base = regs->r13 && regs->r14 && hooks_active() ? guest_u64(regs->r13 + HOLDER_ACTOR) : 0;
    const char *entry = base ? lost_entry(instance_of_actor(base - ACTOR_BASE), (const char *)(uintptr_t)regs->r14) : NULL;
    if (entry) regs->r14 = (uint64_t)(uintptr_t)entry;
}

void appearance_hooks_set_notes(AppearanceNote sink) { note_sink = sink; }

static void note(const char *text) {
    if (note_sink) note_sink(text);
    else printf("Appearance runtime: %s\n", text);
}

enum {
    kHookTotal = APPEARANCE_HOOK_COUNT + APPEARANCE_CLONE_HOOK_COUNT + APPEARANCE_DOUBLE_HOOK_COUNT + APPEARANCE_LOST_HOOK_COUNT +
                 APPEARANCE_HELD_HOOK_COUNT + APPEARANCE_MENU_HOOK_COUNT
};

size_t appearance_hooks_stub_bytes(void) {
    return kHookTotal * guest_hook_stub_size();
}

/* A group the game still runs without: all its hooks or none. */
static int install_group(uint8_t *image, uint64_t size, uint64_t entry, GuestHook *hooks, size_t count, uint8_t *stubs, size_t stubs_size,
                         size_t used) {
    size_t bad = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!hooks[i].offset || hooks[i].offset + (uint64_t)hooks[i].length > size) return 0;
        memcpy(hooks[i].original, image + hooks[i].offset, hooks[i].length);
    }
    return stubs_size >= used &&
           guest_hooks_install(image, size, entry, NULL, hooks, count, stubs + used, stubs_size - used, &bad) == GUEST_HOOK_OK;
}

int appearance_hooks_install(uint8_t *image, uint64_t size, uint64_t entry, const AppearanceSites *sites, uint8_t *stubs,
                             size_t stubs_size) {
    GuestHook hooks[APPEARANCE_HOOK_COUNT] = {
        {"unit atlas", (uint32_t)sites->unit_atlas[0], 5, {0}, appearance_unit_atlas},
        {"unit atlas", (uint32_t)sites->unit_atlas[1], 5, {0}, appearance_unit_atlas},
        {"select atlas", (uint32_t)sites->select_atlas, 5, {0}, appearance_select_atlas},
        {"effect look copy", (uint32_t)sites->effect_copy, kEffectCopyLength, {0}, appearance_effect_copy},
        {"effect look set", (uint32_t)sites->effect_set, kEffectSetLength, {0}, appearance_effect_set},
        {"effect atlas", (uint32_t)sites->effect_atlas, kEffectAtlasLength, {0}, appearance_effect_atlas},
        {"unit weapon", (uint32_t)sites->unit_weapon[0][0], 5, {0}, appearance_unit_weapon},
        {"unit weapon", (uint32_t)sites->unit_weapon[0][1], 5, {0}, appearance_unit_weapon},
        {"unit shield", (uint32_t)sites->unit_weapon[1][0], 5, {0}, appearance_unit_shield},
        {"unit shield", (uint32_t)sites->unit_weapon[1][1], 5, {0}, appearance_unit_shield},
        {"select weapon", (uint32_t)sites->select_weapon[0], 5, {0}, appearance_select_weapon},
        {"select shield", (uint32_t)sites->select_weapon[1], 5, {0}, appearance_select_shield},
    };
    for (size_t i = 0; i < APPEARANCE_HOOK_COUNT; ++i) {
        if (!hooks[i].offset || hooks[i].offset + (uint64_t)hooks[i].length > size) return 0;
        memcpy(hooks[i].original, image + hooks[i].offset, hooks[i].length);
    }
    size_t bad = 0;
    const GuestHookStatus status =
        guest_hooks_install(image, size, entry, NULL, hooks, APPEARANCE_HOOK_COUNT, stubs, stubs_size, &bad);
    if (status != GUEST_HOOK_OK) {
        char text[96];
        snprintf(text, sizeof(text), "hook %s not installed: %s", hooks[bad].name, guest_hook_status_text(status));
        note(text);
        return 0;
    }
    appearance_hooks_set_weapon_names((AppearanceWeaponName)(uintptr_t)(image + sites->weapon_name[0]),
                                      (AppearanceWeaponName)(uintptr_t)(image + sites->weapon_name[1]));
    size_t used = APPEARANCE_HOOK_COUNT * guest_hook_stub_size();
    GuestHook clones[APPEARANCE_CLONE_HOOK_COUNT];
    for (size_t c = 0; c < COUNT(clones); ++c)
        clones[c] = (GuestHook){"effect look clone", (uint32_t)sites->effect_clone[c], 5, {0}, appearance_effect_clone};
    if (!install_group(image, size, entry, clones, COUNT(clones), stubs, stubs_size, used))
        note("effect look clone sites unavailable; the Elf's arrows and phials stay native");
    used += APPEARANCE_CLONE_HOOK_COUNT * guest_hook_stub_size();
    GuestHook doubles[APPEARANCE_DOUBLE_HOOK_COUNT] = {
        {"double equipment", (uint32_t)sites->double_equipment, 5, {0}, appearance_double_equipment},
        {"unit slot init", (uint32_t)sites->unit_slot_init, kUnitSlotInitLength, {0}, appearance_unit_slot_init},
    };
    if (!install_group(image, size, entry, doubles, COUNT(doubles), stubs, stubs_size, used))
        note("double sites unavailable; Teleport stays native");
    used += APPEARANCE_DOUBLE_HOOK_COUNT * guest_hook_stub_size();
    GuestHook lost[APPEARANCE_LOST_HOOK_COUNT] = {
        {"thrown weapon", (uint32_t)sites->lost_shot, kLostShotCall, {0}, appearance_lost_shot},
        {"dropped weapon", (uint32_t)sites->lost_drop, kLostDropCall, {0}, appearance_lost_drop},
        {"thrown weapon preload", (uint32_t)sites->lost_preload, 8, {0}, appearance_lost_preload},
        {"actor load", (uint32_t)sites->actor_load, kActorResourcesLength, {0}, appearance_actor_resources},
        {"actor release", (uint32_t)sites->actor_release, kActorResourcesLength, {0}, appearance_actor_resources},
    };
    if (install_group(image, size, entry, lost, COUNT(lost), stubs, stubs_size, used)) {
        lost_calls.shot_record = (uint64_t(GUEST_HOOK_ABI *)(int32_t))(uintptr_t)(image + sites->lost_shot_record);
        lost_calls.shot_owner = (uint64_t(GUEST_HOOK_ABI *)(uint64_t))(uintptr_t)(image + sites->lost_shot_owner);
        lost_calls.drop_record = (uint64_t(GUEST_HOOK_ABI *)(uint64_t))(uintptr_t)(image + sites->lost_drop_record);
        lost_calls.unit_of_id = (uint64_t(GUEST_HOOK_ABI *)(uint64_t, int32_t))(uintptr_t)(image + sites->lost_drop_unit);
    } else {
        note("thrown weapon sites unavailable; weapons out of the hands stay native");
    }
    used += APPEARANCE_LOST_HOOK_COUNT * guest_hook_stub_size();
    GuestHook held[APPEARANCE_HELD_HOOK_COUNT] = {
        {"held item preload", (uint32_t)sites->held_preload, kHeldPreloadLength, {0}, appearance_held_preload},
    };
    if (!install_group(image, size, entry, held, COUNT(held), stubs, stubs_size, used))
        note("held item preload site unavailable; its texture is loaded when thrown");
    used += APPEARANCE_HELD_HOOK_COUNT * guest_hook_stub_size();
    for (size_t i = 0; i < instance_count; ++i) {
        if (!instances[i].wizard_menu_portrait) continue;
        GuestHook menu[APPEARANCE_MENU_HOOK_COUNT] = {
            {"menu unit portrait", (uint32_t)sites->menu_portrait[0], 5, {0}, appearance_unit_menu_portrait},
            {"menu party portrait", (uint32_t)sites->menu_portrait[1], 5, {0}, appearance_unit_menu_portrait},
            {"menu record portrait", (uint32_t)sites->menu_portrait[2], 5, {0}, appearance_record_menu_portrait},
        };
        if (!install_group(image, size, entry, menu, COUNT(menu), stubs, stubs_size, used))
            note("Wizard menu portrait hooks unavailable");
        break;
    }
    return 1;
}
