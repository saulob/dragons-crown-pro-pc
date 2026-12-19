/* Custom character looks per character: the game names a player atlas by class and colour preset only, so every
 * character of one class and preset would share one texture. The hooked atlas-name sites answer with a per-character
 * archive entry instead, found from the game's own character identity (the record block it matches saved characters
 * by); any other character keeps the native name. */
#ifndef DCP_APPEARANCE_HOOKS_H
#define DCP_APPEARANCE_HOOKS_H

#include <stddef.h>
#include <stdint.h>

#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    APPEARANCE_IDENTITY_BYTES = 18,
    APPEARANCE_RECORD_IDENTITY = 0x104, /* in a runtime character record; the save file's record holds it at +0x1d4 */
    APPEARANCE_RECORD_CLASS = 0x27,
    APPEARANCE_RECORD_COLOR = 0x28,
    APPEARANCE_ENTRY_BYTES = 64,
    APPEARANCE_LABEL_BYTES = 80,
    APPEARANCE_SAVE_TITLE_BYTES = 16,
    APPEARANCE_SAVE_DIR_BYTES = 32,
    APPEARANCE_WEAPON_NAME_BYTES = 48,
    APPEARANCE_WEAPON_COUNT = 2, /* the weapon, then the Fighter's shield */
    APPEARANCE_HOOK_COUNT = 12,
    APPEARANCE_MENU_HOOK_COUNT = 3,
    APPEARANCE_CLONE_HOOK_COUNT = 3,
    APPEARANCE_DOUBLE_HOOK_COUNT = 2,
    APPEARANCE_LOST_HOOK_COUNT = 5,
    APPEARANCE_HELD_HOOK_COUNT = 1,
    APPEARANCE_RECIPE_BYTES = 84, /* appearance_net.h kMaxBytes */
    APPEARANCE_SEAT_OWNER = 0x21e0, /* in a party seat: -1 empty, 0 this client, 1 another online player */
    APPEARANCE_SEAT_LOCAL = 0,
    APPEARANCE_SEAT_REMOTE = 1
};

#define APPEARANCE_WIZARD_MENU_ENTRY "OTHER/BG_WIZARD_UP.FTX"

/* A default weapon texture replaced for one character; the equipped item's own texture is never replaced. */
typedef struct {
    char native[APPEARANCE_WEAPON_NAME_BYTES]; /* PLAYER/FIGHTER00_ARMS01.FTX */
    char entry[APPEARANCE_ENTRY_BYTES];        /* empty: native */
} AppearanceWeapon;

typedef struct {
    uint8_t identity[APPEARANCE_IDENTITY_BYTES];
    uint8_t klass, color;              /* drawn custom only while the character still has this class and preset */
    char entry[APPEARANCE_ENTRY_BYTES]; /* the per-character atlas in the archive */
    char label[APPEARANCE_LABEL_BYTES]; /* "DATA 1 slot 2 Amazon colour 0" */
    AppearanceWeapon weapons[APPEARANCE_WEAPON_COUNT];
    AppearanceWeapon lost[APPEARANCE_WEAPON_COUNT]; /* the same weapons thrown and on the ground */
    uint8_t recipe[APPEARANCE_RECIPE_BYTES]; /* the look as the other players of an online room get it */
    uint8_t recipe_size;
    uint8_t wizard_menu_portrait;
    uint16_t remote; /* 0: a saved character of this client; else the serial of another online player's look */
    char title_id[APPEARANCE_SAVE_TITLE_BYTES]; /* the save container; empty: any (remote looks and tests) */
    char save_dir[APPEARANCE_SAVE_DIR_BYTES];
} AppearanceInstance;

/* The two in-game atlas getters' tail jumps, the Edit character preview's call, the effect look copy and explicit set,
 * the effect atlas name; then the same getters and preview call for the weapon and shield texture names, and the two
 * name functions they reach. */
typedef struct {
    uint64_t unit_atlas[2], select_atlas, effect_copy, effect_set, effect_atlas;
    uint64_t unit_weapon[APPEARANCE_WEAPON_COUNT][2], select_weapon[APPEARANCE_WEAPON_COUNT], weapon_name[APPEARANCE_WEAPON_COUNT];
    uint64_t menu_portrait[APPEARANCE_MENU_HOOK_COUNT];
    uint64_t effect_clone[APPEARANCE_CLONE_HOOK_COUNT]; /* explicit sets that copy the actor's own class and preset */
    uint64_t double_equipment, unit_slot_init;          /* the Teleport double: its equipment copy, every unit's creation */
    uint64_t lost_shot, lost_drop, lost_preload;        /* the thrown weapon's, the dropped one's and the preloaded names */
    uint64_t actor_load, actor_release;                 /* every actor's resources: a new life, its end */
    uint64_t held_preload;                              /* another equipped item's preloaded names */
    uint64_t lost_shot_record, lost_shot_owner, lost_drop_record, lost_drop_unit; /* functions their handlers call */
} AppearanceSites;

