#include "dcp_keyboard_player.h"

#include <stddef.h>

const char *const dcp_keyboard_player_key = "keyboard_player";

static const struct { const char *name; const char *label; } settings[DCP_KEYBOARD_PLAYER_COUNT] = {
    {"auto", "Auto (Default)"}, {"1", "Player 1"}, {"2", "Player 2"}, {"3", "Player 3"}, {"4", "Player 4"},
    {"disabled", "Disabled"},
};

static int same_name(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b) {
        const char x = (char)(*a >= 'A' && *a <= 'Z' ? *a + 32 : *a), y = (char)(*b >= 'A' && *b <= 'Z' ? *b + 32 : *b);
        if (x != y) return 0;
    }
    return !*a && !*b;
}

int dcp_keyboard_player_from_name(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < DCP_KEYBOARD_PLAYER_COUNT; ++i) if (same_name(name, settings[i].name)) return i;
    return -1;
}

static int valid(int setting) { return setting >= 0 && setting < DCP_KEYBOARD_PLAYER_COUNT; }
const char *dcp_keyboard_player_name(int setting) { return settings[valid(setting) ? setting : DCP_KEYBOARD_PLAYER_AUTO].name; }
const char *dcp_keyboard_player_label(int setting) { return settings[valid(setting) ? setting : DCP_KEYBOARD_PLAYER_AUTO].label; }

int dcp_keyboard_player_slot(int setting) {
    if (setting == DCP_KEYBOARD_PLAYER_DISABLED) return -1;
    return setting >= DCP_KEYBOARD_PLAYER_1 && setting <= DCP_KEYBOARD_PLAYER_4 ? setting - DCP_KEYBOARD_PLAYER_1 : 0;
}

int dcp_keyboard_player_reserved_slot(int setting) {
    return setting >= DCP_KEYBOARD_PLAYER_1 && setting <= DCP_KEYBOARD_PLAYER_4 ? setting - DCP_KEYBOARD_PLAYER_1 : -1;
}
