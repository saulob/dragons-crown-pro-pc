/* SPDX-License-Identifier: GPL-2.0-or-later
 * Desktop game features the in-game menu can reach but the Android package does not build: cheats, Boss Battle, AI
 * Companion Cooking and the online page. Each reports itself unavailable or off; none pretends to work. */
#include "ai_cooking.h"
#include "boss_battle.h"
#include "runtime_cheats.h"
#include "runtime_online_overlay.h"
#include "runtime_pad_rumble.h"

#include <string.h>

int runtime_cheats_available(void) { return 0; }
int runtime_cheats_online_locked(void) { return 0; }
int runtime_cheat_enabled(int cheat) { (void)cheat; return 0; }
int runtime_cheat_experience_multiplier(void) { return 1; }
int runtime_cheat_experience_cycle(void) { return 1; }
int runtime_cheat_damage_taken(void) { return 100; }
int runtime_cheat_damage_taken_cycle(void) { return 100; }
int runtime_cheat_damage_multiplier(void) { return 1; }
int runtime_cheat_damage_multiplier_cycle(void) { return 1; }
int runtime_cheat_movement_speed(void) { return 1; }
int runtime_cheat_movement_cycle(void) { return 1; }
void runtime_cheat_action(int action) { (void)action; }
void runtime_cheat_clear_actions(void) {}
void runtime_cheat_toggle(int cheat) { (void)cheat; }

void ai_cooking_set_enabled(int enabled) { (void)enabled; }
void boss_battle_set_enabled(int enabled) { (void)enabled; }
int boss_battle_take_notice(char *out, size_t size) { (void)out; (void)size; return 0; }
int boss_battle_quit_key(int repeat, int modifiers, int input_owned) {
    (void)repeat; (void)modifiers; (void)input_owned;
    return 0;
}

int runtime_online_play_enabled(void) { return 0; }
int runtime_online_peer_ping_ms(void) { return -1; }
int runtime_online_take_notice(char *text, int size) { (void)text; (void)size; return 0; }
void runtime_online_page_update(RuntimeOnlinePage *page) { if (page) memset(page, 0, sizeof(*page)); }
void runtime_online_page_run_test(void) {}

void runtime_pad_rumble_changed(void) {}
