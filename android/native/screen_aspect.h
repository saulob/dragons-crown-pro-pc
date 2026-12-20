/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DCP_ANDROID_SCREEN_ASPECT_H
#define DCP_ANDROID_SCREEN_ASPECT_H

#include "game_settings_android.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The dcp_aspect_ratios index the game renders at. Only Automatic asks for the game's surface, and waits up to wait_ms for
 * it; 16:9 without one or once *cancelled is non-zero. *surface_missing is 1 when the wait ended without a surface. */
int dcp_android_aspect(const DcpAndroidGameSettings *settings, int wait_ms, const volatile int *cancelled, int *surface_missing);

#ifdef __cplusplus
}
#endif
#endif
