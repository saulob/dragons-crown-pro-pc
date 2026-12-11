/* Nintendo Controls: SDL names the face buttons by position and the port maps them to PS4 buttons; On trades Cross with
 * Circle and Square with Triangle for every gamepad, whatever device reports them (a physical controller or Steam
 * Input's virtual gamepad). */
#ifndef DCP_PAD_FACE_H
#define DCP_PAD_FACE_H

#include <stdint.h>
#include "dcp_pad_buttons.h"

#define DCP_PAD_FACE_BITS (BTN_CROSS|BTN_CIRCLE|BTN_SQUARE|BTN_TRIANGLE)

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
