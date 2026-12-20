/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "screen_aspect.h"

#include "dcp_resolution.h"
#include "game_surface.h"

int dcp_android_aspect(const DcpAndroidGameSettings *settings, int wait_ms, const volatile int *cancelled, int *surface_missing) {
    *surface_missing = 0;
    if (!settings->aspect_auto) return settings->aspect_ratio;
    int width = 0, height = 0;
    if (dcp_game_surface_wait(wait_ms, cancelled)) dcp_game_surface_size(&width, &height);
    else *surface_missing = 1;
    return dcp_aspect_resolve(DCP_ASPECT_AUTO_KEY, width, height);
}
