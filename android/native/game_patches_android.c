/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "game_patches_android.h"

#include "ai_cooking.h"
#include "cooking_timer.h"
#include "boss_battle.h"
#include "boss_battle_telemetry.h"
#include "dcp_launcher.h"
#include "dcpgpu.h"
#include "endgame_unlocks.h"
#include "exit_game_hook.h"
#include "feature_sites.h"
#include "gallery_unlock.h"
#include "game_import.h"
#include "guest_hook.h"
#include "item_attack_cap.h"
#include "kraken_fix.h"
#include "menu_buttons.h"
#include "native_frames.h"
#include "runtime.h"
#include "runtime_cheats.h"
#include "skip_intro.h"
#include "skip_offers.h"
#include "startup_save_hook.h"
#include "touch_absolute.h"
#ifdef DCP_ANDROID_GPU
#include "advanced_camera.h"
#include "appearance_hooks.h"
#include "appearance_session.h"
#include "boss_battle_online.h"
#include "boss_battle_text.h"
#include "character_highlight.h"
#include "combat_hooks.h"
#include "comms_bridge.h"
#include "comms_session.h"
#include "comms_text.h"
#include "cyrillic_glyphs.h"
#include "default_message_hook.h"
#include "hangul_glyphs.h"
#include "hp_override_hooks.h"
#include "latin_glyphs.h"
#include "early_story_online.h"
#include "early_story_session.h"
#include "party_hook.h"
#include "party_pass_guard.h"
#include "game_surface.h"
#include "pass_points.h"
#include "runtime_integrity.h"
#include "runtime_online.h"
#include "system_type_hook.h"
#include "ultrawide_hooks.h"
#include "voice_hooks.h"
#endif

#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define SHARED(installer, feature) {installer, feature, DCP_ANDROID_FEATURE_SHARED, ""}
#define NOT_PORTED(installer, feature, reason) {installer, feature, DCP_ANDROID_FEATURE_NOT_PORTED, reason}
#define DESKTOP_ONLY(installer, feature, reason) {installer, feature, DCP_ANDROID_FEATURE_DESKTOP_ONLY, reason}

static const DcpAndroidFeature kFeatures[] = {
    SHARED("runtime_cheat_hooks_install", "Cheats"),
    SHARED("runtime_cheat_hooks_install_located", "Cheats"),
    SHARED("startup_save_hook_install", "Startup save"),
    SHARED("skip_intro_install", "Skip Intro"),
    SHARED("gallery_unlock_install", "Unlock Gallery"),
    SHARED("item_attack_cap_install", "Item attack cap fix"),
    SHARED("menu_buttons_install", "Japanese Menu Buttons"),
    SHARED("skip_offers_install", "Story and Tutorial skip offers"),
    SHARED("exit_game_hook_install_located", "Exit Game"),
    SHARED("endgame_unlocks_install", "Unlock Labyrinth and Ultimate Tower"),
    SHARED("kraken_fix_install", "Kraken fix"),
    SHARED("touch_absolute_install", "Direct Touch"),
    SHARED("native_frames_install", "Native frames above 60 FPS"),
    SHARED("install_advanced_camera", "Advanced Camera"),
    SHARED("ai_cooking_install", "AI Companion Cooking"),
    SHARED("cooking_timer_install", "Stop Cooking Timer"),
    SHARED("boss_battle_install", "Boss Battle"),
    SHARED("combat_hook_install", "Combat Statistics"),
    SHARED("combat_statistics_service_start", "Combat Statistics service"),
    SHARED("boss_battle_telemetry_service_start", "Boss Battle statistics"),
    SHARED("system_type_hook_install", "Online Play platform report"),
    SHARED("party_hook_install_located", "Online Play party"),
    SHARED("early_story_online_install", "Early Story Online"),
    SHARED("comms_bridge_install", "Comms Wheel"),
    SHARED("party_pass_guard_install", "Online party pass guard"),
    SHARED("dcp_apply_resolution", "Render resolution and aspect ratio"),
    SHARED("install_true_ultrawide", "True Ultrawide"),
    SHARED("install_true_aspect", "True Aspect Ratio"),
    SHARED("install_text_translation", "Menu & Subtitles translations"),
    SHARED("voice_hooks_install", "Voice Language"),
    SHARED("install_custom_appearance", "Character editor appearances"),
    SHARED("install_character_overrides", "Character editor overrides"),
    DESKTOP_ONLY("lzcnt_compat_install", "LZCNT rewrite", "for x86 hosts without LZCNT; FEX provides LZCNT"),
    DESKTOP_ONLY("lzcnt_compat_apply", "LZCNT rewrite", "for x86 hosts without LZCNT; FEX provides LZCNT"),
    DESKTOP_ONLY("dcp_crash_dump_install", "Crash dumps", "Windows minidumps; Android records guest faults in its log"),
    DESKTOP_ONLY("runtime_log_install_cleanup", "Log rotation", "desktop log files; Android writes dcp_android_log"),
    DESKTOP_ONLY("discord_presence_start", "Discord presence", "no Discord client on Android"),
};

const DcpAndroidFeature *dcp_android_features(size_t *count) {
    if (count) *count = sizeof(kFeatures) / sizeof(*kFeatures);
    return kFeatures;
}

static size_t align16(size_t n) { return (n + 15) & ~(size_t)15; }

/* Automatic: the shape closest to the game's surface, 16:9 when the surface never arrives. */
static int screen_aspect(void) {
    int width = 0, height = 0;
    if (dcp_game_surface_wait(10000, NULL)) dcp_game_surface_size(&width, &height);
    return dcp_aspect_resolve(DCP_ASPECT_AUTO_KEY, width, height);
}

void dcp_android_patches_plan(const char *image_dir, const char *app0, const char *settings_file, const char *user_dir,
                              DcpAndroidPatchPlan *plan) {
    memset(plan, 0, sizeof(*plan));
    snprintf(plan->settings_file, sizeof(plan->settings_file), "%s", settings_file ? settings_file : "");
    snprintf(plan->user_dir, sizeof(plan->user_dir), "%s", user_dir ? user_dir : "");
    dcp_android_game_settings_read(settings_file, &plan->settings);
    DcpGameBuild build;
    plan->known_build = image_dir && dcp_game_build(image_dir, &build);
    if (plan->known_build) {
        snprintf(plan->build_key, sizeof(plan->build_key), "%s-%s", build.title_id, build.version);
        snprintf(plan->build_label, sizeof(plan->build_label), "%s", build.label ? build.label : plan->build_key);
        plan->build_cheats = build.cheats;
        plan->build_exit_game = build.exit_game;
        plan->build_unlock_gallery = build.unlock_gallery;
        plan->build_true_ultrawide = build.true_ultrawide;
        plan->build_voice_language = build.voice_language;
        plan->features_by_signature = build.features_by_signature;
        if (build.unlock_gallery) plan->gpu_features |= DCP_GPU_FEATURE_UNLOCK_GALLERY;
        if (build.true_ultrawide) plan->gpu_features |= DCP_GPU_FEATURE_TRUE_ULTRAWIDE;
        if (boss_battle_build_listed(plan->build_key) || boss_battle_build_searched(plan->build_key))
            plan->gpu_features |= DCP_GPU_FEATURE_BOSS_BATTLE;
        if (build.resolution_site_count || build.resolution_by_signature) {
            plan->gpu_features |= DCP_GPU_FEATURE_RENDER_RESOLUTION;
            plan->render_resolution = plan->settings.render_resolution;
            plan->aspect_ratio = plan->settings.aspect_auto ? screen_aspect() : plan->settings.aspect_ratio;
        }
    }
    const DcpResolution target =
        dcp_render_target(&dcp_resolutions[plan->render_resolution], &dcp_aspect_ratios[plan->aspect_ratio]);
    plan->render_width = target.width;
    plan->render_height = target.height;
    plan->render_pro_memory = target.pro_memory;
    const DcpAndroidGameSettings *s = &plan->settings;
    const int known = plan->known_build;
    size_t *bytes = plan->region_bytes;
    bytes[DCP_PATCH_CHEATS] = known && runtime_cheats_hooks_wanted(plan->build_cheats) ? runtime_cheat_hooks_stub_bytes() : 0;
    bytes[DCP_PATCH_STARTUP_SAVE] = known ? startup_save_hook_stub_bytes() : 0;
    bytes[DCP_PATCH_EXIT_GAME] = known && plan->build_exit_game ? exit_game_hook_stub_bytes() : 0;
    bytes[DCP_PATCH_SKIP_INTRO] = known && skip_intro_wanted(s->skip_intro) ? skip_intro_stub_bytes() : 0;
    bytes[DCP_PATCH_GALLERY] =
        known && plan->build_unlock_gallery && gallery_unlock_wanted(s->unlock_gallery) ? gallery_unlock_stub_bytes() : 0;
    bytes[DCP_PATCH_ENDGAME] = known && endgame_unlocks_wanted(s->endgame) ? endgame_unlocks_stub_bytes() : 0;
    bytes[DCP_PATCH_KRAKEN] = known ? kraken_fix_stub_bytes() : 0;
    bytes[DCP_PATCH_TOUCH] = touch_absolute_stub_bytes();
    bytes[DCP_PATCH_NATIVE_FRAMES] = known ? native_frames_stub_bytes() : 0;
#ifdef DCP_ANDROID_GPU
    bytes[DCP_PATCH_CAMERA_WORLD] = known && plan->build_true_ultrawide ? ultrawide_hooks_stub_bytes() : 0;
    bytes[DCP_PATCH_CAMERA_POINTER] =
        known && plan->build_true_ultrawide ? advanced_camera_pointer_stub_bytes() + pass_points_stub_bytes() : 0;
    bytes[DCP_PATCH_ULTRAWIDE_SLOTS] = known && plan->build_true_ultrawide && s->true_ultrawide &&
                                               dcp_true_ultrawide_applies(&dcp_aspect_ratios[plan->aspect_ratio])
                                           ? DCP_PASS_ORTHO_SITE_COUNT * sizeof(float)
                                           : 0;
#endif
    bytes[DCP_PATCH_AI_COOKING] = known ? ai_cooking_stub_bytes(plan->build_key) : 0;
    bytes[DCP_PATCH_COOKING_TIMER] = known ? cooking_timer_stub_bytes(plan->build_key) : 0;
    bytes[DCP_PATCH_BOSS_BATTLE] = known ? boss_battle_stub_bytes() : 0;
#ifdef DCP_ANDROID_GPU
    /* The desktop loader's order: online settings before the imports are bound and the stub area is sized. */
    runtime_online_configure(settings_file, user_dir, known ? plan->build_key : NULL);
    comms_session_register();
    plan->online_active = known && runtime_online_active();
    plan->online_play = runtime_online_play_enabled() || runtime_online_active();
    const int online = plan->online_active;
    bytes[DCP_PATCH_SYSTEM_TYPE] = online ? system_type_hook_stub_bytes() : 0;
    bytes[DCP_PATCH_PARTY] = online && !runtime_cheats_hooks_wanted(1) ? party_hook_stub_bytes() : 0;
    bytes[DCP_PATCH_EARLY_STORY] = online ? early_story_online_stub_bytes() : 0;
    bytes[DCP_PATCH_COMBAT] = known ? combat_hook_stub_bytes() : 0;
    bytes[DCP_PATCH_COMMS] = online ? comms_bridge_stub_bytes() : 0;
    bytes[DCP_PATCH_PARTY_PASS_GUARD] = online ? party_pass_guard_stub_bytes() : 0;
    bytes[DCP_PATCH_MESSAGES] = default_message_stub_bytes();
    bytes[DCP_PATCH_APPEARANCE] = known ? appearance_hooks_stub_bytes() : 0;
    bytes[DCP_PATCH_CHARACTER_OVERRIDE] = known ? character_override_hooks_stub_bytes() : 0;
    plan->voice_language = dcp_voice_language(settings_file);
    bytes[DCP_PATCH_VOICE] = known && plan->build_voice_language && plan->voice_language != DCP_VOICE_DEFAULT
                                 ? voice_hooks_stub_bytes()
                                 : 0;
    if (known && plan->build_voice_language && app0 &&
        (dcp_voice_language_resources(app0, DCP_VOICE_ENGLISH) || dcp_voice_language_resources(app0, DCP_VOICE_JAPANESE)))
        plan->gpu_features |= DCP_GPU_FEATURE_VOICE_LANGUAGE;
#else
    (void)app0;
    (void)user_dir;
#endif
    size_t used = 0;
    for (int i = 0; i < DCP_PATCH_REGIONS; ++i) {
        plan->region_offset[i] = used;
        used += align16(bytes[i]);
    }
    plan->stub_bytes = used;
}

static void append(char *list, size_t size, const char *format, ...) {
    const size_t used = strlen(list);
    if (used + 3 >= size) return;
    if (used) {
        list[used] = ',';
        list[used + 1] = ' ';
        list[used + 2] = 0;
    }
    va_list args;
    va_start(args, format);
    vsnprintf(list + strlen(list), size - strlen(list), format, args);
    va_end(args);
}

static void applied(DcpAndroidPatchResult *out, const char *what) {
    ++out->applied;
    append(out->applied_list, sizeof(out->applied_list), "%s", what);
}

static void unavailable(DcpAndroidPatchResult *out, const char *what, const char *why) {
    ++out->unavailable;
    append(out->unavailable_list, sizeof(out->unavailable_list), "%s (%s)", what, why);
}

/* The desktop loader's render size step (src/loader.c): the build's table, or its signatures in the loaded image. */
static void apply_resolution(const DcpAndroidPatchPlan *plan, const DcpAspectRatio *aspect, const DcpGameBuild *build,
                             uint8_t *image, uint64_t size, DcpAndroidPatchResult *out) {
    const DcpResolutionSite *sites = build->resolution_sites;
    size_t count = build->resolution_site_count;
    DcpResolutionSite found[DCP_RENDER_SIZE_SIGNATURE_COUNT];
    if (!count && build->resolution_by_signature) {
        DcpResolutionSignatureResult results[DCP_RENDER_SIZE_SIGNATURE_COUNT];
        if (!dcp_find_resolution_sites(image, size, dcp_render_size_signatures, DCP_RENDER_SIZE_SIGNATURE_COUNT, found,
                                       results)) {
            unavailable(out, "Render resolution and aspect ratio", "render size sites do not match");
            return;
        }
        sites = found;
        count = DCP_RENDER_SIZE_SIGNATURE_COUNT;
    }
    const DcpResolution target = dcp_render_target(&dcp_resolutions[plan->render_resolution], aspect);
    char error[320] = "";
    if (!count || !dcp_apply_resolution(image, size, sites, count, &target, error, sizeof(error))) {
        unavailable(out, "Render resolution and aspect ratio", count ? error : "no render size sites for this build");
        return;
    }
    applied(out, "Render resolution and aspect ratio");
    printf("DCP: render resolution %dx%d (%s), aspect ratio %s%s\n", target.width, target.height, target.key,
           aspect->name, target.pro_memory ? ", PS4 Pro memory path" : "");
}

#ifdef DCP_ANDROID_GPU
/* The desktop loader's True Ultrawide step (src/loader.c): Hor+ for aspect ratios wider than 16:9, the pass projection
 * loads pointed at a slot block past the image. */
static int install_true_ultrawide(const DcpAndroidPatchPlan *plan, const DcpGameBuild *build, const DcpFeatureSites *located,
                                  uint8_t *image, uint64_t size, uint64_t entry, uint8_t *stubs,
                                  DcpAndroidPatchResult *out) {
    const DcpAspectRatio *aspect = &dcp_aspect_ratios[plan->aspect_ratio];
    const DcpResolution target = {dcp_resolutions[plan->render_resolution].key, NULL, plan->render_width,
                                  plan->render_height, plan->render_pro_memory};
    const double scale = dcp_true_ultrawide_scale(aspect, &target);
    uint8_t *const world = stubs + plan->region_offset[DCP_PATCH_CAMERA_WORLD];
    const size_t world_bytes = plan->region_bytes[DCP_PATCH_CAMERA_WORLD];
    const uint64_t slot_offset = (uint64_t)(stubs + plan->region_offset[DCP_PATCH_ULTRAWIDE_SLOTS] - image);
    char detail[720] = "", hooks[400] = "";
    int effective = 0;
    if (build->features_by_signature) {
        DcpOrthoSite loads[DCP_ORTHO_LOADS];
        for (int i = 0; i < DCP_ORTHO_LOADS; ++i) {
            loads[i].offset = located->ultrawide_sites.ortho_loads[i];
            loads[i].value = dcp_pass_ortho_sites[i].value;
        }
        char loads_error[300];
        if (!located->ultrawide) snprintf(detail, sizeof(detail), "%s", located->ultrawide_failure);
        else if (!ultrawide_hooks_install_located(image, size, entry, &located->ultrawide_sites, world, world_bytes, scale,
                                                  hooks, sizeof(hooks)))
            snprintf(detail, sizeof(detail), "hooks not installed (%s)", hooks);
        else if (!dcp_apply_true_ultrawide(image, size, slot_offset, loads, DCP_ORTHO_LOADS, scale, loads_error,
                                           sizeof(loads_error)))
            snprintf(detail, sizeof(detail), "projection loads not applied (%s)", loads_error);
        else effective = 1;
    } else if (dcp_apply_true_ultrawide(image, size, slot_offset, dcp_pass_ortho_sites, DCP_PASS_ORTHO_SITE_COUNT, scale,
                                        detail, sizeof(detail))) {
        ultrawide_hooks_install(image, size, entry, world, world_bytes, scale, hooks, sizeof(hooks));
        effective = 1;
    }
    if (effective) {
        applied(out, "True Ultrawide");
        printf("DCP: True Ultrawide on (%s, %dx%d): horizontal x%.4f, vertical unchanged; %s\n", aspect->name,
               target.width, target.height, scale, hooks[0] ? hooks : "pass projection");
    } else unavailable(out, "True Ultrawide", detail);
    return effective;
}

static int true_aspect_wanted(const DcpAndroidPatchPlan *plan) {
    return plan->settings.true_aspect_ratio && dcp_true_aspect_applies(&dcp_aspect_ratios[plan->aspect_ratio]);
}

/* The desktop loader's True Aspect Ratio steps (src/loader.c). */
static int true_aspect_possible(const DcpAndroidPatchPlan *plan, const DcpFeatureSites *located, const uint8_t *image,
                                uint64_t size, uint64_t entry) {
    if (!plan->region_bytes[DCP_PATCH_CAMERA_WORLD]) return 0;
    if (!plan->features_by_signature) return ultrawide_hooks_can_grow(image, size, entry, NULL);
    return located->ultrawide && ultrawide_hooks_can_grow(image, size, entry, &located->ultrawide_sites);
}

static void install_true_aspect(const DcpAndroidPatchPlan *plan, const DcpFeatureSites *located, uint8_t *image,
                                uint64_t size, uint64_t entry, uint8_t *stubs, DcpAndroidPatchResult *out) {
    const DcpAspectRatio *aspect = &dcp_aspect_ratios[plan->aspect_ratio];
    const DcpResolution target = dcp_render_target(&dcp_resolutions[plan->render_resolution], aspect);
    const double growth = dcp_true_aspect_growth(aspect, &target);
    uint8_t *const world = stubs + plan->region_offset[DCP_PATCH_CAMERA_WORLD];
    const size_t world_bytes = plan->region_bytes[DCP_PATCH_CAMERA_WORLD];
    char hooks[400] = "";
    ultrawide_hooks_set_growth((float)growth);
    if (plan->features_by_signature)
        ultrawide_hooks_install_located(image, size, entry, &located->ultrawide_sites, world, world_bytes, 1.0, hooks,
                                        sizeof(hooks));
    else ultrawide_hooks_install(image, size, entry, world, world_bytes, 1.0, hooks, sizeof(hooks));
    if (!ultrawide_hooks_world_ready()) {
        unavailable(out, "True Aspect Ratio", hooks);
        return;
    }
    applied(out, "True Aspect Ratio");
    printf("DCP: True Aspect Ratio on (%s, %dx%d): vertical x%.4f, horizontal unchanged; %s\n", aspect->name, target.width,
           target.height, growth, hooks[0] ? hooks : "hooks installed");
}

/* The desktop loader's Advanced Camera orchestration (install_advanced_camera in src/loader.c) with the live Options
 * menu as its settings source. */
static int install_advanced_camera(const DcpAndroidPatchPlan *plan, const DcpFeatureSites *located,
                                   const uint32_t *pointer_site, const char *pointer_failure, uint8_t *image,
                                   uint64_t size, uint64_t entry, uint8_t *stubs, DcpAndroidPatchResult *out) {
    static const UltrawideCameraBridge bridge = {advanced_camera_observe_camera, advanced_camera_settle,
                                                 advanced_camera_observe_bank,   advanced_camera_commit,
                                                 advanced_camera_presented,      advanced_camera_present_view_projection,
                                                 advanced_camera_shape,          advanced_camera_rows};
    char hooks[400] = "";
    int installed = 0;
    uint8_t *const world = stubs + plan->region_offset[DCP_PATCH_CAMERA_WORLD];
    const size_t world_bytes = plan->region_bytes[DCP_PATCH_CAMERA_WORLD];
    if (!world_bytes) {
        unavailable(out, "Advanced Camera", "not verified for this game build");
    } else if (ultrawide_hooks_world_ready()) {
        snprintf(hooks, sizeof(hooks), "sharing the aspect ratio's camera view and frame commit hooks");
        installed = 1;
    } else if (plan->features_by_signature) {
        if (!located->ultrawide) unavailable(out, "Advanced Camera", located->ultrawide_failure);
        else if (!ultrawide_hooks_install_world_located(image, size, entry, &located->ultrawide_sites, world, world_bytes,
                                                        hooks, sizeof(hooks)))
            unavailable(out, "Advanced Camera", hooks);
        else installed = 1;
    } else if (ultrawide_hooks_install_world(image, size, entry, world, world_bytes, hooks, sizeof(hooks))) {
        installed = 1;
    } else {
        unavailable(out, "Advanced Camera", hooks);
    }
    if (installed) {
        advanced_camera_reset();
        advanced_camera_set_settings_source(dcpgpu_camera_mode, dcpgpu_camera_zoom);
        const uint64_t vtable = advanced_camera_locate_controller_vtable(image, size);
        advanced_camera_set_controller_vtable(vtable ? (uint64_t)(uintptr_t)(image + vtable) : 0);
        character_highlight_set_unit_listener(advanced_camera_observe_unit);
        ultrawide_hooks_set_camera_bridge(&bridge);
        applied(out, "Advanced Camera");
        if (!pointer_site) unavailable(out, "Advanced Camera pointer draw", pointer_failure);
        else if (!advanced_camera_pointer_install(image, size, entry, *pointer_site,
                                                  stubs + plan->region_offset[DCP_PATCH_CAMERA_POINTER],
                                                  plan->region_bytes[DCP_PATCH_CAMERA_POINTER]))
            unavailable(out, "Advanced Camera pointer draw", "hook refused");
        const uint32_t points = pointer_site ? pass_points_locate(image, size, *pointer_site) : 0;
        const size_t pointer_bytes = advanced_camera_pointer_stub_bytes();
        if (!points || !pass_points_install(image, size, entry, points,
                                            stubs + plan->region_offset[DCP_PATCH_CAMERA_POINTER] + pointer_bytes,
                                            plan->region_bytes[DCP_PATCH_CAMERA_POINTER] - pointer_bytes))
            unavailable(out, "World indicators", "the point conversion was not found");
        printf("DCP: Advanced Camera available (%s): %s; camera controller %s\n", plan->build_label,
               hooks[0] ? hooks : "world hooks", vtable ? "found" : "not found, scripted cameras unseen");
    }
    dcpgpu_set_feature(DCP_GPU_FEATURE_ADVANCED_CAMERA, installed);
    return installed;
}

static void start_character_highlight(const char *app0, const char *image_dir, int known_build) {
    char table[4200];
    snprintf(table, sizeof(table), "%s/atlas-signatures.txt", image_dir);
    character_highlight_set_game_call(guest_hook_call);
    if (character_highlight_load_table(table) <= 0 && known_build) {
        char error[256];
        if (dcp_build_atlas_signatures(app0, image_dir, error, sizeof(error))) character_highlight_load_table(table);
        else printf("Character Highlight: %s\n", error);
    }
    runtime_cheats_set_player_observer(character_highlight_observe_unit);
}
#endif

#ifdef DCP_ANDROID_GPU
/* The desktop loader's cheat sinks (src/loader.c): statistics learn a cheat was used, integrity who gained. */
static void cheat_used(void) {
    boss_battle_telemetry_cheat_used();
    combat_statistics_cheat_used();
}
static void cheat_benefit(int benefit, uint64_t unit_or_owner) {
    runtime_integrity_cheat_benefit(benefit, unit_or_owner);
    combat_statistics_integrity_changed();
}

/* The desktop loader's Menu & Subtitles steps (src/loader.c): the text language, then the translated sheets over the
 * slot's archive, with the letters the build's font lacks added to its glyph table. */
