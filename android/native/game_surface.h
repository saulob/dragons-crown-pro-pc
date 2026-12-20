// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <android/native_window.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Activity side. Takes its own reference. 0 once the renderer no longer uses a replaced window, -1 after 1.5 s. */
int dcp_game_surface_set(ANativeWindow *window);
void dcp_game_surface_set_visible(int visible);
/* The game screen left or returned to the foreground; offline play pauses while it is away. */
void dcp_game_set_background(int background);
/* The screen's safe area (cutout, rounded corners) in pixels of a width x height view; the overlay's corner panels
 * stay inside it. */
void dcp_game_set_safe_area(int left, int top, int right, int bottom, int width, int height);

/* Renderer side. */
uint32_t dcp_game_surface_generation(void);
/* The published window, referenced until dcp_game_surface_unbind or the next bind; NULL when there is none. */
ANativeWindow *dcp_game_surface_bind(void);
void dcp_game_surface_unbind(void);
int dcp_game_surface_hidden(void);
/* The published window's size in pixels; both 0 without a window. */
void dcp_game_surface_size(int *width, int *height);
enum { DCP_GAME_SURFACE_WAIT_MS = 10000 }; /* what a boot allows its game screen */
/* 1 once a window is published, 0 after timeout_ms or when *cancelled becomes non-zero. */
int dcp_game_surface_wait(int timeout_ms, const volatile int *cancelled);

/* Activity side: the port's own menus (Options, cheats, dialogs), drawn by the video core's overlay and handled on its
 * window thread; without the video core they do nothing. */
enum { DCP_GAME_UI_KEY_OPTIONS = 0, DCP_GAME_UI_KEY_BACK = 1, DCP_GAME_UI_KEY_EXIT_GAME = 2, DCP_GAME_UI_KEY_COMMS_WHEEL = 3 };
/* A finger for those menus: action 0 down, 1 move, 2 up, 3 cancel; x and y are 0..1 of the game surface. */
void dcp_game_ui_finger(int action, int64_t finger, float x, float y);
/* Options opens or closes the Options menu (F1 on the desktop); Back is Escape: it closes a menu or cancels a list.
 * Exit Game is the desktop's exit shortcut; Comms Wheel opens the wheel as its controller shortcut does. */
void dcp_game_ui_key(int key);
/* The game's text dialog: 1, with its prompt and current text, once when the Android keyboard should open. */
int dcp_game_text_request(char *prompt, size_t prompt_size, char *initial, size_t initial_size);
/* The keyboard's answer: the typed text when accepted. */
void dcp_game_text_finish(const char *text, int accepted);

#ifdef __cplusplus
}
#endif
