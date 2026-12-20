/* The launcher, called by the loader before the guest and the game window exist. */
#ifndef DCP_LAUNCHER_H
#define DCP_LAUNCHER_H

#include <stddef.h>
#include <stdint.h>

#include "appearance_hooks.h"
#include "feature_sites.h"
#include "hp_override_hooks.h"

#include "cyrillic_glyphs.h"
#include "dcp_gpu_probe.h"
#include "dcp_resolution.h"
#include "hangul_glyphs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when the processor and graphics system can run the game. Otherwise 0, with what is wrong and what to do about it in
 * the buffers. */
typedef int (*DcpGraphicsCheck)(char *cause, size_t cause_size, char *advice, size_t advice_size);

typedef struct {
    const char *app0;          /* prepared game folder (/app0) */
    const char *image_dir;     /* folder with boot.bin, content.bin and image.json */
    const char *user_dir;      /* user data; dcp.ini lives here unless settings_file is set */
    const char *settings_file; /* NULL: <user_dir>/dcp.ini */
    const char *logs_dir;      /* NULL when unknown */
    int skip_once;             /* --dcp-skip-launcher: do not show it unless the game files are not ready */
    int force_show;            /* --launcher: show it even when "Show this launcher" is off, like holding Shift */
    DcpGraphicsCheck check_graphics; /* NULL: Play does not check; see dcp_check_vulkan */
    int game_process;          /* Windows: with Allow overlay programs on, Play starts the game as a process of its own */
    const char *log_file;      /* this run's log, continued by the game process; NULL when there is none */
    const char *launcher_renderer; /* --launcher-renderer: "auto", "software" or "direct3d11"; NULL is "auto". Only the
                                    * launcher's own window; never saved and never passed to the game */
} DcpLauncherConfig;

/* 1 when `value` is a --launcher-renderer value this system has. */
int dcp_launcher_renderer_known(const char *value);

/* NULL asks for the default, which is relative to the executable (launcher/paths.h). */
typedef struct {
    const char *boot;
    const char *content_profile;
    const char *app0;
    const char *user_dir;
    const char *logs_dir;
} DcpPathRequest;

typedef struct {
    char boot[4096];
    char content_profile[4096];
    char app0[4096];
    char image_dir[4096];
    char user_dir[4096];
    char logs_dir[4096];
    char error[512]; /* why the paths cannot be used, when it is known (DCP_GAME_BUILD) */
} DcpPaths;

/* 0 when the executable's folder is unknown, a path does not fit or DCP_GAME_BUILD cannot be used. */
int dcp_resolve_paths(const DcpPathRequest *request, DcpPaths *paths);

/* The folder holding this run's log: the log_file's parent when one is given, else logs_dir. 0 when
 * neither yields a path. */
int dcp_logs_directory(const char *logs_dir, const char *log_file, char *out, size_t size);

/* Index into dcp_resolutions (dcp_resolution.h) of the render_resolution in the settings file, among the resolutions the
 * build image_dir was built from: 0 (native) when the file or the value is missing or the build has no verified render
 * resolution sites. */
int dcp_render_resolution(const char *settings_file, const char *image_dir);

/* Index into dcp_aspect_ratios of the aspect_ratio in the settings file, among the shapes the build image_dir was built
 * from: 0 (16:9 Original) when the file or the value is missing or the build has no verified render resolution sites. */
int dcp_aspect_ratio(const char *settings_file, const char *image_dir);

/* dcp_aspect_ratio for a display of that size: the saved Automatic (DCP_ASPECT_AUTO_KEY) picks the closest shape, 16:9
 * when the size is not positive. */
int dcp_aspect_ratio_for(const char *settings_file, const char *image_dir, int display_width, int display_height);

/* 1 when the saved aspect_ratio is Automatic and the build can use it. */
int dcp_aspect_ratio_is_auto(const char *settings_file, const char *image_dir);

/* The bounds in pixels of the monitor the settings file selects. Returns 0 and zeros when no display is known. Opens
 * SDL's video subsystem for the query only. Not on Android, where the game's surface is the display. */
int dcp_display_size(const char *settings_file, int *width, int *height);

/* The system language the game is told for the text_language in the settings file, among the languages the prepared
 * game folder app0 holds of the build image_dir was built from: the first of them (English when the build is unknown)
 * when the file or the value is missing or not one of them. */
