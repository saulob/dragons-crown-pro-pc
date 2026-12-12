#include "dcp_pad_assign.h"

#include <stdio.h>
#include <string.h>

const char dcp_pad_assign_key[] = "controller_assignments";

static const struct { const char *name, *label; int request; } requests_table[] = {
    {"auto", "Auto (Default)", DCP_PAD_REQUEST_AUTO}, {"player1", "Player 1", 1},   {"player2", "Player 2", 2},
    {"player3", "Player 3", 3},                       {"player4", "Player 4", 4},   {"disabled", "Disabled", DCP_PAD_REQUEST_DISABLED},
};

uint64_t dcp_pad_assign_key_from_guid(const uint8_t *guid, size_t size) {
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; guid && i < size; ++i) hash = (hash ^ guid[i]) * 1099511628211ull;
    return hash ? hash : 1;
}

static int same_name(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b) {
        const char x = (char)(*a >= 'A' && *a <= 'Z' ? *a + 32 : *a), y = (char)(*b >= 'A' && *b <= 'Z' ? *b + 32 : *b);
        if (x != y) return 0;
    }
    return *a == *b;
}

int dcp_pad_request_from_name(const char *name) {
    for (size_t i = 0; name && i < sizeof(requests_table) / sizeof(*requests_table); ++i)
        if (same_name(name, requests_table[i].name)) return requests_table[i].request;
    return -2;
}

const char *dcp_pad_request_name(int request) {
    for (size_t i = 0; i < sizeof(requests_table) / sizeof(*requests_table); ++i)
        if (requests_table[i].request == request) return requests_table[i].name;
    return requests_table[0].name;
}

const char *dcp_pad_request_label(int request) {
    for (size_t i = 0; i < sizeof(requests_table) / sizeof(*requests_table); ++i)
        if (requests_table[i].request == request) return requests_table[i].label;
    return requests_table[0].label;
}

void dcp_pad_assign_key_text(uint64_t key, char text[17]) { snprintf(text, 17, "%016llx", (unsigned long long)key); }

static int parse_key(const char *text, uint64_t *key) {
    uint64_t value = 0;
    for (int i = 0; i < 16; ++i) {
        const char c = text[i];
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return 0;
        value = value << 4 | (uint64_t)digit;
    }
    *key = value;
    return value != 0;
}

int dcp_pad_assign_lookup(const DcpPadRequests *requests, uint64_t key) {
    for (size_t i = 0; i < requests->count; ++i)
        if (requests->entries[i].key == key) return requests->entries[i].request;
    return DCP_PAD_REQUEST_AUTO;
}

int dcp_pad_assign_set(DcpPadRequests *requests, uint64_t key, int request) {
    for (size_t i = 0; i < requests->count; ++i) {
        if (requests->entries[i].key != key) continue;
        if (request == DCP_PAD_REQUEST_AUTO) {
            memmove(&requests->entries[i], &requests->entries[i + 1], (requests->count - i - 1) * sizeof(*requests->entries));
            --requests->count;
        } else {
            requests->entries[i].request = request;
        }
        return 1;
    }
    if (request == DCP_PAD_REQUEST_AUTO) return 1;
    if (requests->count >= DCP_PAD_ASSIGN_MAX) return 0;
    requests->entries[requests->count++] = (DcpPadRequest){key, request};
    return 1;
}

int dcp_pad_assign_parse(const char *value, DcpPadRequests *out) {
    memset(out, 0, sizeof(*out));
    int clean = 1;
    while (value && *value) {
        const char *end = strchr(value, ',');
        const size_t length = end ? (size_t)(end - value) : strlen(value);
        uint64_t key = 0;
        char name[16];
        int request = -2;
        if (length == 0) {
            clean = 0;
        } else if (length > 17 && length < 17 + sizeof(name) && value[16] == ':' && parse_key(value, &key)) {
            memcpy(name, value + 17, length - 17);
            name[length - 17] = 0;
            request = dcp_pad_request_from_name(name);
        }
        if (length != 0 && (request == -2 || request == DCP_PAD_REQUEST_AUTO || dcp_pad_assign_lookup(out, key) != DCP_PAD_REQUEST_AUTO ||
                            !dcp_pad_assign_set(out, key, request)))
            clean = 0;
        value = end ? end + 1 : NULL;
    }
    return clean;
}

size_t dcp_pad_assign_format(const DcpPadRequests *requests, char *text, size_t size) {
    size_t used = 0;
    if (size) text[0] = 0;
    for (size_t i = 0; i < requests->count; ++i) {
        char key[17];
        dcp_pad_assign_key_text(requests->entries[i].key, key);
        const int wrote = snprintf(text + used, size > used ? size - used : 0, "%s%s:%s", i ? "," : "", key,
                                   dcp_pad_request_name(requests->entries[i].request));
        if (wrote < 0 || used + (size_t)wrote >= size) {
            if (size) text[used] = 0;
            return used;
        }
        used += (size_t)wrote;
    }
    return used;
}

void dcp_pad_assign_resolve(const DcpPadRequests *requests, const uint64_t *keys, size_t count, int *resolved) {
    for (size_t i = 0; i < count; ++i) {
        resolved[i] = dcp_pad_assign_lookup(requests, keys[i]);
        if (resolved[i] == DCP_PAD_REQUEST_DISABLED) continue;
        for (size_t j = 0; j < i; ++j)
            if (keys[j] == keys[i]) resolved[i] = DCP_PAD_REQUEST_AUTO;
    }
}