/* 1 when every site is found exactly where its shape is unique and all name calls reach the same atlas function. */
int appearance_hooks_locate(const uint8_t *image, uint64_t size, AppearanceSites *sites);

/* Whether two identities name the same character, as the game compares them (bytes 6 and 7 are not part of it). */
int appearance_same_identity(const uint8_t *a, const uint8_t *b);

/* The instance for a runtime record drawn with `klass` and `color`, or NULL (native). */
const AppearanceInstance *appearance_instance_of_record(uint64_t record, int klass, int color);

/* Borrowed for the life of the process. */
void appearance_hooks_set_instances(const AppearanceInstance *instances, size_t count);

/* The record a unit plays: its party seat's. Replaced in the tests. */
typedef uint64_t (*AppearanceRecordOfUnit)(uint64_t unit);
void appearance_hooks_set_record_of_unit(AppearanceRecordOfUnit record_of_unit);

/* The save the game has mounted: (title id, save directory), 0 when none. A saved look of another container never
 * matches, so two independent characters sharing an identity keep their own. */
typedef unsigned (*AppearanceCampaign)(char *title_id, size_t title_size, char *save_dir, size_t dir_size);
void appearance_hooks_set_campaign(AppearanceCampaign campaign);

/* Online: a seat of another player is drawn with that player's look, by party slot, never with this client's saved
 * looks; other seats keep the offline rule. `seen` hears each look the game draws in this client's seats (NULL
 * instance: native). `remote_serial` gives a remote look back while it is still the current one. All NULL: offline. */
typedef const AppearanceInstance *(*AppearanceRemoteOf)(int slot, int klass, int color);
typedef const AppearanceInstance *(*AppearanceRemoteSerial)(uint16_t serial);
typedef void (*AppearanceLocalSeen)(int slot, const AppearanceInstance *instance);
void appearance_hooks_set_online(AppearanceRemoteOf remote_of, AppearanceRemoteSerial remote_serial, AppearanceLocalSeen seen);

/* A weapon object keeps the remote look it was made with, its owner gone or not: `hold` (0 when the look is no longer
 * there) is paired with one `release`, and `held` gives a held look back. NULL: such weapons follow their owner. */
typedef struct {
    int (*hold)(uint16_t serial);
    const AppearanceInstance *(*held)(uint16_t serial);
    void (*release)(uint16_t serial);
} AppearanceRemoteHolds;
void appearance_hooks_set_remote_holds(const AppearanceRemoteHolds *holds);

/* The game's weapon and shield texture name functions (class, item); installing sets them, the tests replace them. */
typedef const char *(GUEST_HOOK_ABI *AppearanceWeaponName)(int klass, uint32_t item);
void appearance_hooks_set_weapon_names(AppearanceWeaponName weapon, AppearanceWeaponName shield);

/* The game's functions a thrown or dropped weapon is traced with; installing sets them, the tests replace them. */
typedef struct {
    uint64_t(GUEST_HOOK_ABI *shot_record)(int32_t index);             /* the texture record, its name at +8 */
    uint64_t(GUEST_HOOK_ABI *shot_owner)(uint64_t shot);              /* the actor that threw it */
    uint64_t(GUEST_HOOK_ABI *drop_record)(uint64_t item);
    uint64_t(GUEST_HOOK_ABI *unit_of_id)(uint64_t units, int32_t id); /* 0 once the owner is gone */
} AppearanceLostCalls;
void appearance_hooks_set_lost_calls(const AppearanceLostCalls *calls);

/* Where the install reports a hook or group it could not place; the default prints "Appearance runtime: <text>". */
typedef void (*AppearanceNote)(const char *text);
void appearance_hooks_set_notes(AppearanceNote sink);

size_t appearance_hooks_stub_bytes(void);

/* Installs all the main hooks or none, then each optional group found; returns 1 when installed. */
int appearance_hooks_install(uint8_t *image, uint64_t size, uint64_t entry, const AppearanceSites *sites, uint8_t *stubs,
                             size_t stubs_size);

void GUEST_HOOK_ABI appearance_unit_atlas(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_select_atlas(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_effect_copy(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_effect_set(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_effect_clone(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_effect_atlas(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_double_equipment(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_unit_slot_init(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_lost_shot(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_lost_drop(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_lost_preload(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_held_preload(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_actor_resources(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_unit_weapon(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_unit_shield(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_select_weapon(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_select_shield(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_unit_menu_portrait(GuestRegs *regs);
void GUEST_HOOK_ABI appearance_record_menu_portrait(GuestRegs *regs);

#ifdef __cplusplus
}
#endif

#endif