int dcp_text_language(const char *settings_file, const char *image_dir, const char *app0);

/* Whether the saved text_language is the port's Brazilian Portuguese translation. */
int dcp_text_language_is_portuguese_brazil(const char *settings_file, const char *image_dir, const char *app0);

/* The launcher key ("english", "brazilian_portuguese", ...) of the language dcp_text_language resolves. */
void dcp_text_language_key(const char *settings_file, const char *image_dir, const char *app0, char *out, size_t size);

typedef struct {
    uint64_t offset, size;
    const unsigned char *data;
} DcpFilePatch;
/* For a saved text_language that is the port's translation of an archive slot (dcp_text_language tells the game that
 * slot): the regional archive's file name, its length and the byte ranges that make app0's copy read translated (valid
 * until the next call). NULL for every other language. `message` says how much is translated or why it is not, empty
 * when the language is not a translation. */
const char *dcp_text_translation(const char *settings_file, const char *image_dir, const char *app0, uint64_t *length,
                                 DcpFilePatch **patches, size_t *count, char *message, size_t message_size,
                                 int glyph_table, int *glyphs_composed);

/* The saved custom character looks of the build's title: DRACRO.CPK byte ranges that add one atlas per customized
 * character, and the instances the appearance hooks name them by. `online` also reserves the textures other players'
 * looks are built into (dcp_remote_appearance_start). The archive's file name, or NULL when no look applies.
 * `message` lists what was applied or skipped. With a nonzero `base_length`, the archive is built on the overlay already
 * registered for it (its length and patches): `length` is the final length and `patches` only the new ones, to be added
 * to that overlay (runtime_file_overlay_extend). */
const char *dcp_custom_appearance(const char *image_dir, const char *app0, const char *user_dir, int online,
                                  uint64_t base_length, const DcpFilePatch *base_patches, size_t base_count, uint64_t *length,
                                  DcpFilePatch **patches, size_t *count, const AppearanceInstance **instances,
                                  size_t *instance_count, char *message, size_t message_size);

/* Persisted per-character stat overrides for the build's title; returns the count of active entries. */
size_t dcp_character_overrides(const char *image_dir, const char *user_dir, const CharacterOverrideEntry **entries,
                               char *message, size_t message_size);

/* Swaps the bytes the guest reads for one patch of an overlaid file (runtime_file_overlay_replace). */
typedef int (*DcpOverlayReplace)(const char *guest, uint64_t offset, uint64_t size, const void *data);
/* Once the overlay of an online dcp_custom_appearance is registered: other players' looks are built from then on. 1 when
 * started. */
int dcp_remote_appearance_start(DcpOverlayReplace replace);
/* For the appearance hooks and the online session (appearance_hooks.h, appearance_session.h). */
const AppearanceInstance *dcp_remote_appearance_of(int slot, int klass, int color);
const AppearanceInstance *dcp_remote_appearance_serial(uint16_t serial);
/* The atlas a party seat wears, for character_highlight_set_look_resolver. */
uint32_t dcp_highlight_look(int slot, uint64_t record, int klass, int color, int owner);
const AppearanceRemoteHolds *dcp_remote_appearance_holds(void);
void dcp_remote_appearance_set(int slot, const uint8_t *recipe, size_t size);
void dcp_remote_appearance_clear(int slot);

/* After dcp_text_translation: the second archive to overlay when the build's stage files are not in the slot's archive;
 * NULL when there is none. */
const char *dcp_text_stage_overlay(uint64_t *length, DcpFilePatch **patches, size_t *count);

/* After dcp_text_translation: a DefaultBone record as the translated archive serves it; NULL without one. */
const char *dcp_text_default_bone(unsigned record);

/* The same record as the slot's own sheet holds it, for the stored messages that are its defaults. */
const char *dcp_text_native_default_bone(unsigned record);

typedef struct {
    uint32_t code, base;
    const unsigned char *alpha, *base_alpha; /* cell_pixels square */
} DcpComposedGlyph;
/* After dcp_text_translation: the accented letters drawn into the font atlas, as it holds them; NULL when none were. */
const DcpComposedGlyph *dcp_text_composed_glyphs(size_t *count, int *cell_pixels);

