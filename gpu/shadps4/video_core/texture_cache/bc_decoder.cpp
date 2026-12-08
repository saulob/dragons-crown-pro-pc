// SPDX-FileCopyrightText: Copyright 2026 Dragon's Crown Pro PC Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/texture_cache/bc_decoder.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace VideoCore {

namespace {

class BitReader {
public:
    explicit BitReader(const u8* data) noexcept : bytes{data} {}

    u32 Read(u32 count) noexcept {
        u32 value = 0;
        for (u32 i = 0; i < count; ++i) {
            const u32 byte_idx = bit_pos >> 3;
            const u32 bit_idx = bit_pos & 7u;
            value |= (u32((bytes[byte_idx] >> bit_idx) & 1u)) << i;
            ++bit_pos;
        }
        return value;
    }

    u32 ReadReversed(u32 count) noexcept {
        u32 value = 0;
        for (u32 i = 0; i < count; ++i) {
            value = (value << 1) | Read(1);
        }
        return value;
    }

private:
    const u8* bytes;
    u32 bit_pos = 0;
};

inline u16 LoadLE16(const u8* p) noexcept {
    return u16(u16(p[0]) | (u16(p[1]) << 8));
}

inline u32 LoadLE32(const u8* p) noexcept {
    return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
}

inline s32 SignExtend(s32 value, u32 bits) noexcept {
    const s32 shift = 32 - s32(bits);
    return (value << shift) >> shift;
}

inline void UnpackRgb565(u16 c, u8& r, u8& g, u8& b) noexcept {
    const u32 r5 = (c >> 11) & 0x1Fu;
    const u32 g6 = (c >> 5) & 0x3Fu;
    const u32 b5 = c & 0x1Fu;
    r = u8((r5 << 3) | (r5 >> 2));
    g = u8((g6 << 2) | (g6 >> 4));
    b = u8((b5 << 3) | (b5 >> 2));
}

void DecodeBc1ColorBlock(const u8* block, u8 out_rgba[16][4], bool allow_transparent) noexcept {
    const u16 c0 = LoadLE16(block);
    const u16 c1 = LoadLE16(block + 2);
    u8 palette[4][4]{};
    UnpackRgb565(c0, palette[0][0], palette[0][1], palette[0][2]);
    palette[0][3] = 255;
    UnpackRgb565(c1, palette[1][0], palette[1][1], palette[1][2]);
    palette[1][3] = 255;

    if (!allow_transparent || c0 > c1) {
        for (int ch = 0; ch < 3; ++ch) {
            palette[2][ch] = u8((2u * palette[0][ch] + palette[1][ch] + 1u) / 3u);
            palette[3][ch] = u8((palette[0][ch] + 2u * palette[1][ch] + 1u) / 3u);
        }
        palette[2][3] = 255;
        palette[3][3] = 255;
    } else {
        for (int ch = 0; ch < 3; ++ch) {
            palette[2][ch] = u8((u32(palette[0][ch]) + u32(palette[1][ch])) / 2u);
            palette[3][ch] = 0;
        }
        palette[2][3] = 255;
        palette[3][3] = 0;
    }

    u32 indices = LoadLE32(block + 4);
    for (int i = 0; i < 16; ++i) {
        const u32 idx = indices & 3u;
        indices >>= 2;
        out_rgba[i][0] = palette[idx][0];
        out_rgba[i][1] = palette[idx][1];
        out_rgba[i][2] = palette[idx][2];
        out_rgba[i][3] = palette[idx][3];
    }
}

void DecodeBc4UnormBlock(const u8* block, u8 out_r[16]) noexcept {
    u8 palette[8];
    palette[0] = block[0];
    palette[1] = block[1];
    if (palette[0] > palette[1]) {
        for (int i = 1; i <= 6; ++i) {
            palette[i + 1] = u8(((7 - i) * u32(palette[0]) + i * u32(palette[1]) + 3u) / 7u);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            palette[i + 1] = u8(((5 - i) * u32(palette[0]) + i * u32(palette[1]) + 2u) / 5u);
        }
        palette[6] = 0;
        palette[7] = 255;
    }

    u64 bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= u64(block[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        out_r[i] = palette[bits & 7u];
        bits >>= 3;
    }
}

void DecodeBc4SnormBlock(const u8* block, s8 out_r[16]) noexcept {
    s8 palette[8];
    s32 e0 = static_cast<s8>(block[0]);
    s32 e1 = static_cast<s8>(block[1]);
    if (e0 == -128) e0 = -127;
    if (e1 == -128) e1 = -127;
    palette[0] = static_cast<s8>(e0);
    palette[1] = static_cast<s8>(e1);
    if (e0 > e1) {
        for (int i = 1; i <= 6; ++i) {
            const s32 num = (7 - i) * e0 + i * e1;
            palette[i + 1] = static_cast<s8>(num >= 0 ? (num + 3) / 7 : (num - 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            const s32 num = (5 - i) * e0 + i * e1;
            palette[i + 1] = static_cast<s8>(num >= 0 ? (num + 2) / 5 : (num - 2) / 5);
        }
        palette[6] = -127;
        palette[7] = 127;
    }

    u64 bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= u64(block[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        out_r[i] = palette[bits & 7u];
        bits >>= 3;
    }
}

void DecodeBc2Block(const u8* block, u8 out_rgba[16][4]) noexcept {
    DecodeBc1ColorBlock(block + 8, out_rgba, false);
    for (int i = 0; i < 16; ++i) {
        const u8 nibble = (block[i >> 1] >> ((i & 1) * 4)) & 0xFu;
        out_rgba[i][3] = u8((nibble << 4) | nibble);
    }
}

void DecodeBc3Block(const u8* block, u8 out_rgba[16][4]) noexcept {
    u8 alpha[16];
    DecodeBc4UnormBlock(block, alpha);
    DecodeBc1ColorBlock(block + 8, out_rgba, false);
    for (int i = 0; i < 16; ++i) {
        out_rgba[i][3] = alpha[i];
    }
}

// Khronos Data Format Specification partition tables (shared by BC6H 2-subset and BC7).
static constexpr u8 kPart2[64][16] = {
    {0,0,1,1,0,0,1,1,0,0,1,1,0,0,1,1}, {0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1},
    {0,1,1,1,0,1,1,1,0,1,1,1,0,1,1,1}, {0,0,0,1,0,0,1,1,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,1,0,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,1,0,1,1,1,1,1,1,1},
    {0,0,0,1,0,0,1,1,0,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,1,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,1,1,1,1,1,1,1,1,1},
    {0,0,0,0,0,0,0,1,0,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,0,0,0,1,0,1,1,1},
    {0,0,0,1,0,1,1,1,1,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1},
    {0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1},
    {0,0,0,0,1,0,0,0,1,1,1,0,1,1,1,1}, {0,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,1,0,0,0,1,1,1,0}, {0,1,1,1,0,0,1,1,0,0,0,1,0,0,0,0},
    {0,0,1,1,0,0,0,1,0,0,0,0,0,0,0,0}, {0,0,0,0,1,0,0,0,1,1,0,0,1,1,1,0},
    {0,0,0,0,0,0,0,0,1,0,0,0,1,1,0,0}, {0,1,1,1,0,0,1,1,0,0,1,1,0,0,0,1},
    {0,0,1,1,0,0,0,1,0,0,0,1,0,0,0,0}, {0,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0},
    {0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,0}, {0,0,1,1,0,1,1,0,0,1,1,0,1,1,0,0},
    {0,0,0,1,0,1,1,1,1,1,1,0,1,0,0,0}, {0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0},
    {0,1,1,1,0,0,0,1,1,0,0,0,1,1,1,0}, {0,0,1,1,1,0,0,1,1,0,0,1,1,1,0,0},
    {0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1}, {0,0,0,0,1,1,1,1,0,0,0,0,1,1,1,1},
    {0,1,0,1,1,0,1,0,0,1,0,1,1,0,1,0}, {0,0,1,1,0,0,1,1,1,1,0,0,1,1,0,0},
    {0,0,1,1,1,1,0,0,0,0,1,1,1,1,0,0}, {0,1,0,1,0,1,0,1,1,0,1,0,1,0,1,0},
    {0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1}, {0,1,0,1,1,0,1,0,1,0,1,0,0,1,0,1},
    {0,1,1,1,0,0,1,1,1,1,0,0,1,1,1,0}, {0,0,0,1,0,0,1,1,1,1,0,0,1,0,0,0},
    {0,0,1,1,0,0,1,0,0,1,0,0,1,1,0,0}, {0,0,1,1,1,0,1,1,1,1,0,1,1,1,0,0},
    {0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0}, {0,0,1,1,1,1,0,0,1,1,0,0,0,0,1,1},
    {0,1,1,0,0,1,1,0,1,0,0,1,1,0,0,1}, {0,0,0,0,0,1,1,0,0,1,1,0,0,0,0,0},
    {0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,0}, {0,0,1,0,0,1,1,1,0,0,1,0,0,0,0,0},
    {0,0,0,0,0,0,1,0,0,1,1,1,0,0,1,0}, {0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,0},
    {0,1,1,0,1,1,0,0,1,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,0,1,1,0,0,1,0,0,1},
    {0,1,1,0,0,0,1,1,1,0,0,1,1,1,0,0}, {0,0,1,1,1,0,0,1,1,1,0,0,0,1,1,0},
    {0,1,1,0,1,1,0,0,1,1,0,0,1,0,0,1}, {0,1,1,0,0,0,1,1,0,0,1,1,1,0,0,1},
    {0,1,1,1,1,1,1,0,1,0,0,0,0,0,0,1}, {0,0,0,1,1,0,0,0,1,1,1,0,0,1,1,1},
    {0,0,0,0,1,1,1,1,0,0,1,1,0,0,1,1}, {0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,0},
    {0,0,1,0,0,0,1,0,1,1,1,0,1,1,1,0}, {0,1,0,0,0,1,0,0,0,1,1,1,0,1,1,1},
};

static constexpr u8 kPart3[64][16] = {
    {0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2}, {0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1},
    {0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1}, {0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2}, {0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2},
    {0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1}, {0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1},
    {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2}, {0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2},
    {0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2}, {0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2},
    {0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2}, {0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2},
    {0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2}, {0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0},
    {0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2}, {0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0},
    {0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2}, {0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1},
    {0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2}, {0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1},
    {0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2}, {0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0},
    {0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0}, {0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2},
    {0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0}, {0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1},
    {0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2}, {0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2},
    {0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1}, {0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1},
    {0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2}, {0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1},
    {0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2}, {0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0},
    {0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0}, {0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0},
    {0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0}, {0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1},
    {0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1}, {0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2},
    {0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1}, {0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2},
    {0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1}, {0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1},
    {0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1}, {0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1},
    {0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2}, {0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1},
    {0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2}, {0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2},
    {0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2}, {0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2},
    {0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2}, {0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2},
    {0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2}, {0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2},
    {0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2}, {0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2},
    {0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1}, {0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2},
    {0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2}, {0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0},
};

static constexpr u8 kAnchor2[64] = {
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15, 2, 8, 2, 2, 8, 8,15, 2, 8, 2, 2, 8, 8, 2, 2,
    15,15, 6, 8, 2, 8,15,15, 2, 8, 2, 2, 2,15,15, 6,
     6, 2, 6, 8,15,15, 2, 2,15,15,15,15,15, 2, 2,15,
};

static constexpr u8 kAnchor3_1[64] = {
     3, 3,15,15, 8, 3,15,15, 8, 8, 6, 6, 6, 5, 3, 3,
     3, 3, 8,15, 3, 3, 6,10, 5, 8, 8, 6, 8, 5,15,15,
     8,15, 3, 5, 6,10, 8,15,15, 3,15, 5,15,15,15,15,
     3,15, 5, 5, 5, 8, 5,10, 5,10, 8,13,15,12, 3, 3,
};

static constexpr u8 kAnchor3_2[64] = {
    15, 8, 8, 3,15,15, 3, 8,15,15,15,15,15,15,15, 8,
    15, 8,15, 3,15, 8,15, 8, 3,15, 6,10,15,15,10, 8,
    15, 3,15,10,10, 8, 9,10, 6,15, 8,15, 3, 6, 6, 8,
    15, 3,15,15,15,15,15,15,15,15,15,15, 3,15,15, 8,
};

static constexpr u8 kWeights2[4] = {0, 21, 43, 64};
static constexpr u8 kWeights3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
static constexpr u8 kWeights4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

inline u8 InterpolateU8(u8 e0, u8 e1, u32 weight) noexcept {
    return u8(((64u - weight) * u32(e0) + weight * u32(e1) + 32u) >> 6);
}

inline s32 Bc6hUnquantize(s32 x, u32 bits, bool is_signed) noexcept {
    if (!is_signed) {
        if (bits >= 15) return x;
        if (x == 0) return 0;
        if (x == ((1 << bits) - 1)) return 0xFFFF;
        return ((x << 16) + 0x8000) >> bits;
    }
    if (bits >= 16) return x;
    bool neg = false;
    if (x < 0) {
        neg = true;
        x = -x;
    }
    s32 unq = 0;
    if (x == 0) {
        unq = 0;
    } else if (x >= ((1 << (bits - 1)) - 1)) {
        unq = 0x7FFF;
    } else {
        unq = ((x << 15) + 0x4000) >> (bits - 1);
    }
    return neg ? -unq : unq;
}

inline u16 Bc6hFinishUnquantize(s32 x, bool is_signed) noexcept {
    if (!is_signed) {
        return u16((x * 31) >> 6);
    }
    x = (x < 0) ? -(((-x) * 31) >> 5) : ((x * 31) >> 5);
    s32 s = 0;
    if (x < 0) {
        s = 0x8000;
        x = -x;
    }
    return u16(s | x);
}

// BC6H two-subset endpoint fields in stream order (BC6H format specification, modes 1, 2, 3, 4, 5, 6, 7, 8, 9, 10).
enum Bc6hEndpoint : u8 { RW, RX, RY, RZ, GW, GX, GY, GZ, BW, BX, BY, BZ };

struct Bc6hField {
    u8 endpoint;
    u8 lsb;
    u8 count;
};

struct Bc6hTwoSubsetMode {
    u8 mode;
    u8 ep_bits;
    u8 d_bits[3];
    bool transformed;
    u8 num_fields;
    Bc6hField fields[23];
};

static constexpr Bc6hTwoSubsetMode kBc6hTwoSubsetModes[10] = {
    {0x00, 10, {5, 5, 5}, true, 19,
     {{GY, 4, 1}, {BY, 4, 1}, {BZ, 4, 1}, {RW, 0, 10}, {GW, 0, 10}, {BW, 0, 10}, {RX, 0, 5},
      {GZ, 4, 1}, {GY, 0, 4}, {GX, 0, 5}, {BZ, 0, 1}, {GZ, 0, 4}, {BX, 0, 5}, {BZ, 1, 1},
      {BY, 0, 4}, {RY, 0, 5}, {BZ, 2, 1}, {RZ, 0, 5}, {BZ, 3, 1}}},
    {0x01, 7, {6, 6, 6}, true, 23,
     {{GY, 5, 1}, {GZ, 4, 1}, {GZ, 5, 1}, {RW, 0, 7}, {BZ, 0, 1}, {BZ, 1, 1}, {BY, 4, 1},
      {GW, 0, 7}, {BY, 5, 1}, {BZ, 2, 1}, {GY, 4, 1}, {BW, 0, 7}, {BZ, 3, 1}, {BZ, 5, 1},
      {BZ, 4, 1}, {RX, 0, 6}, {GY, 0, 4}, {GX, 0, 6}, {GZ, 0, 4}, {BX, 0, 6}, {BY, 0, 4},
      {RY, 0, 6}, {RZ, 0, 6}}},
    {0x02, 11, {5, 4, 4}, true, 18,
     {{RW, 0, 10}, {GW, 0, 10}, {BW, 0, 10}, {RX, 0, 5}, {RW, 10, 1}, {GY, 0, 4}, {GX, 0, 4},
      {GW, 10, 1}, {BZ, 0, 1}, {GZ, 0, 4}, {BX, 0, 4}, {BW, 10, 1}, {BZ, 1, 1}, {BY, 0, 4},
      {RY, 0, 5}, {BZ, 2, 1}, {RZ, 0, 5}, {BZ, 3, 1}}},
    {0x06, 11, {4, 5, 4}, true, 20,
     {{RW, 0, 10}, {GW, 0, 10}, {BW, 0, 10}, {RX, 0, 4}, {RW, 10, 1}, {GZ, 4, 1}, {GY, 0, 4},
      {GX, 0, 5}, {GW, 10, 1}, {GZ, 0, 4}, {BX, 0, 4}, {BW, 10, 1}, {BZ, 1, 1}, {BY, 0, 4},
      {RY, 0, 4}, {BZ, 0, 1}, {BZ, 2, 1}, {RZ, 0, 4}, {GY, 4, 1}, {BZ, 3, 1}}},
    {0x0A, 11, {4, 4, 5}, true, 20,
     {{RW, 0, 10}, {GW, 0, 10}, {BW, 0, 10}, {RX, 0, 4}, {RW, 10, 1}, {BY, 4, 1}, {GY, 0, 4},
      {GX, 0, 4}, {GW, 10, 1}, {BZ, 0, 1}, {GZ, 0, 4}, {BX, 0, 5}, {BW, 10, 1}, {BY, 0, 4},
      {RY, 0, 4}, {BZ, 1, 1}, {BZ, 2, 1}, {RZ, 0, 4}, {BZ, 4, 1}, {BZ, 3, 1}}},
    {0x0E, 9, {5, 5, 5}, true, 19,
     {{RW, 0, 9}, {BY, 4, 1}, {GW, 0, 9}, {GY, 4, 1}, {BW, 0, 9}, {BZ, 4, 1}, {RX, 0, 5},
      {GZ, 4, 1}, {GY, 0, 4}, {GX, 0, 5}, {BZ, 0, 1}, {GZ, 0, 4}, {BX, 0, 5}, {BZ, 1, 1},
      {BY, 0, 4}, {RY, 0, 5}, {BZ, 2, 1}, {RZ, 0, 5}, {BZ, 3, 1}}},
    {0x12, 8, {6, 5, 5}, true, 19,
     {{RW, 0, 8}, {GZ, 4, 1}, {BY, 4, 1}, {GW, 0, 8}, {BZ, 2, 1}, {GY, 4, 1}, {BW, 0, 8},
      {BZ, 3, 1}, {BZ, 4, 1}, {RX, 0, 6}, {GY, 0, 4}, {GX, 0, 5}, {BZ, 0, 1}, {GZ, 0, 4},
      {BX, 0, 5}, {BZ, 1, 1}, {BY, 0, 4}, {RY, 0, 6}, {RZ, 0, 6}}},
    {0x16, 8, {5, 6, 5}, true, 21,
     {{RW, 0, 8}, {BZ, 0, 1}, {BY, 4, 1}, {GW, 0, 8}, {GY, 5, 1}, {GY, 4, 1}, {BW, 0, 8},
      {GZ, 5, 1}, {BZ, 4, 1}, {RX, 0, 5}, {GZ, 4, 1}, {GY, 0, 4}, {GX, 0, 6}, {GZ, 0, 4},
      {BX, 0, 5}, {BZ, 1, 1}, {BY, 0, 4}, {RY, 0, 5}, {BZ, 2, 1}, {RZ, 0, 5}, {BZ, 3, 1}}},
    {0x1A, 8, {5, 5, 6}, true, 21,
     {{RW, 0, 8}, {BZ, 1, 1}, {BY, 4, 1}, {GW, 0, 8}, {BY, 5, 1}, {GY, 4, 1}, {BW, 0, 8},
      {BZ, 5, 1}, {BZ, 4, 1}, {RX, 0, 5}, {GZ, 4, 1}, {GY, 0, 4}, {GX, 0, 5}, {BZ, 0, 1},
      {GZ, 0, 4}, {BX, 0, 6}, {BY, 0, 4}, {RY, 0, 5}, {BZ, 2, 1}, {RZ, 0, 5}, {BZ, 3, 1}}},
    {0x1E, 6, {6, 6, 6}, false, 23,
     {{RW, 0, 6}, {GZ, 4, 1}, {BZ, 0, 1}, {BZ, 1, 1}, {BY, 4, 1}, {GW, 0, 6}, {GY, 5, 1},
      {BY, 5, 1}, {BZ, 2, 1}, {GY, 4, 1}, {BW, 0, 6}, {GZ, 5, 1}, {BZ, 3, 1}, {BZ, 5, 1},
      {BZ, 4, 1}, {RX, 0, 6}, {GY, 0, 4}, {GX, 0, 6}, {GZ, 0, 4}, {BX, 0, 6}, {BY, 0, 4},
      {RY, 0, 6}, {RZ, 0, 6}}},
};

const Bc6hTwoSubsetMode* FindBc6hTwoSubsetMode(u32 mode) noexcept {
    for (const auto& m : kBc6hTwoSubsetModes) {
        if (m.mode == mode) {
            return &m;
        }
    }
    return nullptr;
}

void DecodeBc6hBlock(const u8* block, u16 out_rgba16f[16][4], bool is_signed) noexcept {
    BitReader br(block);
    u32 mode = br.Read(2);
    if (mode > 1) {
        mode |= (br.Read(3) << 2);
    }

    s32 r[4]{}, g[4]{}, b[4]{};
    u32 ep_bits = 0;
    u32 d_bits[3]{};
    bool transformed = true;
    u32 num_subsets = 2;
    u32 partition = 0;

    if (const Bc6hTwoSubsetMode* layout = FindBc6hTwoSubsetMode(mode)) {
        s32 ep[12]{};
        for (u32 f = 0; f < layout->num_fields; ++f) {
            const Bc6hField& field = layout->fields[f];
            ep[field.endpoint] |= s32(br.Read(field.count)) << field.lsb;
        }
        for (u32 i = 0; i < 4; ++i) {
            r[i] = ep[RW + i];
            g[i] = ep[GW + i];
            b[i] = ep[BW + i];
        }
        ep_bits = layout->ep_bits;
        d_bits[0] = layout->d_bits[0];
        d_bits[1] = layout->d_bits[1];
        d_bits[2] = layout->d_bits[2];
        transformed = layout->transformed;
        partition = br.Read(5);
    } else {
        switch (mode) {
        case 0x03: { // 1-subset, 10.10.10 untransformed
            ep_bits = 10; transformed = false; num_subsets = 1;
            r[0] = br.Read(10); g[0] = br.Read(10); b[0] = br.Read(10);
            r[1] = br.Read(10); g[1] = br.Read(10); b[1] = br.Read(10);
            break;
        }
        case 0x07: { // 1-subset, 11.9.9.9
            ep_bits = 11; d_bits[0] = d_bits[1] = d_bits[2] = 9; num_subsets = 1;
            r[0] = br.Read(10); g[0] = br.Read(10); b[0] = br.Read(10);
            r[1] = br.Read(9); r[0] |= br.Read(1) << 10;
            g[1] = br.Read(9); g[0] |= br.Read(1) << 10;
            b[1] = br.Read(9); b[0] |= br.Read(1) << 10;
            break;
        }
        case 0x0B: { // 1-subset, 12.8.8.8
            ep_bits = 12; d_bits[0] = d_bits[1] = d_bits[2] = 8; num_subsets = 1;
            r[0] = br.Read(10); g[0] = br.Read(10); b[0] = br.Read(10);
            r[1] = br.Read(8); r[0] |= br.ReadReversed(2) << 10;
            g[1] = br.Read(8); g[0] |= br.ReadReversed(2) << 10;
            b[1] = br.Read(8); b[0] |= br.ReadReversed(2) << 10;
            break;
        }
        case 0x0F: { // 1-subset, 16.4.4.4
            ep_bits = 16; d_bits[0] = d_bits[1] = d_bits[2] = 4; num_subsets = 1;
            r[0] = br.Read(10); g[0] = br.Read(10); b[0] = br.Read(10);
            r[1] = br.Read(4); r[0] |= br.ReadReversed(6) << 10;
            g[1] = br.Read(4); g[0] |= br.ReadReversed(6) << 10;
            b[1] = br.Read(4); b[0] |= br.ReadReversed(6) << 10;
            break;
        }
        default: { // Reserved BC6H mode -> opaque black per spec.
            for (int i = 0; i < 16; ++i) {
                out_rgba16f[i][0] = 0;
                out_rgba16f[i][1] = 0;
                out_rgba16f[i][2] = 0;
                out_rgba16f[i][3] = 0x3C00;
            }
            return;
        }
        }
    }

    const u32 num_ep = num_subsets * 2;
    if (is_signed) {
        r[0] = SignExtend(r[0], ep_bits);
        g[0] = SignExtend(g[0], ep_bits);
        b[0] = SignExtend(b[0], ep_bits);
    }
    for (u32 i = 1; i < num_ep; ++i) {
        if (transformed) {
            const s32 mask = (1 << ep_bits) - 1;
            r[i] = (r[0] + SignExtend(r[i], d_bits[0])) & mask;
            g[i] = (g[0] + SignExtend(g[i], d_bits[1])) & mask;
            b[i] = (b[0] + SignExtend(b[i], d_bits[2])) & mask;
        }
        if (is_signed) {
            r[i] = SignExtend(r[i], ep_bits);
            g[i] = SignExtend(g[i], ep_bits);
            b[i] = SignExtend(b[i], ep_bits);
        }
    }
    for (u32 i = 0; i < num_ep; ++i) {
        r[i] = Bc6hUnquantize(r[i], ep_bits, is_signed);
        g[i] = Bc6hUnquantize(g[i], ep_bits, is_signed);
        b[i] = Bc6hUnquantize(b[i], ep_bits, is_signed);
    }

    const u32 index_bits = (num_subsets == 1) ? 4u : 3u;
    const u8* weights = (num_subsets == 1) ? kWeights4 : kWeights3;
    const u32 anchor2 = (num_subsets == 2) ? kAnchor2[partition] : 0u;
    for (u32 i = 0; i < 16; ++i) {
        const u32 subset = (num_subsets == 1) ? 0u : kPart2[partition][i];
        const bool is_anchor = (i == 0) || (num_subsets == 2 && i == anchor2);
        const u32 idx = br.Read(is_anchor ? index_bits - 1 : index_bits);
        const s32 w = weights[idx];
        const u32 e0 = subset * 2;
        const u32 e1 = e0 + 1;
        out_rgba16f[i][0] = Bc6hFinishUnquantize(((64 - w) * r[e0] + w * r[e1] + 32) >> 6, is_signed);
        out_rgba16f[i][1] = Bc6hFinishUnquantize(((64 - w) * g[e0] + w * g[e1] + 32) >> 6, is_signed);
        out_rgba16f[i][2] = Bc6hFinishUnquantize(((64 - w) * b[e0] + w * b[e1] + 32) >> 6, is_signed);
        out_rgba16f[i][3] = 0x3C00; // 1.0 in IEEE 754 binary16
    }
}

struct Bc7ModeInfo {
    u8 subsets;
    u8 partition_bits;
    u8 rotation_bits;
    u8 index_sel_bits;
    u8 color_bits;
    u8 alpha_bits;
    u8 endpoint_pbits;
    u8 shared_pbits;
    u8 index_bits;
    u8 index2_bits;
};

static constexpr Bc7ModeInfo kBc7Modes[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0},
    {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3},
    {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0},
    {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
};

inline u8 ExpandBits(u32 v, u32 bits) noexcept {
    return u8((v << (8u - bits)) | (v >> (2u * bits - 8u)));
}

void DecodeBc7Block(const u8* block, u8 out_rgba[16][4]) noexcept {
    BitReader br(block);
    u32 mode = 0;
    while (mode < 8 && br.Read(1) == 0) {
        ++mode;
    }
    if (mode >= 8) {
        std::memset(out_rgba, 0, 64);
        return;
    }

    const Bc7ModeInfo& m = kBc7Modes[mode];
    const u32 partition = m.partition_bits ? br.Read(m.partition_bits) : 0u;
    const u32 rotation = m.rotation_bits ? br.Read(m.rotation_bits) : 0u;
    const u32 index_sel = m.index_sel_bits ? br.Read(m.index_sel_bits) : 0u;

    const u32 num_ep = u32(m.subsets) * 2u;
    u32 ep[6][4]{};
    for (u32 ch = 0; ch < 3; ++ch) {
        for (u32 e = 0; e < num_ep; ++e) {
            ep[e][ch] = br.Read(m.color_bits);
        }
    }
    if (m.alpha_bits) {
        for (u32 e = 0; e < num_ep; ++e) {
            ep[e][3] = br.Read(m.alpha_bits);
        }
    }

    u32 color_prec = m.color_bits;
    u32 alpha_prec = m.alpha_bits;
    if (m.endpoint_pbits) {
        ++color_prec;
        if (m.alpha_bits) ++alpha_prec;
        for (u32 e = 0; e < num_ep; ++e) {
            const u32 p = br.Read(1);
            for (u32 ch = 0; ch < 3; ++ch) ep[e][ch] = (ep[e][ch] << 1) | p;
            if (m.alpha_bits) ep[e][3] = (ep[e][3] << 1) | p;
        }
    } else if (m.shared_pbits) {
        ++color_prec;
        for (u32 s = 0; s < m.subsets; ++s) {
            const u32 p = br.Read(1);
            for (u32 e = s * 2; e < s * 2 + 2; ++e) {
                for (u32 ch = 0; ch < 3; ++ch) ep[e][ch] = (ep[e][ch] << 1) | p;
            }
        }
    }

    u8 ep8[6][4]{};
    for (u32 e = 0; e < num_ep; ++e) {
        for (u32 ch = 0; ch < 3; ++ch) {
            ep8[e][ch] = ExpandBits(ep[e][ch], color_prec);
        }
        ep8[e][3] = m.alpha_bits ? ExpandBits(ep[e][3], alpha_prec) : 255u;
    }

    const auto weight_table = [](u32 bits) noexcept -> const u8* {
        if (bits == 2) return kWeights2;
        if (bits == 3) return kWeights3;
        return kWeights4;
    };

    u32 idx1[16]{};
    u32 idx2[16]{};
    for (u32 i = 0; i < 16; ++i) {
        bool is_anchor = (i == 0);
        if (m.subsets == 2 && i == kAnchor2[partition]) is_anchor = true;
        if (m.subsets == 3 && (i == kAnchor3_1[partition] || i == kAnchor3_2[partition])) {
            is_anchor = true;
        }
        idx1[i] = br.Read(is_anchor ? m.index_bits - 1u : m.index_bits);
    }
    if (m.index2_bits) {
        for (u32 i = 0; i < 16; ++i) {
            idx2[i] = br.Read(i == 0 ? m.index2_bits - 1u : m.index2_bits);
        }
    }

    const u8* w1 = weight_table(m.index_bits);
    const u8* w2 = m.index2_bits ? weight_table(m.index2_bits) : w1;
    for (u32 i = 0; i < 16; ++i) {
        u32 subset = 0;
        if (m.subsets == 2) subset = kPart2[partition][i];
        else if (m.subsets == 3) subset = kPart3[partition][i];
        const u32 e0 = subset * 2;
        const u32 e1 = e0 + 1;

        const u32 cw = (m.index2_bits && index_sel) ? w2[idx2[i]] : w1[idx1[i]];
        const u32 aw = m.index2_bits ? (index_sel ? w1[idx1[i]] : w2[idx2[i]]) : cw;

        u8 c[4];
        c[0] = InterpolateU8(ep8[e0][0], ep8[e1][0], cw);
        c[1] = InterpolateU8(ep8[e0][1], ep8[e1][1], cw);
        c[2] = InterpolateU8(ep8[e0][2], ep8[e1][2], cw);
        c[3] = InterpolateU8(ep8[e0][3], ep8[e1][3], aw);

        if (rotation == 1) std::swap(c[0], c[3]);
        else if (rotation == 2) std::swap(c[1], c[3]);
        else if (rotation == 3) std::swap(c[2], c[3]);

        out_rgba[i][0] = c[0];
        out_rgba[i][1] = c[1];
        out_rgba[i][2] = c[2];
        out_rgba[i][3] = c[3];
    }
}

} // namespace

bool IsBcFormat(vk::Format format) noexcept {
    return UncompressedFallbackFormat(format) != vk::Format::eUndefined;
}

vk::Format UncompressedFallbackFormat(vk::Format bc_format) noexcept {
    switch (bc_format) {
    case vk::Format::eBc1RgbaUnormBlock:
    case vk::Format::eBc1RgbUnormBlock:
    case vk::Format::eBc2UnormBlock:
    case vk::Format::eBc3UnormBlock:
    case vk::Format::eBc7UnormBlock:
        return vk::Format::eR8G8B8A8Unorm;
    case vk::Format::eBc1RgbaSrgbBlock:
    case vk::Format::eBc1RgbSrgbBlock:
    case vk::Format::eBc2SrgbBlock:
    case vk::Format::eBc3SrgbBlock:
    case vk::Format::eBc7SrgbBlock:
        return vk::Format::eR8G8B8A8Srgb;
    case vk::Format::eBc4UnormBlock:
        return vk::Format::eR8Unorm;
    case vk::Format::eBc4SnormBlock:
        return vk::Format::eR8Snorm;
    case vk::Format::eBc5UnormBlock:
        return vk::Format::eR8G8Unorm;
    case vk::Format::eBc5SnormBlock:
        return vk::Format::eR8G8Snorm;
    case vk::Format::eBc6HUfloatBlock:
    case vk::Format::eBc6HSfloatBlock:
        return vk::Format::eR16G16B16A16Sfloat;
    default:
        return vk::Format::eUndefined;
    }
}

u32 BcBlockBytes(vk::Format bc_format) noexcept {
    switch (bc_format) {
    case vk::Format::eBc1RgbaUnormBlock:
    case vk::Format::eBc1RgbaSrgbBlock:
    case vk::Format::eBc1RgbUnormBlock:
    case vk::Format::eBc1RgbSrgbBlock:
    case vk::Format::eBc4UnormBlock:
    case vk::Format::eBc4SnormBlock:
        return 8u;
    case vk::Format::eBc2UnormBlock:
    case vk::Format::eBc2SrgbBlock:
    case vk::Format::eBc3UnormBlock:
    case vk::Format::eBc3SrgbBlock:
    case vk::Format::eBc5UnormBlock:
    case vk::Format::eBc5SnormBlock:
    case vk::Format::eBc6HUfloatBlock:
    case vk::Format::eBc6HSfloatBlock:
    case vk::Format::eBc7UnormBlock:
    case vk::Format::eBc7SrgbBlock:
        return 16u;
    default:
        return 0u;
    }
}

u32 UncompressedBytesPerPixel(vk::Format bc_format) noexcept {
    switch (UncompressedFallbackFormat(bc_format)) {
    case vk::Format::eR8Unorm:
    case vk::Format::eR8Snorm:
        return 1u;
    case vk::Format::eR8G8Unorm:
    case vk::Format::eR8G8Snorm:
        return 2u;
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
        return 4u;
    case vk::Format::eR16G16B16A16Sfloat:
        return 8u;
    default:
        return 0u;
    }
}

bool UnpackBc6hTwoSubsetEndpoints(const u8* block, s32 out[12], u32* partition) noexcept {
    BitReader br(block);
    u32 mode = br.Read(2);
    if (mode > 1) {
        mode |= br.Read(3) << 2;
    }
    const Bc6hTwoSubsetMode* layout = FindBc6hTwoSubsetMode(mode);
    if (!layout) {
        return false;
    }
    for (u32 i = 0; i < 12; ++i) {
        out[i] = 0;
    }
    for (u32 f = 0; f < layout->num_fields; ++f) {
        const Bc6hField& field = layout->fields[f];
        out[field.endpoint] |= s32(br.Read(field.count)) << field.lsb;
    }
    if (partition) {
        *partition = br.Read(5);
    }
    return true;
}

bool DecompressBcImage2D(vk::Format bc_format, const u8* src, size_t src_bytes, u32 width,
                         u32 height, u32 src_row_blocks, u8* dst, size_t dst_bytes) noexcept {
    const u32 block_bytes = BcBlockBytes(bc_format);
    const u32 bpp = UncompressedBytesPerPixel(bc_format);
    if (!block_bytes || !bpp || !src || !dst || !width || !height) {
        return false;
    }
    const u32 blocks_x = (width + 3u) / 4u;
    const u32 blocks_y = (height + 3u) / 4u;
    const u32 row_blocks = std::max(src_row_blocks, blocks_x);
    const size_t required_src =
        size_t(blocks_y - 1u) * size_t(row_blocks) * block_bytes + size_t(blocks_x) * block_bytes;
    const size_t required_dst = size_t(width) * size_t(height) * bpp;
    if (src_bytes < required_src || dst_bytes < required_dst) {
        return false;
    }

    const size_t dst_row_bytes = size_t(width) * bpp;
    for (u32 by = 0; by < blocks_y; ++by) {
        const u32 y_max = std::min(4u, height - by * 4u);
        for (u32 bx = 0; bx < blocks_x; ++bx) {
            const u32 x_max = std::min(4u, width - bx * 4u);
            const u8* blk = src + (size_t(by) * row_blocks + bx) * block_bytes;

            switch (bc_format) {
            case vk::Format::eBc1RgbaUnormBlock:
            case vk::Format::eBc1RgbaSrgbBlock:
            case vk::Format::eBc1RgbUnormBlock:
            case vk::Format::eBc1RgbSrgbBlock: {
                u8 px[16][4];
                const bool alpha = (bc_format == vk::Format::eBc1RgbaUnormBlock ||
                                    bc_format == vk::Format::eBc1RgbaSrgbBlock);
                DecodeBc1ColorBlock(blk, px, alpha);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 4u,
                                px[py * 4u], x_max * 4u);
                }
                break;
            }
            case vk::Format::eBc2UnormBlock:
            case vk::Format::eBc2SrgbBlock: {
                u8 px[16][4];
                DecodeBc2Block(blk, px);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 4u,
                                px[py * 4u], x_max * 4u);
                }
                break;
            }
            case vk::Format::eBc3UnormBlock:
            case vk::Format::eBc3SrgbBlock: {
                u8 px[16][4];
                DecodeBc3Block(blk, px);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 4u,
                                px[py * 4u], x_max * 4u);
                }
                break;
            }
            case vk::Format::eBc4UnormBlock: {
                u8 px[16];
                DecodeBc4UnormBlock(blk, px);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + bx * 4u, &px[py * 4u], x_max);
                }
                break;
            }
            case vk::Format::eBc4SnormBlock: {
                s8 px[16];
                DecodeBc4SnormBlock(blk, px);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + bx * 4u, &px[py * 4u], x_max);
                }
                break;
            }
            case vk::Format::eBc5UnormBlock: {
                u8 r[16], g[16];
                DecodeBc4UnormBlock(blk, r);
                DecodeBc4UnormBlock(blk + 8, g);
                for (u32 py = 0; py < y_max; ++py) {
                    u8* row = dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 2u;
                    for (u32 px_x = 0; px_x < x_max; ++px_x) {
                        row[px_x * 2u] = r[py * 4u + px_x];
                        row[px_x * 2u + 1u] = g[py * 4u + px_x];
                    }
                }
                break;
            }
            case vk::Format::eBc5SnormBlock: {
                s8 r[16], g[16];
                DecodeBc4SnormBlock(blk, r);
                DecodeBc4SnormBlock(blk + 8, g);
                for (u32 py = 0; py < y_max; ++py) {
                    u8* row = dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 2u;
                    for (u32 px_x = 0; px_x < x_max; ++px_x) {
                        row[px_x * 2u] = static_cast<u8>(r[py * 4u + px_x]);
                        row[px_x * 2u + 1u] = static_cast<u8>(g[py * 4u + px_x]);
                    }
                }
                break;
            }
            case vk::Format::eBc6HUfloatBlock:
            case vk::Format::eBc6HSfloatBlock: {
                u16 px[16][4];
                DecodeBc6hBlock(blk, px, bc_format == vk::Format::eBc6HSfloatBlock);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 8u,
                                px[py * 4u], x_max * 8u);
                }
                break;
            }
            case vk::Format::eBc7UnormBlock:
            case vk::Format::eBc7SrgbBlock: {
                u8 px[16][4];
                DecodeBc7Block(blk, px);
                for (u32 py = 0; py < y_max; ++py) {
                    std::memcpy(dst + (by * 4u + py) * dst_row_bytes + (bx * 4u) * 4u,
                                px[py * 4u], x_max * 4u);
                }
                break;
            }
            default:
                return false;
            }
        }
    }
    return true;
}

} // namespace VideoCore
