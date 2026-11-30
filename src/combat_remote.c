#include "combat_remote.h"

#include <string.h>

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int combat_remote_key(const char *adventure, uint8_t out[8]) {
    if (!adventure || strlen(adventure) < 16) return 0;
    for (int i = 0; i < 8; ++i) {
        const int high = hex_value(adventure[i * 2]), low = hex_value(adventure[i * 2 + 1]);
        if (high < 0 || low < 0) return 0;
        out[i] = (uint8_t)((high << 4) | low);
    }
    return 1;
}

static void put32(uint8_t *at, uint32_t value) {
    for (int i = 0; i < 4; ++i) at[i] = (uint8_t)(value >> (8 * i));
}

static uint32_t get32(const uint8_t *at) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value |= (uint32_t)at[i] << (8 * i);
    return value;
}

size_t combat_remote_encode(const CombatRemoteSnapshot *snapshot, uint8_t out[COMBAT_REMOTE_SIZE]) {
    if (!snapshot || snapshot->count < 0 || snapshot->count > COMBAT_REMOTE_MAX) return 0;
    out[0] = COMBAT_REMOTE_FORMAT;
    memcpy(out + 1, snapshot->adventure, 8);
    out[9] = snapshot->round;
    out[10] = (uint8_t)snapshot->count;
    size_t at = COMBAT_REMOTE_HEADER;
    for (int i = 0; i < snapshot->count; ++i) {
        const CombatRemoteCharacter *character = &snapshot->characters[i];
        if (character->seat >= 4 || character->klass >= 6) return 0;
        out[at] = character->seat;
        out[at + 1] = character->klass;
        memcpy(out + at + 2, character->identity, COMBAT_REMOTE_IDENTITY);
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric) {
            if (character->totals[metric] > COMBAT_REMOTE_LIMIT) return 0;
            put32(out + at + 2 + COMBAT_REMOTE_IDENTITY + metric * 4, character->totals[metric]);
        }
        at += COMBAT_REMOTE_ENTRY;
    }
    return at;
}

int combat_remote_decode(const uint8_t *data, size_t size, CombatRemoteSnapshot *snapshot) {
    if (!data || !snapshot || size < COMBAT_REMOTE_HEADER || data[0] != COMBAT_REMOTE_FORMAT) return 0;
    const int count = data[10];
    if (count > COMBAT_REMOTE_MAX || size != COMBAT_REMOTE_HEADER + (size_t)count * COMBAT_REMOTE_ENTRY) return 0;
    snapshot->count = count;
    memcpy(snapshot->adventure, data + 1, 8);
    snapshot->round = data[9];
    size_t at = COMBAT_REMOTE_HEADER;
    for (int i = 0; i < count; ++i) {
        CombatRemoteCharacter *character = &snapshot->characters[i];
        character->seat = data[at];
        character->klass = data[at + 1];
        if (character->seat >= 4 || character->klass >= 6) return 0;
        memcpy(character->identity, data + at + 2, COMBAT_REMOTE_IDENTITY);
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric) {
            character->totals[metric] = get32(data + at + 2 + COMBAT_REMOTE_IDENTITY + metric * 4);
            if (character->totals[metric] > COMBAT_REMOTE_LIMIT) return 0;
        }
        at += COMBAT_REMOTE_ENTRY;
    }
    return 1;
}

int combat_remote_same(const CombatRemoteCharacter *a, const CombatRemoteCharacter *b) {
    return a && b && a->seat == b->seat && a->klass == b->klass &&
           !memcmp(a->identity, b->identity, 6) &&
           !memcmp(a->identity + 8, b->identity + 8, COMBAT_REMOTE_IDENTITY - 8);
}

int combat_remote_grows(const CombatRemoteSnapshot *last, const CombatRemoteSnapshot *next) {
    if (!last || !next || last->count < 0 || last->count > COMBAT_REMOTE_MAX || next->count < 0 ||
        next->count > COMBAT_REMOTE_MAX)
        return 0;
    for (int i = 0; i < next->count; ++i) {
        for (int j = 0; j < last->count; ++j) {
            if (!combat_remote_same(&last->characters[j], &next->characters[i])) continue;
            for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric)
                if (next->characters[i].totals[metric] < last->characters[j].totals[metric]) return 0;
        }
    }
    return 1;
}

int combat_remote_merge(uint32_t totals[COMBAT_REMOTE_METRICS], const CombatRemoteCharacter *character) {
    if (!totals || !character) return 0;
    int grew = 0;
    for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric) {
        if (character->totals[metric] > totals[metric]) {
            totals[metric] = character->totals[metric];
            grew = 1;
        }
    }
    return grew;
}

int combat_remote_equal(const CombatRemoteSnapshot *a, const CombatRemoteSnapshot *b) {
    if (!a || !b || a->count != b->count || a->count < 0 || a->count > COMBAT_REMOTE_MAX || a->round != b->round ||
        memcmp(a->adventure, b->adventure, sizeof(a->adventure)))
        return 0;
    for (int i = 0; i < a->count; ++i) {
        if (!combat_remote_same(&a->characters[i], &b->characters[i])) return 0;
        for (int metric = 0; metric < COMBAT_REMOTE_METRICS; ++metric)
            if (a->characters[i].totals[metric] != b->characters[i].totals[metric]) return 0;
    }
    return 1;
}