/* The character latin_glyphs_locate needs when the saved language shows letters this build's font lacks; 0 otherwise. */
unsigned dcp_text_font_probe(const char *settings_file, const char *image_dir, const char *app0);

/* Where the saved language's Russian letters go in this build's main font (CyrillicCells), with the character
 * font_glyph_pages needs in probe; CYRILLIC_CELLS_NONE for every other language. */
int dcp_text_cyrillic_cells(const char *settings_file, const char *image_dir, const char *app0, unsigned *probe);
/* After dcp_text_translation: the glyph table metrics of the Russian letters drawn into the font; NULL when none were. */
const CyrillicMetrics *dcp_text_cyrillic_metrics(size_t *count);

/* The character font_glyph_pages needs when the saved language is the port's Korean on a build whose font takes the
 * Hangul syllables, and those syllables; 0 otherwise. */
unsigned dcp_text_hangul_probe(const char *settings_file, const char *image_dir, const char *app0,
                               const HangulGlyph **glyphs, size_t *count);
/* After dcp_text_translation: the Hangul syllables drawn into the font, as their glyph table entries; NULL when none were. */
const HangulGlyph *dcp_text_hangul_glyphs(size_t *count);

/* Tells the launcher's text the saved language, before the game starts. */
void dcp_activate_text_language(const char *settings_file, const char *image_dir, const char *app0);

/* The cheats the settings file turns on, one bit per cheat (dcp_cheats.h); 0 when the file or the keys are missing. */
unsigned dcp_saved_cheats(const char *settings_file);

/* The Experience Multiplier the settings file sets (1 = Off, 2, 5 or 10); Off when the file or the value is missing or not
 * one of those. */
int dcp_saved_experience_multiplier(const char *settings_file);
int dcp_saved_damage_taken(const char *settings_file);
int dcp_saved_damage_multiplier(const char *settings_file);

/* The Movement Speed the settings file sets (1 = Off, 2 or 4); Off when the file or the value is missing, invalid or the
 * old 2x setting is off. The old boolean setting is read only when the newer setting is absent. */
int dcp_saved_movement_speed(const char *settings_file);

/* The Voice Language the settings file asks for (DcpVoiceLanguage, dcp_voice.h): voice_language when valid, otherwise
 * Japanese for a true legacy dcp_japanese_npc_voices, otherwise Game Default. */
int dcp_voice_language(const char *settings_file);

/* 1 when the settings file asks for True Ultrawide (true_ultrawide; 0 by default, and for a missing or unknown value). */
int dcp_true_ultrawide(const char *settings_file);

/* 1 when the settings file asks for True Aspect Ratio (true_aspect_ratio). Without a saved choice it is 1 only while
 * Aspect Ratio is Automatic; an unknown value is 0. */
int dcp_true_aspect_ratio(const char *settings_file);

/* Advanced Camera's camera_mode and camera_zoom (advanced_camera_settings.h); Original and Dynamic when missing or
 * unknown. */
int dcp_camera_mode(const char *settings_file);
int dcp_camera_zoom(const char *settings_file);

/* 1 when the settings file skips the startup logos and the opening (skip_intro; 0 by default). */
int dcp_skip_intro(const char *settings_file);

/* 1 when the settings file asks for PS Vita Direct Touch (touchscreen_mode = ps_vita_direct_touch); 0 for PS4 Touchpad, the
 * default, and for a missing, empty or unknown value. */
int dcp_touchscreen_direct_touch(const char *settings_file);

/* 1 when the settings file asks for Circle to confirm in the menus (japanese_menu_buttons; 0 by default). */
int dcp_japanese_menu_buttons(const char *settings_file);

/* 1 when the settings file lets the controllers vibrate (controller_rumble; 1 by default and for an invalid value). */
int dcp_controller_rumble(const char *settings_file);
/* 1 when the settings file turns Nintendo Controls on (nintendo_controls; 0 by default). The earlier nintendo_controls_p1 to _p4 keys turn it on when any is On and nintendo_controls is absent. */
int dcp_nintendo_controls(const char *settings_file);

/* 1 when the settings file shows every Gallery picture (unlock_gallery; 0 by default). */
int dcp_unlock_gallery(const char *settings_file);

/* 1 when the settings file adds Boss Battle to the Inn menu (enable_boss_battle; 0 by default). */
int dcp_enable_boss_battle(const char *settings_file);

