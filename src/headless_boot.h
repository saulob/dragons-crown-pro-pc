/* The headless boot (--headless): what the boot asks for and reads, where it stops, and a bounded run that ends at the
 * title. Used by the boot tests in tools/test.ps1; a normal run never starts it. */
#ifndef DCP_HEADLESS_BOOT_H
#define DCP_HEADLESS_BOOT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Indexes the archives of `app0` and starts following the boot's resource requests, archive reads and thread waits.
 * Every line it prints starts with `prefix`. `image` is the loaded guest image. */
void boot_trace_start(const char *prefix, const char *app0, const void *image, uint64_t size);
/* Prints where the boot is: milestones, files, the last archive entry read, loads in flight, renderer counts and what
 * each guest thread waits on. */
void boot_trace_report(const char *why);

/* A windowed boot: follows it quietly until the title, then stops following. If the window is closed before the title,
 * prints the boot_trace_report as "Startup stall" lines; nothing is printed otherwise. */
void startup_stall_watch(const void *image, uint64_t size);

/* Ends the process at the title (exit 0) or after `timeout_seconds` without it (exit 3), each with boot_trace_report. */
void headless_boot_watch(unsigned timeout_seconds);

/* Serves every block-patched archive of `app0` to the guest as it was before the patch (cpk_patch.h), nothing written.
 * Returns how many, or -1 with `error` set when one cannot be. Before the guest starts only. */
int headless_boot_original_archives(const char *app0, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif
