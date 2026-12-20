/* SPDX-License-Identifier: GPL-2.0-or-later
 * The dcp.ini choices the desktop loader applies once at start, read with the desktop parsers (DcpSettings and
 * dcp_cheats.h) in the -Gpu build; without the video core every choice keeps its desktop default. */
#ifndef DCP_ANDROID_GAME_SETTINGS_H
#define DCP_ANDROID_GAME_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int file_read;
    int skip_intro, japanese_menu_buttons, unlock_gallery, ai_companion_cooking, stop_cooking_timer, boss_battle, true_ultrawide,
        true_aspect_ratio;
    unsigned skip_offers;  /* 1: story, 2: tutorial (dcp_skip_offers) */
    unsigned endgame;      /* 1: Labyrinth of Chaos, 2: Ultimate Tower (dcp_endgame_unlocks) */
    unsigned cheat_mask;   /* dcp_saved_cheats */
    int experience_multiplier, movement_speed, damage_taken, damage_multiplier;
    int render_resolution, aspect_ratio; /* dcp_resolutions and dcp_aspect_ratios indices: 0 native, 0 16:9 */
    int aspect_auto;                     /* the saved aspect_ratio is Automatic: aspect_ratio is 16:9 until the screen resolves it */
} DcpAndroidGameSettings;

/* Fills `out` from `settings_file`; a missing file or key keeps the desktop default. */
void dcp_android_game_settings_read(const char *settings_file, DcpAndroidGameSettings *out);

#ifdef __cplusplus
}
#endif
#endif