/* 1 when AI companions cook at the camp (ai_companion_cooking; 0 by default). */
int dcp_ai_companion_cooking(const char *settings_file);

/* 1 when the camp countdown holds its value (stop_cooking_timer; 0 by default). */
int dcp_stop_cooking_timer(const char *settings_file);

/* 1 when the player shares Boss Battle results with the community server (share_boss_battle_statistics; 0 by default). */
int dcp_share_boss_battle_statistics(const char *settings_file);

/* 1 when the player shares anonymous Android device diagnostics (share_device_diagnostics; 0 by default). */
int dcp_share_device_diagnostics(const char *settings_file);

/* 1 when the player confirmed the current Leaderboards notice and Leaderboard Participation is on; Online play is not
 * checked. */
int dcp_leaderboards_publish(const char *settings_file);

/* The endgame unlocks the settings file turns on (endgame_unlocks.h bits: unlock_labyrinth, unlock_ultimate_tower; none
 * by default). */
unsigned dcp_endgame_unlocks(const char *settings_file);

/* 1 when this player may host Early Story Online (early_story_online; 0 by default; DCP_EARLY_STORY_ONLINE overrides); Online play is not checked. */
int dcp_early_story_online(const char *settings_file);

/* Where that value comes from: "environment", "persisted" (the file sets it) or "default". */
const char *dcp_early_story_online_source(const char *settings_file);

/* The Skip Offers the settings file turns on (skip_offers.h bits; none by default). */
unsigned dcp_skip_offers(const char *settings_file);

/* 1 when the settings file keeps the logs of normal sessions (detailed_logging; 1 by default). */
int dcp_detailed_logging(const char *settings_file);

/* What the loader decided for this run: the parts of the "Settings:" log lines the settings file alone does not say. */
typedef struct DcpRunSettings {
    const char *game_build;        /* label; NULL for an unknown build */
    int online_play;               /* effective Online Play (DCP_ONLINE applied): cheats are locked */
    int render_width, render_height;
    const char *render_resolution; /* dcp_resolutions key */
    const char *aspect_ratio;      /* dcp_aspect_ratios name */
    int true_ultrawide_effective;
    unsigned skip_offers;          /* the skip_offers.h bits applied */
    int skip_intro;                /* the startup logos and opening skip was applied */
    int japanese_menu_buttons;     /* the Circle-confirms layout is in effect */
    int unlock_gallery;            /* the Gallery shows every picture */
    unsigned endgame_unlocks;      /* the endgame_unlocks.h bits installed */
    int true_aspect_effective;
} DcpRunSettings;

/* Prints the startup state support needs as "Settings:" lines: port version, platform, online protocol, game build,
 * Online Play and the display, gameplay and skip settings in effect. Never the Online name, Friend Code or account.
 * `run` may be NULL: the settings file's values then. */
void dcp_log_settings_summary(const char *settings_file, const char *image_dir, const char *app0,
                              const DcpRunSettings *run);

/* Starts the game process dcp_launcher_run created suspended. Call it once nothing writes to the log any more; 1 when
 * it runs. A process that could not be started is ended. */
int dcp_resume_game_process(void);

/* A DcpGraphicsCheck: 1 when Vulkan can run the renderer. Otherwise logs why and returns 0. It asks again on every call
 * until it succeeds, so a driver installed meanwhile is found. */
int dcp_check_vulkan(char *cause, size_t cause_size, char *advice, size_t advice_size);

/* dcp_check_vulkan as far as the renderer saved in settings_file needs Vulkan: OpenGL does not, and Auto can do without. */
int dcp_check_renderer(const char *settings_file, char *cause, size_t cause_size, char *advice, size_t advice_size);

/* Builds boot.bin, content.bin and image.json in `out` from the prepared game folder `app0` (UTF-8 paths). 0 on
 * success; otherwise 1 and the reason in `error`. */
int dcp_build_boot_image(const char *app0, const char *out, char *error, size_t error_size);

/* Only the Character Highlight table of that folder, for an image an older version built. 1 when it was written. */
int dcp_build_atlas_signatures(const char *app0, const char *image_dir, char *error, size_t error_size);