static void set_text_language(const char *settings_file, const char *image_dir, const char *app0) {
    runtime_set_language(dcp_text_language(settings_file, image_dir, app0));
    early_story_hint_set_portuguese(dcp_text_language_is_portuguese_brazil(settings_file, image_dir, app0));
    char text_key[64];
    unsigned cyrillic_probe = 0;
    dcp_text_language_key(settings_file, image_dir, app0, text_key, sizeof(text_key));
    const int kana_cyrillic =
        dcp_text_cyrillic_cells(settings_file, image_dir, app0, &cyrillic_probe) == CYRILLIC_CELLS_KANA;
    boss_battle_text_set_language(text_key, kana_cyrillic);
    comms_text_set_language(text_key, kana_cyrillic);
}
static int overlay_archive(const char *archive, uint64_t length, const DcpFilePatch *patches, size_t count) {
    char guest[256];
    snprintf(guest, sizeof(guest), "/app0/%s", archive);
    RuntimeFilePatch *table = calloc(count ? count : 1, sizeof(*table));
    for (size_t i = 0; table && i < count; ++i)
        table[i] = (RuntimeFilePatch){patches[i].offset, patches[i].size, patches[i].data};
    const int overlaid = table && !runtime_file_overlay(guest, length, table, count);
    free(table);
    return overlaid;
}
static void share_composed_glyphs(void) {
    static RuntimeComposedGlyph shared[LATIN_GLYPH_COUNT];
    size_t count = 0;
    int cell = 0;
    const DcpComposedGlyph *glyphs = dcp_text_composed_glyphs(&count, &cell);
    if (!glyphs || count > LATIN_GLYPH_COUNT) return;
    for (size_t i = 0; i < count; ++i)
        shared[i] = (RuntimeComposedGlyph){glyphs[i].code, glyphs[i].base, glyphs[i].alpha, glyphs[i].base_alpha};
    runtime_font_set_composed_glyphs(shared, count, cell);
}
static int install_cyrillic_glyphs(uint8_t *image, size_t size, const uint8_t *pages, CyrillicCells cells) {
    size_t count = 0;
    const CyrillicMetrics *metrics = dcp_text_cyrillic_metrics(&count);
    return count == CYRILLIC_GLYPH_COUNT && cyrillic_glyphs_install(image, size, pages, cells, metrics);
}
static void install_text_translation(const char *settings_file, const char *image_dir, const char *app0, uint8_t *image,
                                     size_t size, uint64_t entry, uint8_t *message_stubs, size_t message_stub_bytes,
                                     DcpAndroidPatchResult *out) {
    char message[1024] = "";
    uint64_t length = 0;
    DcpFilePatch *patches = NULL;
    size_t count = 0;
    unsigned cyrillic_probe = 0;
    const CyrillicCells cyrillic = (CyrillicCells)dcp_text_cyrillic_cells(settings_file, image_dir, app0, &cyrillic_probe);
    const HangulGlyph *hangul_glyphs = NULL;
    size_t hangul_count = 0;
    const unsigned hangul = cyrillic ? 0 : dcp_text_hangul_probe(settings_file, image_dir, app0, &hangul_glyphs, &hangul_count);
    const unsigned probe = cyrillic ? cyrillic_probe : hangul ? hangul : dcp_text_font_probe(settings_file, image_dir, app0);
    const uint8_t *glyph_pages = probe ? font_glyph_pages(image, size, (uint16_t)probe) : NULL;
    const uint8_t *glyph_page = font_glyph_page(image, size, glyph_pages, 0);
    const int glyph_table = cyrillic ? cyrillic_glyphs_fit(image, size, glyph_pages, cyrillic)
                            : hangul ? hangul_glyphs_fit(image, size, glyph_pages, hangul_glyphs, hangul_count)
                                     : latin_glyphs_fit(image, size, glyph_page);
    int glyphs_composed = 0, served = 0;
    const char *archive = dcp_text_translation(settings_file, image_dir, app0, &length, &patches, &count, message,
                                               sizeof(message), glyph_table, &glyphs_composed);
    if (archive) {
        int hangul_installed = 1;
        if (glyphs_composed && hangul && !hangul_glyphs_install(image, size, glyph_pages, hangul_glyphs, hangul_count)) {
            hangul_installed = 0;
            snprintf(message, sizeof(message),
                     "Korean unavailable (the Hangul syllables could not be added to its glyph table), showing English");
        }
        if (hangul_installed) {
            if (!overlay_archive(archive, length, patches, count))
                snprintf(message, sizeof(message), "translation not installed (%s could not be overlaid)", archive);
            else {
                served = !hangul || glyphs_composed;
                if (glyphs_composed && cyrillic && !install_cyrillic_glyphs(image, size, glyph_pages, cyrillic))
                    printf("Menu & Subtitles: the Cyrillic letters could not be added to the glyph table\n");
                if (glyphs_composed && hangul) runtime_font_set_korean(1);
                if (glyphs_composed && !cyrillic && !hangul && latin_glyphs_install(image, size, glyph_page))
                    share_composed_glyphs();
                default_message_install(image, size, entry, dcp_text_default_bone, dcp_text_native_default_bone,
                                        message_stubs, message_stub_bytes);
            }
        }
    }
    if ((hangul || cyrillic) && !served) {
        boss_battle_text_set_language("english", 0);
        comms_text_set_language("english", 0);
    }
    const char *stage = dcp_text_stage_overlay(&length, &patches, &count);
    if (stage && !overlay_archive(stage, length, patches, count))
        printf("Menu & Subtitles: PT-BR visual skipped: %s could not be overlaid\n", stage);
    if (*message) printf("Menu & Subtitles: %s\n", message);
    if (served) applied(out, "Menu & Subtitles translation");
}

/* The desktop loader's character editor steps (src/loader.c): custom looks as extra atlas entries in DRACRO.CPK, built
 * on the translation's overlay, and the saved stat overrides. */
static void appearance_local_seen(int slot, const AppearanceInstance *instance) {
    static _Atomic uintptr_t drawn[4];
    if (slot < 0 || slot >= 4) return;
    const uintptr_t seen = (uintptr_t)instance + 1;
    if (atomic_exchange(&drawn[slot], seen) == seen) return;
    appearance_session_set_local(slot, instance ? instance->recipe : NULL, instance ? instance->recipe_size : 0);
}
static DcpFilePatch *registered_patches(const char *archive, uint64_t *length, size_t *count) {
    char guest[256];
    snprintf(guest, sizeof(guest), "/app0/%s", archive);
    *count = runtime_file_overlay_describe(guest, length, NULL, 0);
    if (!*length) return NULL;
    RuntimeFilePatch *view = calloc(*count ? *count : 1, sizeof(*view));
    DcpFilePatch *patches = calloc(*count ? *count : 1, sizeof(*patches));
    if (!view || !patches) {
        free(view);
        free(patches);
        *length = 0;
        *count = 0;
        return NULL;
    }
    runtime_file_overlay_describe(guest, length, view, *count);
    for (size_t i = 0; i < *count; ++i) patches[i] = (DcpFilePatch){view[i].offset, view[i].size, view[i].data};
    free(view);
    return patches;
}
static int extend_archive(const char *archive, uint64_t length, const DcpFilePatch *patches, size_t count) {
    char guest[256];
    snprintf(guest, sizeof(guest), "/app0/%s", archive);
    RuntimeFilePatch *table = calloc(count ? count : 1, sizeof(*table));
    for (size_t i = 0; table && i < count; ++i)
        table[i] = (RuntimeFilePatch){patches[i].offset, patches[i].size, patches[i].data};
    const int extended = table && !runtime_file_overlay_extend(guest, length, table, count);
    free(table);
    return extended;
}
static unsigned campaign_now(char *title, size_t title_size, char *dir, size_t dir_size) {
    return runtime_savedata_campaign(title, title_size, dir, dir_size);
}
static void install_custom_appearance(const char *image_dir, const char *app0, const char *user_dir, int online,
                                      uint8_t *image, uint64_t size, uint64_t entry, uint8_t *stubs, size_t stubs_size,
                                      DcpAndroidPatchResult *out) {
    char message[4096] = "";
    uint64_t length = 0, base_length = 0;
    DcpFilePatch *patches = NULL;
    size_t count = 0, base_count = 0, instance_count = 0;
    const AppearanceInstance *instances = NULL;
    DcpFilePatch *base = registered_patches("DRACRO.CPK", &base_length, &base_count);
    const char *archive = dcp_custom_appearance(image_dir, app0, user_dir, online, base_length, base, base_count, &length,
                                                &patches, &count, &instances, &instance_count, message, sizeof(message));
    free(base);
    if (*message) printf("Appearance runtime: %s\n", message);
    if (!archive) return;
    AppearanceSites sites;
    if (!stubs_size || !appearance_hooks_locate(image, size, &sites)) {
        unavailable(out, "Character editor appearances", "the atlas sites of this build were not found");
        return;
    }
    if (!(base_length ? extend_archive(archive, length, patches, count) : overlay_archive(archive, length, patches, count))) {
        unavailable(out, "Character editor appearances", "DRACRO.CPK could not be overlaid");
        return;
    }
    appearance_hooks_set_instances(instances, instance_count);
    appearance_hooks_set_campaign(campaign_now);
    if (!appearance_hooks_install(image, size, entry, &sites, stubs, stubs_size)) {
        appearance_hooks_set_instances(NULL, 0);
        appearance_hooks_set_campaign(NULL);
        unavailable(out, "Character editor appearances", "hooks refused");
        return;
    }
    if (online && dcp_remote_appearance_start(runtime_file_overlay_replace)) {
        appearance_hooks_set_online(dcp_remote_appearance_of, dcp_remote_appearance_serial, appearance_local_seen);
        appearance_hooks_set_remote_holds(dcp_remote_appearance_holds());
        appearance_session_enable(dcp_remote_appearance_set, dcp_remote_appearance_clear);
        printf("Appearance runtime: other players' looks enabled for Online Play\n");
    }
    printf("Appearance runtime: %zu custom character(s)\n", instance_count);
    applied(out, "Character editor appearances");
}
static void install_character_overrides(const char *build_key, const char *image_dir, const char *user_dir,
                                        uint8_t *image, uint64_t size, uint64_t entry, uint64_t player_update,
                                        uint8_t *stubs, size_t stubs_size, DcpAndroidPatchResult *out) {
    char message[1024] = "";
    const CharacterOverrideEntry *entries = NULL;
    const size_t count = dcp_character_overrides(image_dir, user_dir, &entries, message, sizeof(message));
    if (*message) printf("Character override: %s\n", message);
    if (!count || !entries) return;
    printf("Character stat overrides: loaded %zu custom character(s)\n", count);
    CharacterOverrideSites sites;
    if (!stubs_size || !player_update || !character_override_hooks_locate(image, size, &sites)) {
        unavailable(out, "Character editor overrides", "stat recalculation sites not found");
        return;
    }
    sites.player_update = player_update;
    character_override_hooks_set_entries(entries, count);
    character_override_hooks_set_campaign(campaign_now);
    if (!character_override_hooks_install(image, size, entry, &sites, stubs, stubs_size)) {
        character_override_hooks_set_entries(NULL, 0);
        character_override_hooks_set_campaign(NULL);
        unavailable(out, "Character editor overrides", "hook installation failed");
        printf("Character override unavailable for %s: hook installation failed\n", build_key ? build_key : "unknown");
        return;
    }
    applied(out, "Character editor overrides");
}

