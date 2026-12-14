/* SPDX-License-Identifier: GPL-2.0-or-later
 * The installed game the Android package uses: the desktop launcher's layout, prepared on the device by the
 * installer (install_session.h) in the app's private game folder. */
#ifndef DCP_ANDROID_GAME_IMPORT_H
#define DCP_ANDROID_GAME_IMPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Layout under the app's private game folder, as the desktop launcher's game folder:
 *   prepared/<build>/   the prepared game tree (app0) with its preparation marker
 *   image/<build>/      the boot image: boot.bin, content.bin, image.json */
#define DCP_GAME_IMAGE_DIR "image"
#define DCP_GAME_PREPARED_DIR "prepared"

typedef struct {
    uint64_t image_size, entry, segment_count, reloc_count, import_count, capabilities, module_count, binding_count;
} DcpBootHeader;

/* Reads and validates boot.bin's header and link tables with the loader's parser (src/boot_tables.c). 0 on success,
 * else `error` says why. */
int dcp_boot_header_read(const char *boot_bin, DcpBootHeader *out, char *error, size_t error_size);

typedef enum {
    DCP_GAME_MISSING,     /* no complete build installed */
    DCP_GAME_INVALID,     /* files present but damaged or inconsistent */
    DCP_GAME_UNSUPPORTED, /* not a supported build */
    DCP_GAME_OTHER_BUILD, /* a supported build, but not this phase's target (CUSA10454 1.00 USA) */
    DCP_GAME_TARGET,      /* CUSA10454 1.00 USA, verified */
    DCP_GAME_STORAGE_UNAVAILABLE, /* the volume holding the installation is absent or not this installation */
} DcpGameState;

/* Checks the active installed build with the desktop readiness check (launcher/game_files.cpp, read only) and reads
 * its boot.bin header. Writes a report ending with whether Android can run the build. */
DcpGameState dcp_game_check(const char *game_dir, char *report, size_t report_size);

/* The folder of the active build's boot image. 0 on success. */
int dcp_game_active_image(const char *game_dir, char *out, size_t out_size);

typedef struct {
    char app0[4096];
    char image_dir[4096];
    char build_label[128];
    char title_id[32];
    char savedata_dir[32];
    int is_target;
} DcpActiveGame;

/* Active installed build's prepared/image paths and param.sfo identity. 0 on success. */
int dcp_game_active_info(const char *game_dir, DcpActiveGame *out);

/* The desktop loader's steps on the active installed build, short of running it: parse and validate boot.bin, reserve
 * guest memory, read the image below it, apply image-relative relocations, count the imports and the symbols known
 * for them, protect the segments, check the entry point and allocate a guest stack. Never executes game code.
 * 0 when every step succeeded; the report lists each step and what still blocks running the entry point. */
int dcp_game_load_check(const char *game_dir, char *report, size_t report_size);

/* Loads the installed boot image, binds HLE imports via FEX veneers, initializes linked modules and executes the
 * real game entry point. Writes a structured boot/blocker report into `report`. 0 on clean guest exit(0), else -1. */
int dcp_game_boot(const char *game_dir, char *report, size_t report_size);

/* Requests cooperative cancellation of a running dcp_game_boot from another thread; a save in progress finishes first
 * (bounded). Never blocks the caller. */
void dcp_game_boot_cancel(void);

/* Non-zero while the game may be writing a save. */
int dcp_game_save_busy(void);
/* Non-zero while the game must keep running in the background: an online session or an unsettled save. */
int dcp_game_background_blocked(void);
/* The title menu's Exit Game, or any desktop close request: the cancel's save-aware stop, recorded as Exit Game so the
 * game screen returns to the launcher. Nonzero for the first request. */
int dcp_game_boot_request_exit(void);
/* Nonzero once Exit Game ended (or is ending) the current boot. */
int dcp_game_exit_requested(void);

/* Non-zero once the video core tracks guest pages, so the fault handler asks it first (-Gpu builds). */
int dcp_game_gpu_active(void);

/* The proportional set size the boot heartbeat last measured, in KiB; 0 before the first measurement. */
uint64_t dcp_game_last_pss_kib(void);

/* Async-signal-safe fault annotator for unresolved data-import traps and boot image offsets. */
size_t dcp_game_boot_describe_fault(int sig, void *info, void *context, char *out, size_t size);

#ifdef __cplusplus
}
#endif
#endif