typedef struct {
    const char *label;
    int cheats;                  /* the native cheat hooks are validated for this build */
    int voice_language;          /* the Voice Language sites are located and verified for this build */
    int true_ultrawide;          /* dcp_pass_ortho_sites are verified for this build */
    const DcpResolutionSite *resolution_sites;
    size_t resolution_site_count;
    int resolution_by_signature; /* the render size sites are found by signature in the loaded image */
    int features_by_signature;   /* the cheat and True Ultrawide sites are found by signature, not by table */
    int exit_game;               /* the title menu's Exit Game row is installed from signature-located sites */
    int unlock_gallery;          /* the Gallery list builder is validated for this build */
    const char *title_id;
    const char *version;         /* the build's profile version: with title_id, the build key of the loader's patches */
} DcpGameBuild;

/* The supported game build a boot image folder was built from (its image.json); 0 when it is not one. */
int dcp_game_build(const char *image_dir, DcpGameBuild *build);

/* The only way the loader reaches the structural locators (feature_sites.h): resolves the wanted features for a supported
 * build whose profile sets features_by_signature. For any other build, or none, nothing resolves, whatever the image
 * holds, and every failure says so. Returns 1 when something was asked for and resolved. */
int dcp_resolve_features(const DcpGameBuild *build, const DcpImageView *image, int cheats, int ultrawide,
                         DcpFeatureSites *out);

/* The same gate for Voice Language: every supported build with voice_language set, tables or not. `failure` says why
 * nothing resolved. Returns 1 when resolved. */
int dcp_resolve_voice_language(const DcpGameBuild *build, const DcpImageView *image, DcpVoiceSites *out, char *failure,
                               size_t failure_size);

/* The same gate for the online party snapshot, which every supported build uses, tables or not: the player-tick site and
 * the four displacements it observes. `failure` says why nothing resolved. Returns 1 when resolved. */
int dcp_resolve_party(const DcpGameBuild *build, const DcpImageView *image, DcpPartySites *out, char *failure,
                      size_t failure_size);

/* The same gate for Advanced Camera's fairy pointer draw: every supported build, found by its signature. `failure` says
 * why nothing resolved. Returns 1 when resolved. */
int dcp_resolve_camera_pointer(const DcpGameBuild *build, const DcpImageView *image, uint32_t *site, char *failure,
                               size_t failure_size);

/* The same gate for the title menu's Exit Game row: every supported build with exit_game set, tables or not. `failure`
 * says why nothing resolved. Returns 1 when resolved. */
int dcp_resolve_exit_game(const DcpGameBuild *build, const DcpImageView *image, DcpExitGameSites *out, char *failure,
                          size_t failure_size);

/* The same gate for Early Story Online: every supported build, tables or not. `failure` says why nothing resolved.
 * Returns 1 when resolved. */
int dcp_resolve_early_story(const DcpGameBuild *build, const DcpImageView *image, DcpEarlyStorySites *out, char *failure,
                            size_t failure_size);

/* The voice categories (DCP_VOICE_CATEGORY_BIT) whose banks in `language` the game folder holds
 * (voice_language_resources.h). */
unsigned dcp_voice_language_resources(const char *app0, int language);

typedef enum {
    DCP_LAUNCHER_PLAY = 0,
    DCP_LAUNCHER_QUIT = 1,
    DCP_LAUNCHER_BLOCKED = 2,
    DCP_LAUNCHER_GAME_STARTED = 3 /* game_process: the game process exists, suspended; this process ends */
} DcpLauncherResult;

/* Shows the launcher when its rules say so (game files not ready, "Show this launcher" on, or Shift held) and returns
 * once the player pressed Play or quit. Returns DCP_LAUNCHER_PLAY at once when it is not shown. A launcher that cannot open
 * any renderer says so in a message box of the system and returns DCP_LAUNCHER_BLOCKED: the game is not started.
 * While check_graphics fails, Play is refused: the launcher says why and stays open. A launcher that is not shown
 * explains in a window of its own and returns DCP_LAUNCHER_BLOCKED.
 * With game_process and Allow overlay programs on, Play creates the game process instead and returns
 * DCP_LAUNCHER_GAME_STARTED; when it cannot be created, the launcher stays open with the reason (or explains in a window
 * of its own). */
DcpLauncherResult dcp_launcher_run(const DcpLauncherConfig *config);

#ifdef __cplusplus
}
#endif

#endif
