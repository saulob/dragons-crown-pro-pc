/* SPDX-License-Identifier: GPL-2.0-or-later
 * Vulkan capability probe: loader, devices, driver, features and extensions against the renderer's profiles
 * (gpu/shim/dcp_vulkan_compat.h). Creates an instance only; no device, no window. */
#ifndef DCP_ANDROID_VULKAN_PROBE_H
#define DCP_ANDROID_VULKAN_PROBE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Writes the full report to `out` and a one-line verdict to `status`. Returns 1 when some device satisfies a
 * renderer profile, 0 when none does, -1 when Vulkan is unavailable. */
int dcp_vulkan_probe(char *out, size_t size, char *status, size_t status_size);

#ifdef __cplusplus
}
#endif
#endif
