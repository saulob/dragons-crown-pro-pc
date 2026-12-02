/* Advanced Camera's two dcp.ini settings, shared by the launcher, the Options menu and the game. */
#ifndef DCP_ADVANCED_CAMERA_SETTINGS_H
#define DCP_ADVANCED_CAMERA_SETTINGS_H

#include <string.h>

#define ADVANCED_CAMERA_MODE_KEY "camera_mode"
#define ADVANCED_CAMERA_ZOOM_KEY "camera_zoom"

enum {
    ADVANCED_CAMERA_ORIGINAL = 0,
    ADVANCED_CAMERA_STABLE,
    ADVANCED_CAMERA_FOLLOW_PLAYER,
    ADVANCED_CAMERA_MODE_COUNT
};

enum {
    ADVANCED_CAMERA_ZOOM_DYNAMIC = 0,
    ADVANCED_CAMERA_ZOOM_50,
    ADVANCED_CAMERA_ZOOM_75,
    ADVANCED_CAMERA_ZOOM_85,
    ADVANCED_CAMERA_ZOOM_100,
    ADVANCED_CAMERA_ZOOM_125,
    ADVANCED_CAMERA_ZOOM_COUNT
};

static inline const char *advanced_camera_mode_key(int mode) {
    static const char *const keys[ADVANCED_CAMERA_MODE_COUNT] = {"original", "stable", "follow_player"};
    return mode >= 0 && mode < ADVANCED_CAMERA_MODE_COUNT ? keys[mode] : keys[0];
}

static inline const char *advanced_camera_mode_label(int mode) {
    static const char *const labels[ADVANCED_CAMERA_MODE_COUNT] = {"Original", "Stable", "Follow Player"};
    return mode >= 0 && mode < ADVANCED_CAMERA_MODE_COUNT ? labels[mode] : labels[0];
}

/* -1 for an unknown value. */
static inline int advanced_camera_mode_from_key(const char *key) {
    for (int mode = 0; key && mode < ADVANCED_CAMERA_MODE_COUNT; ++mode)
        if (!strcmp(key, advanced_camera_mode_key(mode))) return mode;
    return -1;
}

static inline const char *advanced_camera_zoom_key(int zoom) {
    static const char *const keys[ADVANCED_CAMERA_ZOOM_COUNT] = {"dynamic", "50", "75", "85", "100", "125"};
    return zoom >= 0 && zoom < ADVANCED_CAMERA_ZOOM_COUNT ? keys[zoom] : keys[0];
}

static inline const char *advanced_camera_zoom_label(int zoom) {
    static const char *const labels[ADVANCED_CAMERA_ZOOM_COUNT] = {"Dynamic", "50%", "75%", "85%", "100%", "125%"};
    return zoom >= 0 && zoom < ADVANCED_CAMERA_ZOOM_COUNT ? labels[zoom] : labels[0];
}

static inline int advanced_camera_zoom_from_key(const char *key) {
    for (int zoom = 0; key && zoom < ADVANCED_CAMERA_ZOOM_COUNT; ++zoom)
        if (!strcmp(key, advanced_camera_zoom_key(zoom))) return zoom;
    return -1;
}

/* The world scale against the game's lone-player framing; 0 for Dynamic. */
static inline float advanced_camera_zoom_scale(int zoom) {
    static const float scales[ADVANCED_CAMERA_ZOOM_COUNT] = {0.0f, 0.5f, 0.75f, 0.85f, 1.0f, 1.25f};
    return zoom >= 0 && zoom < ADVANCED_CAMERA_ZOOM_COUNT ? scales[zoom] : 0.0f;
}

static inline int advanced_camera_mode_or_default(int mode) {
    return mode >= 0 && mode < ADVANCED_CAMERA_MODE_COUNT ? mode : ADVANCED_CAMERA_ORIGINAL;
}

static inline int advanced_camera_zoom_or_default(int zoom) {
    return zoom >= 0 && zoom < ADVANCED_CAMERA_ZOOM_COUNT ? zoom : ADVANCED_CAMERA_ZOOM_DYNAMIC;
}

#endif
