/* SPDX-License-Identifier: GPL-2.0-or-later
 * Headless tests of the Android libSceVideoOut port state: handle lifecycle, PS4 error codes, output
 * mode and buffer attribute layouts, and the unresolved functions that must keep stopping the boot. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "runtime.h"
#include "runtime_videoout.h"

#define ORBIS_ERROR_INVALID_VALUE ((int32_t)0x80290001u)
#define ORBIS_ERROR_INVALID_ADDRESS ((int32_t)0x80290002u)
#define ORBIS_ERROR_RESOURCE_BUSY ((int32_t)0x80290009u)
#define ORBIS_ERROR_INVALID_HANDLE ((int32_t)0x8029000Bu)
#define ORBIS_ERROR_UNAVAILABLE_OUTPUT_MODE ((int32_t)0x80290019u)

#define NID_OPEN "Up36PTk687E#libSceVideoOut"
#define NID_CLOSE "uquVH4-Du78#libSceVideoOut"
#define NID_RESOLUTION "6kPnj51T62Y#libSceVideoOut"
#define NID_FLIP_PENDING "zgXifHT9ErY#libSceVideoOut"
#define NID_CAPABILITY "kGVLc3htQE8#libSceVideoOut"
#define NID_OUTPUT_MODE "N1bEoJ4SRw4#libSceVideoOut"
#define NID_MODE_ANY "pjkDsgxli6c#libSceVideoOut"
#define NID_BUFFER_ATTRIBUTE "i6-sR91Wt-4#libSceVideoOut"
#define NID_REGISTER_BUFFERS "w3BY+tAEiQY#libSceVideoOut"

typedef int32_t(ABI *OpenFn)(int32_t, int32_t, int32_t, const void *);
typedef int32_t(ABI *HandleFn)(int32_t);
typedef int32_t(ABI *PointerFn)(int32_t, void *);
typedef int32_t(ABI *OutputModeFn)(int32_t, uint32_t, const uint8_t *, const void *, uint32_t, uint32_t);
typedef void(ABI *ModeAnyFn)(uint8_t *, uint32_t);
typedef void(ABI *BufferAttributeFn)(uint32_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

typedef struct {
    int32_t full_width, full_height, pane_width, pane_height;
    uint64_t refresh_rate;
    float screen_size_in_inch;
    uint16_t flags, reserved0;
    uint32_t reserved1[3];
} ResolutionStatus;

static int failures;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static void *resolve(const char *nid) {
    return (void *)runtime_videoout_resolve(nid);
}

static void test_resolution_table(void) {
    CHECK(resolve(NID_OPEN) != NULL);
    CHECK(resolve(NID_CLOSE) != NULL);
    CHECK(resolve(NID_RESOLUTION) != NULL);
    CHECK(resolve(NID_BUFFER_ATTRIBUTE) != NULL);
    CHECK(resolve(NID_REGISTER_BUFFERS) == NULL);
}

static void test_open_close_lifecycle(void) {
    OpenFn open_port = (OpenFn)resolve(NID_OPEN);
    HandleFn close_port = (HandleFn)resolve(NID_CLOSE);
    CHECK(open_port(0xff, 5, 0, NULL) == ORBIS_ERROR_INVALID_VALUE);
    CHECK(open_port(0xff, 0, 1, NULL) == ORBIS_ERROR_INVALID_VALUE);
    CHECK(close_port(1) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(open_port(0xff, 0, 0, NULL) == 1);
    CHECK(open_port(0xff, 0, 0, NULL) == ORBIS_ERROR_RESOURCE_BUSY);
    CHECK(close_port(1) == 0);
    CHECK(close_port(1) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(open_port(0xff, 0, 0, NULL) == 1);
    CHECK(close_port(1) == 0);
}

static void test_resolution_status(void) {
    OpenFn open_port = (OpenFn)resolve(NID_OPEN);
    HandleFn close_port = (HandleFn)resolve(NID_CLOSE);
    PointerFn status_of = (PointerFn)resolve(NID_RESOLUTION);
    ResolutionStatus status;
    CHECK(status_of(1, &status) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(open_port(0xff, 0, 0, NULL) == 1);
    CHECK(status_of(1, NULL) == ORBIS_ERROR_INVALID_ADDRESS);
    CHECK(status_of(2, &status) == ORBIS_ERROR_INVALID_HANDLE);
    memset(&status, 0, sizeof(status));
    CHECK(status_of(1, &status) == 0);
    CHECK(status.full_width == 1920 && status.full_height == 1080);
    CHECK(status.pane_width == 1920 && status.pane_height == 1080);
    CHECK(status.refresh_rate == 3);
    CHECK(close_port(1) == 0);
}

static void test_output_mode(void) {
    OpenFn open_port = (OpenFn)resolve(NID_OPEN);
    HandleFn close_port = (HandleFn)resolve(NID_CLOSE);
    OutputModeFn configure = (OutputModeFn)resolve(NID_OUTPUT_MODE);
    ModeAnyFn mode_any = (ModeAnyFn)resolve(NID_MODE_ANY);
    uint8_t mode[32];
    const uint32_t mode_size = sizeof(mode);
    mode_any(mode, mode_size);
    CHECK(memcmp(mode, &mode_size, sizeof(mode_size)) == 0);
    CHECK(mode[6] == 0xff);
    CHECK(configure(1, 0, mode, NULL, sizeof(mode), 0) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(open_port(0xff, 0, 0, NULL) == 1);
    CHECK(configure(1, 0, mode, NULL, sizeof(mode), 0) == 0);
    CHECK(configure(1, 1, mode, NULL, sizeof(mode), 0) == ORBIS_ERROR_INVALID_VALUE);
    CHECK(configure(1, 0, NULL, NULL, 0, 0) == ORBIS_ERROR_INVALID_ADDRESS);
    mode[6] = 12;
    CHECK(configure(1, 0, mode, NULL, sizeof(mode), 0) == ORBIS_ERROR_UNAVAILABLE_OUTPUT_MODE);
    mode[6] = 1;
    CHECK(configure(1, 0, mode, NULL, sizeof(mode), 0) == ORBIS_ERROR_INVALID_VALUE);
    CHECK(close_port(1) == 0);
}

static void test_buffer_attribute(void) {
    BufferAttributeFn set_attribute = (BufferAttributeFn)resolve(NID_BUFFER_ATTRIBUTE);
    uint32_t attribute[10];
    memset(attribute, 0xaa, sizeof(attribute));
    set_attribute(attribute, 0x80002200u, 1, 0, 1920, 1080, 1920);
    CHECK(attribute[0] == 0x80002200u);
    CHECK(attribute[1] == 1);
    CHECK(attribute[2] == 0);
    CHECK(attribute[3] == 1920);
    CHECK(attribute[4] == 1080);
    CHECK(attribute[5] == 1920);
    CHECK(attribute[6] == 0);
    CHECK(attribute[7] == 0);
    CHECK(((uint64_t)attribute[8] | ((uint64_t)attribute[9] << 32)) == 0);
}

static void test_flip_pending_and_capability(void) {
    OpenFn open_port = (OpenFn)resolve(NID_OPEN);
    HandleFn close_port = (HandleFn)resolve(NID_CLOSE);
    HandleFn flip_pending = (HandleFn)resolve(NID_FLIP_PENDING);
    PointerFn capability = (PointerFn)resolve(NID_CAPABILITY);
    uint64_t info = ~(uint64_t)0;
    CHECK(flip_pending(1) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(open_port(0xff, 0, 0, NULL) == 1);
    CHECK(flip_pending(1) == 0);
    CHECK(flip_pending(2) == ORBIS_ERROR_INVALID_HANDLE);
    CHECK(capability(1, NULL) == ORBIS_ERROR_INVALID_ADDRESS);
    CHECK(capability(1, &info) == 0);
    CHECK(info == 0);
    CHECK(close_port(1) == 0);
}

int main(void) {
    test_resolution_table();
    test_open_close_lifecycle();
    test_resolution_status();
    test_output_mode();
    test_buffer_attribute();
    test_flip_pending_and_capability();
    if (failures) {
        fprintf(stderr, "runtime VideoOut tests: %d failure(s)\n", failures);
        return 1;
    }
    puts("runtime VideoOut tests: all passed");
    return 0;
}