void dcp_android_check_online_imports(const BootTables *b) {
    unsigned char *game_imports = calloc(b->import_count ? (size_t)b->import_count : 1, 1);
    if (!game_imports) return;
    for (uint64_t i = 0; i < b->reloc_count; ++i) {
        if (b->relocs[i].kind != 1) continue;
        int in_module = 0;
        for (uint64_t m = 0; m < b->module_count; ++m)
            if (b->relocs[i].target >= b->modules[m].base && b->relocs[i].target - b->modules[m].base < b->modules[m].size)
                in_module = 1;
        if (!in_module && b->relocs[i].value < b->import_count) game_imports[b->relocs[i].value] = 1;
    }
    runtime_online_check_imports((const char(*)[128])b->names, game_imports, b->import_count, runtime_resolve);
    free(game_imports);
}
#endif

void dcp_android_patches_install(const DcpAndroidPatchPlan *plan, const char *app0, const char *image_dir, uint8_t *image,
                                 uint64_t size, uint64_t entry, const BootSegment *segments, uint64_t segment_count,
                                 uint8_t *stubs, DcpAndroidPatchResult *out) {
    memset(out, 0, sizeof(*out));
    for (size_t i = 0; i < sizeof(kFeatures) / sizeof(*kFeatures); ++i) {
        const DcpAndroidFeature *f = &kFeatures[i];
        if (f->status != DCP_ANDROID_FEATURE_NOT_PORTED || strstr(out->missing_list, f->feature)) continue;
        append(out->missing_list, sizeof(out->missing_list), "%s", f->feature);
    }
    const DcpAndroidGameSettings *s = &plan->settings;
    const int known = plan->known_build;
    const char *const key = known ? plan->build_key : NULL;
#define REGION(id) (stubs + plan->region_offset[id]), plan->region_bytes[id]

    DcpGameBuild build;
    memset(&build, 0, sizeof(build));
    if (known) dcp_game_build(image_dir, &build);
    DcpFeatureSites located;
    memset(&located, 0, sizeof(located));
    DcpExitGameSites exit_sites;
    char exit_failure[192] = "not a supported build";
    int exit_located = 0;
    uint32_t pointer_site = 0;
    char pointer_failure[192] = "not a supported build";
    int pointer_located = 0;
    DcpEarlyStorySites town_sites;
    char town_failure[192] = "not a supported build";
    int town_located = 0;
    DcpPartySites party_sites;
    char party_failure[192] = "not a supported build";
    int party_located = 0;
    DcpVoiceSites voice_sites;
    char voice_failure[192] = "not a supported build";
    int voice_located = 0;
    AiCookSites cooking_sites;
    const char *cooking_failure = "not a supported build";
    CookingTimerSite timer_site;
    const char *timer_failure = "not a supported build";
    {
        DcpExecRange ranges[64];
        size_t range_count = 0;
        for (uint64_t i = 0; i < segment_count && range_count < 64; ++i) {
            if (!(segments[i].flags & 1)) continue;
            ranges[range_count].begin = segments[i].address;
            ranges[range_count].end = segments[i].address + segments[i].size;
            ++range_count;
        }
        const DcpImageView view = {image, size, ranges, range_count};
        dcp_resolve_features(known ? &build : NULL, &view, runtime_cheats_hooks_wanted(1),
                             plan->region_bytes[DCP_PATCH_CAMERA_WORLD] != 0, &located);
        if (known && plan->region_bytes[DCP_PATCH_CAMERA_POINTER])
            pointer_located = dcp_resolve_camera_pointer(&build, &view, &pointer_site, pointer_failure,
                                                         sizeof(pointer_failure));
        if (known)
            exit_located = dcp_resolve_exit_game(&build, &view, &exit_sites, exit_failure, sizeof(exit_failure));
        if (known)
            town_located = dcp_resolve_early_story(&build, &view, &town_sites, town_failure, sizeof(town_failure));
        if (known) party_located = dcp_resolve_party(&build, &view, &party_sites, party_failure, sizeof(party_failure));
        if (plan->region_bytes[DCP_PATCH_VOICE])
            voice_located = dcp_resolve_voice_language(&build, &view, &voice_sites, voice_failure, sizeof(voice_failure));
        if (known) cooking_failure = ai_cooking_locate(image, size, plan->build_key, &cooking_sites);
        if (known) timer_failure = cooking_timer_locate(image, size, plan->build_key, &timer_site);
    }

    const DcpAspectRatio *aspect = &dcp_aspect_ratios[plan->aspect_ratio];
#ifdef DCP_ANDROID_GPU
    const int true_aspect = true_aspect_wanted(plan) && true_aspect_possible(plan, &located, image, size, entry);
    if (true_aspect_wanted(plan) && !true_aspect) {
        unavailable(out, "True Aspect Ratio", "its sites were not found, 16:9 is used");
        aspect = &dcp_aspect_ratios[0];
    }
#endif
    if (plan->render_resolution || aspect != &dcp_aspect_ratios[0]) apply_resolution(plan, aspect, &build, image, size, out);
#ifdef DCP_ANDROID_GPU
    if (app0) set_text_language(plan->settings_file, image_dir, app0);
#endif
    runtime_cheats_set_slot_human(runtime_cheat_seat_human);
#ifdef DCP_ANDROID_GPU
    start_character_highlight(app0, image_dir, known);
#else
    (void)app0;
#endif
#ifdef DCP_ANDROID_GPU
    runtime_cheats_set_online(runtime_online_play_enabled());
    runtime_cheats_set_use_sink(cheat_used);
    runtime_cheats_set_benefit_sink(cheat_benefit);
    runtime_integrity_recover();
    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);
    runtime_online_set_integrity_source(combat_statistics_party_integrity, runtime_online_active());
