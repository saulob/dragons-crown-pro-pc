/* SPDX-License-Identifier: GPL-2.0-or-later
 * libSceVideoOut port state for the Android runtime. Frame presentation, buffer registration, flips, events and vblank
 * need the Android presenter and the GNM command path. They stay unresolved, so reaching one stops the boot with its
 * name instead of returning a success value. Ported from shadPS4 gpu/shadps4/core/libraries/videoout (GPL-2.0-or-later). */
#include <stdio.h>
#include <string.h>

#include "runtime.h"
#include "runtime_videoout.h"

#define VO_OK 0
#define VO_ERROR_INVALID_VALUE ((int32_t)0x80290001u)
#define VO_ERROR_INVALID_ADDRESS ((int32_t)0x80290002u)
#define VO_ERROR_RESOURCE_BUSY ((int32_t)0x80290009u)
#define VO_ERROR_INVALID_HANDLE ((int32_t)0x8029000Bu)
#define VO_ERROR_UNAVAILABLE_OUTPUT_MODE ((int32_t)0x80290019u)

#define VO_MAIN_BUS 0
#define VO_MAIN_HANDLE 1
#define VO_DISPLAY_WIDTH 1920
#define VO_DISPLAY_HEIGHT 1080
#define VO_REFRESH_RATE_59_94HZ 3u
#define VO_BUFFER_OPTION_NONE 0
#define VO_MODE_COLORIMETRY_OFFSET 6
#define VO_COLORIMETRY_BT2020_PQ 12
#define VO_COLORIMETRY_ANY 0xFF

typedef struct {
    int32_t full_width, full_height, pane_width, pane_height;
    uint64_t refresh_rate;
    float screen_size_in_inch;
    uint16_t flags, reserved0;
    uint32_t reserved1[3];
} VideoOutResolutionStatus;

typedef struct {
    uint32_t pixel_format;
    int32_t tiling_mode;
    int32_t aspect_ratio;
    uint32_t width, height, pitch_in_pixel, option, reserved0;
    uint64_t reserved1;
} VideoOutBufferAttribute;

typedef struct {
    uint64_t capability;
} VideoOutDeviceCapabilityInfo;

static struct {
    int open;
    VideoOutResolutionStatus resolution;
} main_port;

static int port_open(int32_t handle) {
    return main_port.open && handle == VO_MAIN_HANDLE;
}

static ABI int32_t vo_open(int32_t user_id, int32_t bus_type, int32_t index, const void *param) {
    (void)user_id;
    (void)param;
    if (bus_type != VO_MAIN_BUS || index != 0) return VO_ERROR_INVALID_VALUE;
    if (main_port.open) return VO_ERROR_RESOURCE_BUSY;
    memset(&main_port, 0, sizeof(main_port));
    main_port.open = 1;
    main_port.resolution.full_width = VO_DISPLAY_WIDTH;
    main_port.resolution.full_height = VO_DISPLAY_HEIGHT;
    main_port.resolution.pane_width = VO_DISPLAY_WIDTH;
    main_port.resolution.pane_height = VO_DISPLAY_HEIGHT;
    main_port.resolution.refresh_rate = VO_REFRESH_RATE_59_94HZ;
    main_port.resolution.screen_size_in_inch = 50.0f;
    printf("Runtime: VideoOut opened: handle %d, %dx%d, 59.94 Hz (port state only; no presenter attached)\n",
           VO_MAIN_HANDLE, VO_DISPLAY_WIDTH, VO_DISPLAY_HEIGHT);
    return VO_MAIN_HANDLE;
}

static ABI int32_t vo_close(int32_t handle) {
    if (!port_open(handle)) return VO_ERROR_INVALID_HANDLE;
    main_port.open = 0;
    printf("Runtime: VideoOut closed: handle %d\n", handle);
    return VO_OK;
}

static ABI int32_t vo_get_resolution_status(int32_t handle, VideoOutResolutionStatus *status) {
    if (!port_open(handle)) return VO_ERROR_INVALID_HANDLE;
    if (!status) return VO_ERROR_INVALID_ADDRESS;
    *status = main_port.resolution;
    return VO_OK;
}

/* No flip can be queued: sceVideoOutSubmitFlip is unresolved, so no flip is ever pending. */
static ABI int32_t vo_is_flip_pending(int32_t handle) {
    return port_open(handle) ? 0 : VO_ERROR_INVALID_HANDLE;
}

/* No HDR output path exists yet, so no capability is reported. */
static ABI int32_t vo_get_device_capability_info(int32_t handle, VideoOutDeviceCapabilityInfo *info) {
    if (!port_open(handle)) return VO_ERROR_INVALID_HANDLE;
    if (!info) return VO_ERROR_INVALID_ADDRESS;
    info->capability = 0;
    return VO_OK;
}

static ABI void vo_set_buffer_attribute(VideoOutBufferAttribute *attribute, uint32_t pixel_format, uint32_t tiling_mode,
                                        uint32_t aspect_ratio, uint32_t width, uint32_t height,
                                        uint32_t pitch_in_pixel) {
    if (!attribute) return;
    memset(attribute, 0, sizeof(*attribute));
    attribute->pixel_format = pixel_format;
    attribute->tiling_mode = (int32_t)tiling_mode;
    attribute->aspect_ratio = (int32_t)aspect_ratio;
    attribute->width = width;
    attribute->height = height;
    attribute->pitch_in_pixel = pitch_in_pixel;
    attribute->option = VO_BUFFER_OPTION_NONE;
}

/* Only the standard colour output is available: HDR needs a presenter that can show BT.2020 PQ. */
static ABI int32_t vo_configure_output_mode(int32_t handle, uint32_t reserved, const uint8_t *mode, const void *options,
                                            uint32_t size_mode, uint32_t size_options) {
    (void)options;
    (void)size_mode;
    (void)size_options;
    if (!port_open(handle)) return VO_ERROR_INVALID_HANDLE;
    if (reserved != 0) return VO_ERROR_INVALID_VALUE;
    if (!mode) return VO_ERROR_INVALID_ADDRESS;
    const uint8_t colorimetry = mode[VO_MODE_COLORIMETRY_OFFSET];
    if (colorimetry == VO_COLORIMETRY_ANY) return VO_OK;
    if (colorimetry == VO_COLORIMETRY_BT2020_PQ) return VO_ERROR_UNAVAILABLE_OUTPUT_MODE;
    return VO_ERROR_INVALID_VALUE;
}

static ABI void vo_mode_set_any(uint8_t *mode, uint32_t size) {
    if (!mode || size < sizeof(uint32_t)) return;
    memset(mode, 0xff, size);
    memcpy(mode, &size, sizeof(size));
}

static const RuntimeExport exports[] = {
    {"sceVideoOutOpen", vo_open},
    {"sceVideoOutClose", vo_close},
    {"sceVideoOutGetResolutionStatus", vo_get_resolution_status},
    {"sceVideoOutIsFlipPending", vo_is_flip_pending},
    {"sceVideoOutGetDeviceCapabilityInfo_", vo_get_device_capability_info},
    {"sceVideoOutSetBufferAttribute", vo_set_buffer_attribute},
    {"sceVideoOutConfigureOutputMode_", vo_configure_output_mode},
    {"sceVideoOutModeSetAny_", vo_mode_set_any},
};

uintptr_t runtime_videoout_resolve(const char *name) {
    return RUNTIME_LOOKUP(exports, name);
}
