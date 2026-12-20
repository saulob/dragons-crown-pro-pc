#ifndef DCP_RUNTIME_H
#define DCP_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#ifdef _WIN32
#include "compat_win.h"
/* No signals on Windows: the exception handler resumes the thread in dcp_longjmp
 * (gpu/shim/dcp_toggles.h uses the same buffer type). */
typedef dcp_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) dcp_setjmp(buffer)
#else
#include <setjmp.h>
#endif
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
#if defined(__x86_64__) || defined(_M_X64)
#define ABI __attribute__((sysv_abi))
#else
#define ABI
#endif
typedef void (ABI *GuestCallback)(void);
typedef void (*RuntimeStopHandler)(const char *reason, int code);
typedef void (*RuntimeGuestFaultHandler)(const char *thread_name, uint32_t trap, uint32_t error, uint64_t rip,
                                         uint64_t rsp, uint64_t rbp, uint64_t rax, uint64_t rdi);
void runtime_set_stop_handler(RuntimeStopHandler handler);
int runtime_stop(const char *reason, int code);
/* What has to reach the disk before the process ends: every orderly exit runs it, a crash does not. */
void runtime_set_exit_step(void (*step)(void));
void runtime_exit_step(void);
void runtime_set_cancel_flag(const volatile int *flag);
int runtime_is_cancelled(void);
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
void runtime_mutex_report(void);
void runtime_mutex_cancel_all(void); /* Android: wakes guest condition waits after a stop */
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
void runtime_thread_counts(size_t *created_out, size_t *exited_out, size_t *active_out);
size_t runtime_thread_dump_summary(char *out, size_t size);
/* What each guest thread is blocked on, for the headless boot report; begin and end do nothing until tracking is on. */
void runtime_thread_track_waits(int enabled);
void runtime_thread_wait_begin(const char *kind, uint64_t object, const void *guest_return);
void runtime_thread_wait_end(void);
void runtime_thread_report_waits(const char *prefix, uintptr_t guest_base, uint64_t guest_size);
void runtime_thread_set_fault_handler(RuntimeGuestFaultHandler handler);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
uintptr_t runtime_fiber_resolve(const char *name);
void runtime_fiber_report(void);
uintptr_t runtime_audio_resolve(const char *name);
void runtime_audio_report(void);
uintptr_t runtime_dcp_resolve(const char *name);
void runtime_dcp_set_neo_mode(int on);
void runtime_set_language(int ps4_language);
void runtime_user_login(int player);
int runtime_user_player(int32_t user);
uintptr_t runtime_font_resolve(const char *name);
/* The accented letters composed into the font atlas, `cell` pixels square; the data must outlive the process's fonts. */
typedef struct { uint32_t code, base; const uint8_t *alpha, *base_alpha; } RuntimeComposedGlyph;
void runtime_font_set_composed_glyphs(const RuntimeComposedGlyph *glyphs, size_t count, int cell);
/* The text is the port's Korean: the European system font set opens Noto Sans KR, so the character messages, which the
 * system font draws, have the Hangul the game's own font lacks. */
void runtime_font_set_korean(int korean);
uintptr_t runtime_eventflag_resolve(const char *name);
/* The dcp.ini whose keyboard bindings the pad reads, once, at the first sample. */
void runtime_pad_set_settings(const char *settings_file);
/* Seeds whether scePadSetVibration reaches the controllers (the Options menu changes it later); the request still succeeds when off. */
void runtime_pad_set_rumble(int enabled);
/* Seeds Nintendo Controls (the Options menu changes it later). */
void runtime_pad_set_nintendo_controls(int enabled);
/* Headless boots: no controller is opened, so nothing pressed on this machine reaches the game. */
void runtime_pad_ignore_gamepads(void);
/* 1 when the slot is Player 1 or has a live gamepad; 0 for a slot the game may drive with AI. */
int runtime_pad_slot_human(int slot);
/* The player (0..3) the controller with this SDL instance id drives, -1 when it has none. */
int runtime_pad_player_of_instance(uint32_t instance);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
void runtime_sema_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
typedef struct { const char *name; void *function; } RuntimeExport;
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
/* NID#libScePosix spelled as NID#libkernel (same contracts); other names unchanged. */
const char *runtime_import_canonical(const char *name, char out[128]);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_equeue_resolve(const char *name);
void runtime_equeue_report(void);
void runtime_equeue_cancel_all(void);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
void runtime_file_report(void);
void runtime_file_counts(size_t *opens_out, size_t *reads_out, uint64_t *bytes_read_out, size_t *missing_out);
/* A second read observer, beside Discord's, for boot traces. */
void runtime_file_set_trace_read_observer(void (*observe)(const char *guest, uint64_t offset, uint64_t size));
/* Guest reads that failed since start. */
uint64_t runtime_file_read_failures(void);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_unmount(const char *guest);
typedef struct {
    uint64_t offset, size;
    const void *data;
} RuntimeFilePatch;
/* The guest sees `guest` as `length` bytes: the host file, zeros past its end, and the patches on top. The patches'
 * data is borrowed and must outlive the process. Before the guest starts only; -1 with nothing registered when the
 * table is full, the path already has one or a patch falls outside `length`. */