#else
    runtime_cheats_set_use_sink(boss_battle_telemetry_cheat_used);
    runtime_cheats_set_online(0);
#endif
    runtime_cheats_start(s->cheat_mask, s->experience_multiplier, s->movement_speed, s->damage_taken, s->damage_multiplier);
    runtime_cheats_log_state(known && plan->build_cheats);

    if (plan->region_bytes[DCP_PATCH_CHEATS]) {
        int ok = 0;
        if (!plan->features_by_signature) ok = runtime_cheat_hooks_install(image, size, entry, REGION(DCP_PATCH_CHEATS));
        else if (located.cheats)
            ok = runtime_cheat_hooks_install_located(image, size, entry, &located.cheat_sites, REGION(DCP_PATCH_CHEATS));
        if (ok) applied(out, "Cheats");
        else unavailable(out, "Cheats", located.cheats || !plan->features_by_signature ? "hooks refused" : located.cheat_failure);
    }
    if (known && startup_save_hook_wanted(size, entry)) {
        if (startup_save_hook_install(image, size, entry, REGION(DCP_PATCH_STARTUP_SAVE))) applied(out, "Startup save");
        else unavailable(out, "Startup save", "the verified bytes differ");
    }
    if (plan->region_bytes[DCP_PATCH_SKIP_INTRO]) {
        if (skip_intro_install(image, size, entry, key, 1, REGION(DCP_PATCH_SKIP_INTRO))) applied(out, "Skip Intro");
        else unavailable(out, "Skip Intro", "sites not verified");
    }
    if (plan->region_bytes[DCP_PATCH_GALLERY]) {
        if (gallery_unlock_install(image, size, entry, key, 1, REGION(DCP_PATCH_GALLERY))) applied(out, "Unlock Gallery");
        else unavailable(out, "Unlock Gallery", "sites not verified");
    }
    if (item_attack_cap_install(image, size, key)) applied(out, "Item attack cap fix");
    const int japanese = menu_buttons_wanted(s->japanese_menu_buttons);
    const int buttons = menu_buttons_install(image, size, key, japanese);
    if (japanese && buttons) applied(out, "Japanese Menu Buttons");
    else if (japanese) unavailable(out, "Japanese Menu Buttons", "sites not verified");
    exit_game_set_accept_east(japanese && buttons);
    const unsigned offers_wanted = skip_offers_wanted(s->skip_offers);
    const unsigned offers = skip_offers_install(image, size, key, offers_wanted);
    if (offers) applied(out, "Skip offers");
    if (offers_wanted & ~offers) unavailable(out, "Skip offers", "sites not verified");
    if (plan->region_bytes[DCP_PATCH_EXIT_GAME]) {
        exit_game_set_handler(dcp_game_boot_request_exit);
        if (!exit_located) unavailable(out, "Exit Game", exit_failure);
        else if (exit_game_hook_install_located(image, size, entry, &exit_sites, REGION(DCP_PATCH_EXIT_GAME)))
            applied(out, "Exit Game");
        else unavailable(out, "Exit Game", "hooks refused");
    }
#ifdef DCP_ANDROID_GPU
    if (plan->region_bytes[DCP_PATCH_VOICE] && app0) {
        const unsigned voice_banks = dcp_voice_language_resources(app0, plan->voice_language);
        voice_hooks_configure(plan->voice_language, voice_banks);
        if (!voice_banks) unavailable(out, "Voice Language", "no voice banks for that language in this game's DRACRO.CPK");
        else if (!voice_located) unavailable(out, "Voice Language", voice_failure);
        else if (voice_hooks_install(image, size, entry, &voice_sites, REGION(DCP_PATCH_VOICE))) applied(out, "Voice Language");
    }
    voice_hooks_log_ready(key, plan->voice_language);
    if (plan->region_bytes[DCP_PATCH_SYSTEM_TYPE]) {
        if (system_type_hook_install(image, size, entry, REGION(DCP_PATCH_SYSTEM_TYPE), runtime_online_system_type))
            applied(out, "Online Play platform report");
        else unavailable(out, "Online Play platform report", "sites not verified");
    }
    if (plan->region_bytes[DCP_PATCH_PARTY]) {
        if (!party_located) unavailable(out, "Online Play party", party_failure);
        else if (party_hook_install_located(image, size, entry, &party_sites, REGION(DCP_PATCH_PARTY)))
            party_hook_add_unit_listener(character_highlight_observe_local_unit);
    }
    const char *town_unavailable = !known ? "the build is not supported" : "Online Play is not active";
    if (plan->region_bytes[DCP_PATCH_EARLY_STORY]) {
        town_unavailable = NULL;
        if (!town_located) {
            unavailable(out, "Early Story Online", town_failure);
            town_unavailable = town_failure;
        } else if (early_story_online_install(image, size, entry, &town_sites, REGION(DCP_PATCH_EARLY_STORY))) {
            early_story_set_hosting(dcp_early_story_online(plan->settings_file));
            applied(out, "Early Story Online");
        } else {
            town_unavailable = "its hooks were not installed";
        }
    } else if (known && dcp_early_story_online(plan->settings_file)) {
        printf("Early Story Online: off, Online Play is not active\n");
    }
    early_story_online_log_configuration(dcp_early_story_online(plan->settings_file),
                                         dcp_early_story_online_source(plan->settings_file), plan->online_play,
                                         town_unavailable);
#endif
    /* The loader's Boss Battle: Hydeland's town sites give the lead character selector. */
    boss_battle_set_enabled(s->boss_battle);
    boss_battle_set_save_guard(runtime_savedata_isolate, runtime_savedata_release);
