/* Nintendo Controls: an opt-in, per-player swap of Cross/Circle and Square/Triangle. SDL names the face buttons by
 * position and the port maps them to PS4 buttons; for the players it is set on, each pair trades places whatever device
 * reports them, a physical controller or Steam Input's virtual gamepad. The setting is a mask of players (bit N-1 is
 * player N) and follows the player's slot (dcp_pad_owner.h), not the device. */
#ifndef DCP_PAD_FACE_H
#define DCP_PAD_FACE_H

#include <stdint.h>
#include "dcp_pad_buttons.h"

#define DCP_PAD_FACE_BITS (BTN_CROSS|BTN_CIRCLE|BTN_SQUARE|BTN_TRIANGLE)
#define DCP_PAD_FACE_PLAYERS 4
#define DCP_PAD_FACE_ALL 0xf

/* The saved key of each player; every one is off unless the file turns it on. */
static inline const char *dcp_pad_face_key(int slot) {
    static const char *const keys[DCP_PAD_FACE_PLAYERS]={"nintendo_controls_p1","nintendo_controls_p2","nintendo_controls_p3","nintendo_controls_p4"};
    return slot>=0 && slot<DCP_PAD_FACE_PLAYERS ? keys[slot] : "";
}

static inline int dcp_pad_face_swapped(int players, int slot) {
    return slot>=0 && slot<DCP_PAD_FACE_PLAYERS && ((players>>slot)&1)!=0;
}

static inline int dcp_pad_face_with(int players, int slot, int on) {
    if (slot<0 || slot>=DCP_PAD_FACE_PLAYERS) return players & DCP_PAD_FACE_ALL;
    return (on ? players|(1<<slot) : players&~(1<<slot)) & DCP_PAD_FACE_ALL;
}

static inline uint32_t dcp_pad_face_button(int nintendo, uint32_t ps) {
    if (!nintendo) return ps;
    switch (ps) {
    case BTN_CROSS: return BTN_CIRCLE;
    case BTN_CIRCLE: return BTN_CROSS;
    case BTN_SQUARE: return BTN_TRIANGLE;
    case BTN_TRIANGLE: return BTN_SQUARE;
    default: return ps;
    }
}

static inline uint32_t dcp_pad_face_bits(int nintendo, uint32_t buttons) {
    uint32_t out=buttons & ~(uint32_t)DCP_PAD_FACE_BITS;
    for (uint32_t bit=1; bit; bit<<=1)
        if ((buttons & DCP_PAD_FACE_BITS & bit)!=0) out|=dcp_pad_face_button(nintendo,bit);
    return out;
}

#endif
