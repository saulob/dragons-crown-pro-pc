// SPDX-License-Identifier: GPL-2.0-or-later
// The one Vulkan driver of a process: every vkGetInstanceProcAddr user (renderer, probe, smoke test) takes it here.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A Turnip package directory with its library and display name, or `error` saying why there is none to load.
 * All strings may be empty. */
typedef struct {
    const char *dir;
    const char *library;
    const char *name;
    const char *error;
} dcp_driver_package;

/* The launcher's selection for this process: request "auto", "turnip" or "system"; the directory holding the
 * libadrenotools hooks; the package bundled with the app and the Adreno generations it is enabled for ("67"); the
 * imported package. Before the first Vulkan use; -1 when the process already loaded a driver from another selection. */
int dcp_vulkan_driver_configure(const char *request, const char *hook_dir, const dcp_driver_package *bundled,
                                const char *bundled_generations, const dcp_driver_package *imported, char *message,
                                size_t cap);
/* Loads the selected driver once and keeps it until the process ends; its vkGetInstanceProcAddr, or NULL with the
 * exact reason. An explicit Turnip selection never falls back to the system driver; Auto does, and says so. */
void *dcp_vulkan_driver_gipa(char *error, size_t cap);
/* Request, GPU facts, choice and load result, one item per line. */
void dcp_vulkan_driver_describe(char *text, size_t cap);
int dcp_vulkan_driver_is_turnip(void);

#ifdef __cplusplus
}
#endif
