/* Keyboard Player: which game player the desktop keyboard plays, saved in dcp.ini. Auto shares player 1 with the first
 * controller and reserves nothing; Player N reserves slot N for the keyboard while another slot is free; Disabled removes the
 * keyboard from gameplay only. Android does not use it. */
#ifndef DCP_KEYBOARD_PLAYER_H
#define DCP_KEYBOARD_PLAYER_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DCP_KEYBOARD_PLAYER_AUTO,
    DCP_KEYBOARD_PLAYER_1,
    DCP_KEYBOARD_PLAYER_2,
    DCP_KEYBOARD_PLAYER_3,
    DCP_KEYBOARD_PLAYER_4,
    DCP_KEYBOARD_PLAYER_DISABLED,
    DCP_KEYBOARD_PLAYER_COUNT
} DcpKeyboardPlayer;

extern const char *const dcp_keyboard_player_key;

int dcp_keyboard_player_from_name(const char *name); /* "auto", "1".."4", "disabled" (case-insensitive); -1 when unknown */
const char *dcp_keyboard_player_name(int setting);   /* the saved name; "auto" for a number that is no setting */
const char *dcp_keyboard_player_label(int setting);  /* "Auto (Default)", "Player 1".."Player 4", "Disabled" */
/* The slot (0-3) the keyboard plays; -1 when Disabled. */
int dcp_keyboard_player_slot(int setting);
/* The slot controllers leave to the keyboard while another is free; -1 for Auto and Disabled. */
int dcp_keyboard_player_reserved_slot(int setting);
/* The setting saved in the dcp.ini at `path`; Auto for a missing file, line or unusable value. */
int dcp_keyboard_player_load(const char *path);

#ifdef __cplusplus
}
#endif

#endif
