// SPDX-License-Identifier: GPL-2.0-or-later
// The one Vulkan driver of a process: every vkGetInstanceProcAddr user (renderer, probe, smoke test) takes it here.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A driver package directory with its library, or `error` saying why there is none to load. `id` is the store's
 * directory name, `family` "turnip", "panvk", "qualcomm" or "other"; `generations` limits a bundled package to those
 * Adreno generations ("67"); `models` names the Mali models its upstream declares; `page_size` is the largest memory
 * page its library loads on (0: not declared). `memory_modes` are the TU_DEBUG rendering modes it accepts,
 * `sysmem_gpus`, `experimental_gpus` and `auto_gpus` (the models Automatic loads it for) Adreno models ("830"). All
 * strings may be empty. */
typedef struct {
    const char *dir;
    const char *library;
    const char *name;
    const char *error;
    const char *id;
    const char *family;
    const char *generations;
    int min_api;
    const char *version;
    const char *library_sha256;
    long page_size;
    const char *models;
    const char *memory_modes;
    const char *sysmem_gpus;
    const char *experimental_gpus;
    const char *auto_gpus;
} dcp_driver_package;

/* The launcher's selection for this process. `request` is "auto", "system", "turnip", "turnip-legacy", "custom" or
 * "extra" (a bundled driver the player chose by hand, in `extra`); `hook_dir` holds the libadrenotools hooks;
 * `health_dir` receives the start record of a package load (empty: none); `blocked` lists, one per line, the driver
 * keys that failed at an earlier start; under "auto", a non-empty `recommendation` says why `extra` is the driver
 * recommended for this exact device; `memory_mode` is the player's "sysmem" or "gmem" (empty: Automatic). */
typedef struct {
    const char *request;
    const char *hook_dir;
    const char *health_dir;
    const char *blocked;
    dcp_driver_package bundled;
    dcp_driver_package legacy;
    dcp_driver_package custom;
    dcp_driver_package extra;
    const char *recommendation;
    const char *memory_mode;
} dcp_driver_selection;

/* Before the first Vulkan use; -1 when the process already loaded a driver from another selection. */
int dcp_vulkan_driver_configure(const dcp_driver_selection *selection, char *message, size_t cap);
/* Loads the selected driver once and keeps it until the process ends; its vkGetInstanceProcAddr, or NULL with the
 * exact reason. An explicit selection never falls back to the system driver; Auto does, and says so. */
void *dcp_vulkan_driver_gipa(char *error, size_t cap);
/* Request, GPU facts, choice and load result, one item per line. */
void dcp_vulkan_driver_describe(char *text, size_t cap);
/* The loaded driver is Mesa Turnip (bundled, legacy, chosen by hand or imported). */
int dcp_vulkan_driver_is_turnip(void);
/* key=value lines: driver_key, driver_source, driver_family, driver_name, driver_request, driver_reason and, after a
 * recovery, driver_recovery=1. Describes the choice before the load and the loaded driver after it. */
void dcp_vulkan_driver_identity(char *text, size_t cap);
/* The renderer created its logical device on the loaded driver: advances the start record and keeps the GPU's Vulkan
 * vendor id, device id and name for the model checks of later starts. */
void dcp_vulkan_driver_device_ready(unsigned vendor_id, unsigned device_id, const char *device_name);
/* The GPU library is ending the process (status 23). Before any presented frame, the start record of a loaded package
 * becomes stage=fatal, so the launcher blocks that package until the player retries it. Never waits for the driver
 * lock: it runs on the stopping thread. */
void dcp_vulkan_driver_fatal_stop(const char *what, unsigned long long frames_shown);

/* What the shader and pipeline caches of this process are keyed on: the loaded driver's key ("system" after a fallback),
 * its package version and library SHA-256 (empty for the system driver). */
typedef struct {
    char key[128];
    char version[64];
    char library_sha256[72];
} dcp_driver_cache_identity;
void dcp_vulkan_driver_cache_identity(dcp_driver_cache_identity *out);
/* 1 once after the player asked for graphics diagnostics at the next game start; the request is consumed. */
int dcp_vulkan_driver_take_diagnostics_request(void);

typedef struct {
    int api_level;
    int kgsl;
    unsigned chip_id;
    int adreno_generation;
    int mali;
    int drm_render_node;
    int hooks_ready;
    long page_size;
    unsigned gpu_vendor_id;
    unsigned gpu_device_id;
    char gpu_name[128];
} dcp_driver_device;
/* What the policy knows about this device's GPU. */
void dcp_vulkan_driver_device(dcp_driver_device *out);
/* The Adreno model (830) of this device before any driver loads: the KGSL chip id, else the Vulkan name kept in
 * `health_dir` by an earlier start; 0 when unknown. */
int dcp_vulkan_driver_adreno_model(const char *health_dir);

#ifdef __cplusplus
}
#endif
