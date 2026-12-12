/* Which player each controller model plays (desktop Controller Assignment): the saved list, the key that names a model and
 * the rule for identical controllers. The player table that applies it is dcp_pad_owner.h. */
#ifndef DCP_PAD_ASSIGN_H
#define DCP_PAD_ASSIGN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DCP_PAD_ASSIGN_MAX 16
#define DCP_PAD_REQUEST_AUTO 0
#define DCP_PAD_REQUEST_DISABLED (-1)
/* 1 to 4 is that player. */

extern const char dcp_pad_assign_key[]; /* "controller_assignments" in dcp.ini */

typedef struct {
    uint64_t key; /* dcp_pad_assign_key_from_guid */
    int request;  /* never AUTO: Auto controllers are not stored */
} DcpPadRequest;

typedef struct {
    DcpPadRequest entries[DCP_PAD_ASSIGN_MAX];
    size_t count;
} DcpPadRequests;

/* The same for every controller of one model and driver, and across restarts and reconnects. Never 0. */
uint64_t dcp_pad_assign_key_from_guid(const uint8_t *guid, size_t size);

int dcp_pad_request_from_name(const char *name); /* "auto", "player1".."player4", "disabled"; -2 when it is none */
const char *dcp_pad_request_name(int request);
const char *dcp_pad_request_label(int request);

/* "<16 hex digits>:<name>" entries joined by commas. Entries that are not usable are skipped; returns whether none was. */
int dcp_pad_assign_parse(const char *value, DcpPadRequests *out);
size_t dcp_pad_assign_format(const DcpPadRequests *requests, char *text, size_t size);
void dcp_pad_assign_key_text(uint64_t key, char text[17]);

int dcp_pad_assign_lookup(const DcpPadRequests *requests, uint64_t key);
/* Auto removes the entry. False when the list is full. */
int dcp_pad_assign_set(DcpPadRequests *requests, uint64_t key, int request);

/* The request each present controller plays by. Identical controllers (one key) cannot be told apart: Disabled applies to
 * all of them, a player to the first one only, and the others stay Auto. */
void dcp_pad_assign_resolve(const DcpPadRequests *requests, const uint64_t *keys, size_t count, int *resolved);

/* The saved list of the dcp.ini at `path`; empty without one. */
void dcp_pad_assign_load(const char *path, DcpPadRequests *out);

#ifdef __cplusplus
}
#endif

#endif