int runtime_file_overlay(const char *guest, uint64_t length, const RuntimeFilePatch *patches, size_t count);
/* The patch count of the overlay registered for `guest` (0 with none), its length in `length`, and up to `capacity` of its
 * patches in `out` (may be NULL). */
size_t runtime_file_overlay_describe(const char *guest, uint64_t *length, RuntimeFilePatch *out, size_t capacity);
/* Before the guest starts only: the overlay of `guest` grows to `length` and gains `patches` after its own, so they win
 * where they overlap. -1 and nothing changed when it has none, would shrink or a patch falls outside `length`. */
int runtime_file_overlay_extend(const char *guest, uint64_t length, const RuntimeFilePatch *patches, size_t count);
/* Any time: the registered patch at exactly `offset` and `size` reads `data` from now on (borrowed, like the patches').
 * A read already copying the old data finishes with it, so the old data must stay valid a while. 0, or -1 when there is
 * no such patch. */
int runtime_file_overlay_replace(const char *guest, uint64_t offset, uint64_t size, const void *data);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
/* Called after every successful read with the guest path, the file offset and the size (Discord presence). It runs on
 * the reading thread and must not block. */
void runtime_file_set_read_observer(void (*observe)(const char *guest, uint64_t offset, uint64_t size));
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
#ifndef _WIN32
/* Stacks below 1 TiB with a guard page at the bottom; released stacks are reused. */
void *runtime_stack_acquire(size_t size);
void runtime_stack_release(void *stack, size_t size);
#endif
/* Reserves the PS4 user address range (Windows: as a placeholder). A Linux host whose address space ends below it
 * (39-bit ARM64 kernels) gets the largest reservable lower part instead; guest mappings above that fail. */
void runtime_memory_reserve(void);
/* The largest top in [low, high], low + k * step or high itself, for which fits(top) holds, assuming fits is
 * monotonic (true up to some top, false above it); 0 when fits(low) is false. */
uint64_t runtime_user_top_search(uint64_t low, uint64_t high, uint64_t step, int (*fits)(uint64_t top, void *ctx), void *ctx);
/* Creates the guest memory pool and commits a first page; nonzero when that fails. */
int runtime_memory_prepare(void);
/* End of the guest range this host reserved (the PS4 user range end unless the address space is narrower). */
uint64_t runtime_memory_user_top(void);
uintptr_t runtime_rtc_resolve(const char *name);
const char *runtime_file_user_dir(void);
void runtime_savedata_configure(const char *title);
/* The configured title id, or NULL before one is known. */
const char *runtime_savedata_title(void);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
/* OrbisSaveDataParam (1328 bytes) of a save directory of the current title. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
/* Boss Battle: moves every save operation to a fresh copy of the campaign saves until released; 1 on success. */
int runtime_savedata_isolate(void);
void runtime_savedata_release(void);
int runtime_savedata_isolated(void);
int runtime_savedata_protects(const char *host_path);
/* Before host_path is opened for writing, truncated, renamed or removed: 1 when it is in a save mounted read-write.
 * With the journal on, the file's previous content is recorded first, once per mount. */
int runtime_savedata_before_change(const char *host_path);
/* The save journal: a mount after a stop mid-save restores the files it changed. Off on desktop. */
void runtime_savedata_set_journal(int enabled);
int runtime_savedata_journaling(void);
/* 1 while a save may be in progress: a save file open for writing, or a read-write mount with recent activity. */
int runtime_savedata_busy(void);
/* Save files open for writing, maintained by runtime_file. */
int runtime_file_save_writes(void);
/* Puts every save file still open for writing on disk: the save journal commits only after it. */
void runtime_file_sync_saves(void);
/* The campaign save last mounted outside the Boss Battle copy: its generation (it changes with the save; 0 before any)
 * and names. The marker is the same generation, lock-free, and 0 while isolated. */
unsigned runtime_savedata_campaign(char *title, size_t title_size, char *dir, size_t dir_size);
unsigned runtime_savedata_campaign_marker(void);
/* Called after a campaign save mounted for writing is unmounted with its SAVE0.DAT changed. */
void runtime_savedata_set_campaign_written(void (*sink)(const char *title, const char *dir));
void runtime_thread_attach_host(const char *name);
/* Name of a guest thread handle, or NULL when it is not a live thread. */
const char *runtime_thread_name(void *handle);
uint64_t runtime_memory_flexible_available(void);
/* Optional host notification when guest mappings are unmapped or re-protected (FEX JIT invalidation). */
void runtime_memory_set_code_invalidate(void (*invalidate)(uintptr_t address, uint64_t size));
#endif