#ifdef DCP_ANDROID_GPU
    boss_battle_telemetry_service_start(plan->settings_file, plan->user_dir,
                                        dcp_share_boss_battle_statistics(plan->settings_file),
                                        runtime_online_play_enabled() && dcp_leaderboards_publish(plan->settings_file));
    boss_battle_online_set_room_handoff(early_story_session_room_handoff);
#endif
    int boss_scene = 0;
    if (plan->region_bytes[DCP_PATCH_BOSS_BATTLE]) {
        if (!town_located) printf("Boss Battle: town sites: %s\n", town_failure);
        boss_scene = boss_battle_install(image, size, entry, key, plan->online_play, town_located ? &town_sites : NULL,
                                         REGION(DCP_PATCH_BOSS_BATTLE));
        if (boss_scene) applied(out, "Boss Battle");
        else unavailable(out, "Boss Battle", "sites not verified for this build");
    }
#ifdef DCP_ANDROID_GPU
    if (!boss_scene) {
        if (known) unavailable(out, "Combat Statistics", "the scene hook it follows adventures with is not installed");
    } else if (combat_hook_install(image, size, entry, key, REGION(DCP_PATCH_COMBAT))) {
        combat_statistics_service_start(plan->settings_file, plan->user_dir, runtime_online_play_enabled());
        applied(out, "Combat Statistics");
    } else {
        unavailable(out, "Combat Statistics", "sites not verified");
    }
#endif
    if (plan->region_bytes[DCP_PATCH_ENDGAME]) {
        if (endgame_unlocks_install(image, size, entry, key, endgame_unlocks_wanted(s->endgame), REGION(DCP_PATCH_ENDGAME)))
            applied(out, "Endgame unlocks");
        else unavailable(out, "Endgame unlocks", "sites not verified");
    }
    kraken_fix_set_observer(runtime_kraken_null_mast);
    if (known) {
        if (kraken_fix_install(image, size, entry, key, REGION(DCP_PATCH_KRAKEN))) applied(out, "Kraken fix");
        else unavailable(out, "Kraken fix", "site not verified");
    }
#ifdef DCP_ANDROID_GPU
    if (plan->region_bytes[DCP_PATCH_PARTY_PASS_GUARD]) {
        if (party_pass_guard_install(image, size, entry, key, REGION(DCP_PATCH_PARTY_PASS_GUARD)))
            applied(out, "Online party pass guard");
        else unavailable(out, "Online party pass guard", "sites not verified");
    }
#endif
    /* Direct Touch is the Android touchscreen's own mode; its hooks only answer while the screen owns a contact. */
    if (touch_absolute_install(image, size, entry, key, REGION(DCP_PATCH_TOUCH)))
        applied(out, "Direct Touch");
    else unavailable(out, "Direct Touch", "sites not verified, PS4 Touchpad");
    const int frames = dcpgpu_native_frames_target();
    native_frames_set_timing(NULL, NULL);
    if (known && frames > 1) {
        if (native_frames_install(image, size, entry, key, frames, REGION(DCP_PATCH_NATIVE_FRAMES))) {
            dcpgpu_native_frames_activate(frames);
#ifdef DCP_ANDROID_GPU
            boss_battle_telemetry_set_frames_per_tick(frames);
#endif
            applied(out, "Native frames");
        } else unavailable(out, "Native frames", "sites not verified, frames above 60 FPS are repeated");
    }
#ifdef DCP_ANDROID_GPU
    if (plan->region_bytes[DCP_PATCH_ULTRAWIDE_SLOTS])
        install_true_ultrawide(plan, &build, &located, image, size, entry, stubs, out);
    if (true_aspect) install_true_aspect(plan, &located, image, size, entry, stubs, out);
    install_advanced_camera(plan, &located, pointer_located ? &pointer_site : NULL, pointer_failure, image, size, entry,
                            stubs, out);
#else
    (void)pointer_located;
#endif
    ai_cooking_set_enabled(s->ai_companion_cooking);
    const int cooking = plan->region_bytes[DCP_PATCH_AI_COOKING] &&
                        ai_cooking_install(image, size, entry, plan->build_key, plan->online_play,
                                           cooking_failure ? NULL : &cooking_sites,
                                           cooking_failure, REGION(DCP_PATCH_AI_COOKING));
    dcpgpu_set_feature(DCP_GPU_FEATURE_AI_COMPANION_COOKING, cooking);
    if (cooking) applied(out, "AI Companion Cooking");
    else if (known) unavailable(out, "AI Companion Cooking", cooking_failure ? cooking_failure : "hooks refused");
    cooking_timer_set_enabled(s->stop_cooking_timer);
#ifdef DCP_ANDROID_GPU
    cooking_assist_wire(cheat_used, runtime_cheat_used_party);
#else
    cooking_assist_wire(boss_battle_telemetry_cheat_used, runtime_cheat_used_party);
#endif
    const int timer = plan->region_bytes[DCP_PATCH_COOKING_TIMER] &&
                      cooking_timer_install(image, size, entry, plan->build_key, plan->online_play, cooking,
                                            timer_failure ? NULL : &timer_site, timer_failure, REGION(DCP_PATCH_COOKING_TIMER));
    dcpgpu_set_feature(DCP_GPU_FEATURE_STOP_COOKING_TIMER, timer);
    if (timer) applied(out, "Stop Cooking Timer");
    else if (known) unavailable(out, "Stop Cooking Timer", timer_failure ? timer_failure : cooking ? "hooks refused" : "the camp manager frame is not hooked");
#ifdef DCP_ANDROID_GPU
    if (app0)
        install_text_translation(plan->settings_file, image_dir, app0, image, size, entry, REGION(DCP_PATCH_MESSAGES), out);
    if (app0 && plan->region_bytes[DCP_PATCH_APPEARANCE])
        install_custom_appearance(image_dir, app0, plan->user_dir, runtime_online_active(), image, size, entry,
                                  REGION(DCP_PATCH_APPEARANCE), out);
    if (plan->region_bytes[DCP_PATCH_COMMS]) {
        CommsBridgeSites comms_sites;
        if (!party_located) unavailable(out, "Comms Wheel", "the player unit tick was not located");
        else if (!comms_bridge_locate(image, size, &comms_sites))
            unavailable(out, "Comms Wheel", "the greeting balloon was not located");
        else if (comms_bridge_install(image, size, entry, &comms_sites, REGION(DCP_PATCH_COMMS))) {
            party_hook_add_unit_listener(comms_bridge_unit_tick);
            applied(out, "Comms Wheel");
        }
    }
    if (plan->region_bytes[DCP_PATCH_CHARACTER_OVERRIDE])
        install_character_overrides(key, image_dir, plan->user_dir, image, size, entry, party_located ? party_sites.tick : 0,
                                    REGION(DCP_PATCH_CHARACTER_OVERRIDE), out);
#else
    (void)party_located;
    (void)voice_located;
#endif
#undef REGION
}
