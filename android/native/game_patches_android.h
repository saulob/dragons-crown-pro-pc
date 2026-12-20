/* SPDX-License-Identifier: GPL-2.0-or-later
 * The desktop loader's game patches and hooks on Android: the shared installers (src/), in the desktop order, on the
 * sites the shared locators (launcher/feature_sites.cpp) verify. Every desktop installer is listed in the feature
 * table, so one that Android does not run is a stated limitation rather than a silent omission. */
#ifndef DCP_ANDROID_GAME_PATCHES_H
#define DCP_ANDROID_GAME_PATCHES_H

#include <stddef.h>
#include <stdint.h>

#include "boot_tables.h"
#include "game_settings_android.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DCP_ANDROID_FEATURE_SHARED,       /* the desktop installer runs on Android */
    DCP_ANDROID_FEATURE_NOT_PORTED,   /* a desktop feature Android lacks: reported as missing at every boot */
    DCP_ANDROID_FEATURE_DESKTOP_ONLY, /* a desktop host concern with an Android counterpart or no use there */
} DcpAndroidFeatureStatus;

typedef struct {
    const char *installer; /* the desktop loader's call (src/loader.c) */
    const char *feature;
    DcpAndroidFeatureStatus status;
    const char *reason; /* empty for shared installers */
} DcpAndroidFeature;

const DcpAndroidFeature *dcp_android_features(size_t *count);

enum {
    DCP_PATCH_CHEATS, DCP_PATCH_STARTUP_SAVE, DCP_PATCH_EXIT_GAME, DCP_PATCH_SKIP_INTRO, DCP_PATCH_GALLERY,
    DCP_PATCH_ENDGAME, DCP_PATCH_KRAKEN, DCP_PATCH_TOUCH, DCP_PATCH_NATIVE_FRAMES, DCP_PATCH_CAMERA_WORLD,
    DCP_PATCH_CAMERA_POINTER, DCP_PATCH_AI_COOKING, DCP_PATCH_BOSS_BATTLE, DCP_PATCH_ULTRAWIDE_SLOTS,
    DCP_PATCH_SYSTEM_TYPE, DCP_PATCH_PARTY, DCP_PATCH_EARLY_STORY, DCP_PATCH_COMBAT, DCP_PATCH_COMMS,
    DCP_PATCH_PARTY_PASS_GUARD, DCP_PATCH_MESSAGES, DCP_PATCH_VOICE, DCP_PATCH_APPEARANCE,
    DCP_PATCH_CHARACTER_OVERRIDE, DCP_PATCH_COOKING_TIMER, DCP_PATCH_REGIONS
};

typedef struct {
    int known_build;
    char build_key[64]; /* TITLEID-version, as the desktop loader keys its per-build records */
    char build_label[96];
    int build_cheats, build_exit_game, build_unlock_gallery, build_true_ultrawide, build_voice_language,
        features_by_signature;
    int voice_language; /* DCP_VOICE_* (dcp_voice.h) */
    DcpAndroidGameSettings settings;
    /* Render resolution and aspect ratio (dcp_render_target), applied when the build has the render size sites;
     * otherwise native 1920x1080 at 16:9 as the desktop launcher restricts such builds. */
    int render_width, render_height, render_pro_memory, render_resolution, aspect_ratio;
    int surface_missing; /* Automatic already waited for the game's surface in vain */
    size_t region_offset[DCP_PATCH_REGIONS], region_bytes[DCP_PATCH_REGIONS];
    size_t stub_bytes;     /* hook stub area the image mapping must reserve after the image */
    uint32_t gpu_features; /* DCP_GPU_FEATURE_* known before the video core starts */
    /* As the desktop loader: Online Play on (online_play) and going online for this build (online_active). */
    int online_play, online_active;
    char settings_file[4300], user_dir[4200];
} DcpAndroidPatchPlan;

/* Identifies the build, reads the settings and configures online play (runtime_online_configure) as the desktop
 * loader does before the imports are bound; never touches the image. A non-zero *cancelled ends its wait for the screen. */
void dcp_android_patches_plan(const char *image_dir, const char *app0, const char *settings_file, const char *user_dir,
                              const volatile int *cancelled, DcpAndroidPatchPlan *plan);
/* The desktop loader's runtime_online_check_imports over the boot tables, before binding: an online import the game
 * binds that does not resolve keeps online play off. */
void dcp_android_check_online_imports(const BootTables *tables);

typedef struct {
    unsigned applied, unavailable;
    char applied_list[640];     /* what was installed */
    char unavailable_list[640]; /* what was wanted or verified for this build but not installed, with why */
    char missing_list[640];     /* desktop features Android does not port (DCP_ANDROID_FEATURE_NOT_PORTED) */
} DcpAndroidPatchResult;

/* Installs every patch and hook the plan allows into the writable image, before its segments are protected.
 * `stubs` is the plan's stub_bytes right after the image. */
void dcp_android_patches_install(const DcpAndroidPatchPlan *plan, const char *app0, const char *image_dir, uint8_t *image,
                                 uint64_t size, uint64_t entry, const BootSegment *segments, uint64_t segment_count,
                                 uint8_t *stubs, DcpAndroidPatchResult *out);

#ifdef __cplusplus
}
#endif
#endif
