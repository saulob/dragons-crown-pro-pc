/* SPDX-License-Identifier: GPL-2.0-or-later
 * Real Android game boot engine: loads the installed boot.bin image, binds HLE imports via FEX veneers
 * (guest_host_function) and native bundled modules, sets up guest TLS/filesystem/stack, initializes linked
 * modules and executes the real x86-64 game entry point on FEXCore (or native x86-64 on x86_64 dev builds). */
#define _GNU_SOURCE
#include "game_import.h"

#include "boot_tables.h"
#include "boss_battle_record.h"
#include "dcp_adpf.h"
#include "dcp_android_log.h"
#include "game_patches_android.h"
#include "guest_cpu.h"
#include "runtime.h"
#include "runtime_cheats.h"
#include "runtime_online.h"
#include "startup_phase.h"
#include "touch_absolute.h"
#include "trophies/trophy_runtime.h"
#include "vulkan_probe.h"
#ifdef DCP_ANDROID_GPU
#include "vulkan_driver.h"
#include "dcp_keys.h"
#include "dcpgpu.h"
#include "game_surface.h"
#endif

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define USER_MIN UINT64_C(0x1000000000)
#define LOW_MIN UINT64_C(0x0800000000)
#define MAIN_STACK_BYTES (8u << 20)

typedef struct {
    char *buf;
    size_t size, used;
} Out;

static void say(Out *o, const char *format, ...) {
    if (o->used + 1 >= o->size) return;
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(o->buf + o->used, o->size - o->used, format, args);
    va_end(args);
    if (n < 0) return;
    o->used = (size_t)n >= o->size - o->used ? o->size - 1 : o->used + (size_t)n;
}

static uint64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

typedef enum {
    STOP_NONE = 0,
    STOP_MISSING_IMPORT,
    STOP_GUEST_FAULT,
    STOP_RUNTIME_STOP,
    STOP_GUEST_EXIT,
    STOP_CANCELLED,
    STOP_RETURNED,
} BootStopKind;

typedef struct {
    pthread_mutex_t lock;
    int active;
    int guest_started;
    char phase[128];
    char last_milestone[160];
    char last_gpu_milestone[160];
    uint64_t started_ms;
    uint64_t milestone_ms;

    BootStopKind stop_kind;
    int stop_code;
    char stop_reason[256];
    char stop_thread[40];

    uint32_t missing_id;
    char missing_nid[128];
    char missing_library[64];
    char missing_symbol[128];
    uint64_t caller_rip;
    uint64_t arg0, arg1, arg2;

    uint32_t fault_trap;
    uint32_t fault_error;
    uint64_t fault_rip;
    uint64_t fault_rsp, fault_rbp, fault_rax, fault_rdi, fault_rsi, fault_rdx, fault_rcx;

    unsigned char *image;
    uint64_t image_size;
    unsigned char *data_traps;
    uint64_t page_size;
    uint64_t import_count;
    char (*import_names)[128];
    uint64_t module_count;
    BootModule modules[BOOT_TABLES_MAX_MODULES];
} BootState;

static BootState g_boot = {.lock = PTHREAD_MUTEX_INITIALIZER};
static volatile int g_cancel_flag = 0;
static __thread int g_native_jmp_active = 0;
static __thread sigjmp_buf g_native_jmp;
static volatile int g_gpu_active = 0;

int dcp_game_gpu_active(void) { return g_gpu_active; }

static _Atomic uint64_t g_last_pss_kib;

uint64_t dcp_game_last_pss_kib(void) { return atomic_load_explicit(&g_last_pss_kib, memory_order_relaxed); }

void dcp_record_gpu_milestone(const char *text) {
    if (!text || !text[0]) return;
    snprintf(g_boot.last_gpu_milestone, sizeof(g_boot.last_gpu_milestone), "%s", text);
    dcp_log("GPU milestone: %s", text);
    printf("GPU milestone: %s\n", text);
    fflush(stdout);
}

static void set_milestone(const char *phase, const char *milestone) {
    dcp_startup_phase(phase);
    pthread_mutex_lock(&g_boot.lock);
    if (phase) snprintf(g_boot.phase, sizeof(g_boot.phase), "%s", phase);
    if (milestone) snprintf(g_boot.last_milestone, sizeof(g_boot.last_milestone), "%s", milestone);
    g_boot.milestone_ms = mono_ms();
    pthread_mutex_unlock(&g_boot.lock);
    dcp_log("game boot: [%s] %s", phase ? phase : "", milestone ? milestone : "");
}

static void describe_guest_address(uint64_t addr, char *out, size_t size) {
    if (!g_boot.image || addr < (uint64_t)(uintptr_t)g_boot.image ||
        addr >= (uint64_t)(uintptr_t)g_boot.image + g_boot.image_size) {
        snprintf(out, size, "0x%" PRIx64 " (outside boot image)", addr);
        return;
    }
    const uint64_t offset = addr - (uint64_t)(uintptr_t)g_boot.image;
    for (uint64_t m = 0; m < g_boot.module_count; ++m) {
        if (offset >= g_boot.modules[m].base && offset - g_boot.modules[m].base < g_boot.modules[m].size) {
            snprintf(out, size, "0x%" PRIx64 " (module %" PRIu64 " +0x%" PRIx64 ", image +0x%" PRIx64 ")", addr, m,
                     offset - g_boot.modules[m].base, offset);
            return;
        }
    }
    snprintf(out, size, "0x%" PRIx64 " (eboot +0x%" PRIx64 ")", addr, offset);
}

static void stop_guest_threads(void) {
    g_cancel_flag = 1;
    guest_cpu_halt();
    runtime_equeue_cancel_all();
    runtime_mutex_cancel_all();
}

/* Wakes blocked guest threads until they have left, for at most five seconds; returns those that did not. A thread
 * that never reaches a host call stays: only ending the worker process stops it. */
static size_t drain_guest_threads(void) {
    size_t active = 0;
    for (int attempt = 0; attempt < 100; ++attempt) {
        runtime_thread_counts(NULL, NULL, &active);
        if (!active) break;
        stop_guest_threads();
        usleep(50000);
    }
    return active;
}

static void record_stop_common(BootStopKind kind, const char *reason, int code) {
    pthread_mutex_lock(&g_boot.lock);
    if (g_boot.stop_kind == STOP_NONE) {
        g_boot.stop_kind = kind;
        g_boot.stop_code = code;
        snprintf(g_boot.stop_reason, sizeof(g_boot.stop_reason), "%s", reason ? reason : "");
        const char *tname = runtime_thread_name(NULL);
        snprintf(g_boot.stop_thread, sizeof(g_boot.stop_thread), "%s", tname ? tname : "guest");
    }
    pthread_mutex_unlock(&g_boot.lock);
    stop_guest_threads();
}

/* Never hands control back to the guest. Natively only the main thread has a jump target, so any other guest thread
 * is parked until the worker process exits. */
static void end_guest_thread(void) {
    if (guest_cpu_return_now(0)) return;
    if (g_native_jmp_active) siglongjmp(g_native_jmp, 1);
    if (guest_cpu_backend() != GUEST_CPU_NATIVE) return;
    dcp_log("game boot: parking guest thread '%s'", runtime_thread_name(NULL));
    for (;;) pause();
}

static ABI void unresolved_trap(uint32_t id, uint64_t arg0, uint64_t arg1, uint64_t arg2) {
    uint64_t caller_rip = 0;
    GuestContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    if (guest_context_get(&ctx) && ctx.gpr[GUEST_RSP]) {
        memcpy(&caller_rip, (const void *)(uintptr_t)ctx.gpr[GUEST_RSP], sizeof(caller_rip));
    } else {
        caller_rip = (uint64_t)(uintptr_t)__builtin_return_address(0);
    }

    const char *nid = (g_boot.import_names && id < g_boot.import_count) ? g_boot.import_names[id] : "?";
    const char *hash = strchr(nid, '#');
    const char *lib = hash ? hash + 1 : "?";
    const char *sym = runtime_import_name(nid);

    char caller_desc[160];
    describe_guest_address(caller_rip, caller_desc, sizeof(caller_desc));

    pthread_mutex_lock(&g_boot.lock);
    if (g_boot.stop_kind == STOP_NONE) {
        g_boot.stop_kind = STOP_MISSING_IMPORT;
        g_boot.missing_id = id;
        snprintf(g_boot.missing_nid, sizeof(g_boot.missing_nid), "%s", nid);
        snprintf(g_boot.missing_library, sizeof(g_boot.missing_library), "%s", lib);
        snprintf(g_boot.missing_symbol, sizeof(g_boot.missing_symbol), "%s", sym ? sym : "unknown");
        g_boot.caller_rip = caller_rip;
        g_boot.arg0 = arg0;
        g_boot.arg1 = arg1;
        g_boot.arg2 = arg2;
        g_boot.fault_rip = caller_rip;
        g_boot.fault_rsp = ctx.gpr[GUEST_RSP];
        g_boot.fault_rbp = ctx.gpr[GUEST_RBP];
        g_boot.fault_rax = ctx.gpr[GUEST_RAX];
        g_boot.fault_rdi = arg0;
        g_boot.fault_rsi = arg1;
        g_boot.fault_rdx = arg2;
        snprintf(g_boot.stop_reason, sizeof(g_boot.stop_reason), "unresolved import %s (%s)",
                 sym ? sym : "unknown", nid);
    }
    pthread_mutex_unlock(&g_boot.lock);

    dcp_log("game boot: STOP unresolved import #%u: %s [%s] (%s) called from %s args=(0x%" PRIx64 ", 0x%" PRIx64
            ", 0x%" PRIx64 ")",
            id, sym ? sym : "unknown", lib, nid, caller_desc, arg0, arg1, arg2);
    stop_guest_threads();
    end_guest_thread();
}

static ABI void guest_exit_cb(void) {
    dcp_log("game boot: guest entry returned through exit callback");
    runtime_finalize(NULL);
    record_stop_common(STOP_GUEST_EXIT, "guest entry returned cleanly via exit callback", 0);
    end_guest_thread();
}

static void on_runtime_stop(const char *reason, int code) {
    dcp_log("game boot: runtime stop (%d): %s", code, reason ? reason : "");
    const int is_clean_exit = reason && (strstr(reason, "guest requested exit") || strstr(reason, "guest requested _exit"));
    record_stop_common(is_clean_exit ? STOP_GUEST_EXIT : STOP_RUNTIME_STOP, reason, code);
    if (guest_cpu_backend() == GUEST_CPU_NATIVE) end_guest_thread();
}

static void on_guest_thread_fault(const char *thread_name, uint32_t trap, uint32_t error, uint64_t rip, uint64_t rsp,
                                  uint64_t rbp, uint64_t rax, uint64_t rdi) {
    pthread_mutex_lock(&g_boot.lock);
    if (g_boot.stop_kind == STOP_NONE) {
        g_boot.stop_kind = STOP_GUEST_FAULT;
        snprintf(g_boot.stop_thread, sizeof(g_boot.stop_thread), "%s", thread_name ? thread_name : "guest");
        g_boot.fault_trap = trap;
        g_boot.fault_error = error;
        g_boot.fault_rip = rip;
        g_boot.fault_rsp = rsp;
        g_boot.fault_rbp = rbp;
        g_boot.fault_rax = rax;
        g_boot.fault_rdi = rdi;
        snprintf(g_boot.stop_reason, sizeof(g_boot.stop_reason), "guest exception trap=0x%x error=0x%x on thread '%s'",
                 trap, error, g_boot.stop_thread);
    }
    pthread_mutex_unlock(&g_boot.lock);
    char where[160];
    describe_guest_address(rip, where, sizeof(where));
    dcp_log("game boot: STOP guest fault on '%s' trap=0x%x error=0x%x rip=%s rsp=0x%" PRIx64 " rbp=0x%" PRIx64,
            thread_name ? thread_name : "guest", trap, error, where, rsp, rbp);
    stop_guest_threads();
}

static void guest_code_invalidate_cb(uintptr_t address, uint64_t size) {
    guest_cpu_invalidate_code((uint64_t)address, size);
}

/* Bounded periodic heartbeat (every 5 s, never per-instruction or per-HLE-call). */
typedef struct {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int started;
    int stop;
} Heartbeat;

/* Resident versus reserved memory of this process in MiB: VmSize is address space the guest and the driver reserve,
 * Rss* is what is actually held, Pss the share charged to this process. */
static void log_process_memory(void) {
    static const char *const kKeys[] = {"VmSize", "VmRSS", "RssAnon", "RssFile", "RssShmem"};
    uint64_t kib[5] = {0};
    uint64_t pss_kib = 0;
    FILE *status = fopen("/proc/self/status", "r");
    if (status) {
        char line[160];
        while (fgets(line, sizeof(line), status)) {
            for (size_t i = 0; i < 5; ++i) {
                const size_t n = strlen(kKeys[i]);
                if (strncmp(line, kKeys[i], n) == 0 && line[n] == ':') kib[i] = strtoull(line + n + 1, NULL, 10);
            }
        }
        fclose(status);
    }
    FILE *rollup = fopen("/proc/self/smaps_rollup", "r");
    if (rollup) {
        char line[160];
        while (fgets(line, sizeof(line), rollup)) {
            if (strncmp(line, "Pss:", 4) == 0) pss_kib = strtoull(line + 4, NULL, 10);
        }
        fclose(rollup);
    }
    atomic_store_explicit(&g_last_pss_kib, pss_kib, memory_order_relaxed);
    dcp_log("game boot memory: reserved %" PRIu64 " MiB | resident %" PRIu64 " MiB (anon %" PRIu64 ", file %" PRIu64
            ", shmem %" PRIu64 "), pss %" PRIu64 " MiB",
            kib[0] >> 10, kib[1] >> 10, kib[2] >> 10, kib[3] >> 10, kib[4] >> 10, pss_kib >> 10);
}

static void *heartbeat_main(void *arg) {
    Heartbeat *hb = (Heartbeat *)arg;
    int threads_dumped = 0;
    unsigned beats = 0;
    pthread_mutex_lock(&hb->lock);
    while (!hb->stop) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ts.tv_sec += 5;
        pthread_cond_timedwait(&hb->cond, &hb->lock, &ts);
        if (hb->stop) break;
        pthread_mutex_unlock(&hb->lock);

        size_t t_created = 0, t_exited = 0, t_active = 0;
        size_t f_opens = 0, f_reads = 0, f_missing = 0;
        uint64_t f_bytes = 0;
        runtime_thread_counts(&t_created, &t_exited, &t_active);
        runtime_file_counts(&f_opens, &f_reads, &f_bytes, &f_missing);

        char phase[128], milestone[160];
        int started = 0;
        uint64_t since_ms = 0;
        pthread_mutex_lock(&g_boot.lock);
        snprintf(phase, sizeof(phase), "%s", g_boot.phase);
        snprintf(milestone, sizeof(milestone), "%s", g_boot.last_milestone);
        started = g_boot.guest_started;
        const uint64_t now = mono_ms();
        since_ms = now >= g_boot.milestone_ms ? now - g_boot.milestone_ms : 0;
        pthread_mutex_unlock(&g_boot.lock);
#ifdef DCP_ANDROID_GPU
        if (g_gpu_active) {
            DcpPresentCounts counts;
            dcpgpu_present_counts(&counts);
            DcpGpuDiagCounters gpu_c;
            dcpgpu_diag_counters(&gpu_c);
            char non_black[64];
            if (gpu_c.pixel_diag_enabled) {
                snprintf(non_black, sizeof(non_black), "(guest %" PRIu64 ", final %" PRIu64 ")",
                         gpu_c.guest_non_black_samples, gpu_c.final_non_black_samples);
            } else {
                snprintf(non_black, sizeof(non_black), "off (pixel diagnostics disabled)");
            }
            dcp_log("game boot heartbeat: video: %" PRIu64 " guest flips taken, %" PRIu64 " presented, %" PRIu64
                    " repeats | draws=%" PRIu64 " shaders=%" PRIu64 " pipes=%" PRIu64 " tex=%" PRIu64 " bc=%" PRIu64
                    " non_black=%s",
                    counts.flips, counts.shown, counts.repeats, gpu_c.draw_calls, gpu_c.shaders_translated,
                    gpu_c.pipelines_created, gpu_c.texture_uploads, gpu_c.bc_uploads, non_black);
        }
#endif

        dcp_log("game boot heartbeat: phase='%s', guest_started=%s, threads=%zu active (%zu created), "
                "files=%zu opened / %zu reads (%.1f MiB), last='%s' (%.1f s ago)",
                phase, started ? "yes" : "no", t_active, t_created, f_opens, f_reads,
                (double)f_bytes / (double)(1u << 20), milestone, (double)since_ms / 1000.0);
        if (++beats % 6 == 0) log_process_memory();
        if (!threads_dumped && started && since_ms >= 15000) {
            threads_dumped = 1;
            char summary[768];
            const size_t listed = runtime_thread_dump_summary(summary, sizeof(summary));
            dcp_log("game boot threads (%zu active listed): %s", listed, summary[0] ? summary : "none");
        }

        pthread_mutex_lock(&hb->lock);
    }
    pthread_mutex_unlock(&hb->lock);
    return NULL;
}

static void heartbeat_start(Heartbeat *hb) {
    memset(hb, 0, sizeof(*hb));
    pthread_mutex_init(&hb->lock, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&hb->cond, &attr);
    pthread_condattr_destroy(&attr);
    if (pthread_create(&hb->thread, NULL, heartbeat_main, hb) == 0) hb->started = 1;
}

static void heartbeat_stop(Heartbeat *hb) {
    if (!hb->started) return;
    pthread_mutex_lock(&hb->lock);
    hb->stop = 1;
    pthread_cond_broadcast(&hb->cond);
    pthread_mutex_unlock(&hb->lock);
    pthread_join(hb->thread, NULL);
    hb->started = 0;
}

static int protect_segment(void *p, size_t size, unsigned flags) {
    const int mode = ((flags & 4) ? PROT_READ : 0) | ((flags & 2) ? PROT_WRITE : 0) | ((flags & 1) ? PROT_EXEC : 0);
    return mprotect(p, size, mode);
}

static int mapped_in_segments(const BootSegment *segments, uint64_t count, uint64_t address, uint64_t size) {
    for (uint64_t i = 0; i < count; ++i)
        if (address >= segments[i].address && address - segments[i].address <= segments[i].size &&
            size <= segments[i].size - (address - segments[i].address))
            return 1;
    return 0;
}

static void ensure_dir(const char *path) {
    if (!path || !*path) return;
    mkdir(path, 0755);
}

static void load_content_profile(const char *image_dir, Out *o) {
    char path[4200];
    snprintf(path, sizeof(path), "%s/content.bin", image_dir);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char data[28];
    const int ok = fread(data, 1, sizeof(data), f) == sizeof(data) && fgetc(f) == EOF && !memcmp(data, "DCPCONT1", 8);
    fclose(f);
    if (!ok) {
        say(o, "content profile: invalid content.bin (ignored)\n");
        return;
    }
    uint32_t values[5];
    for (unsigned i = 0; i < 5; ++i) {
        const unsigned char *p = data + 8 + i * 4;
        values[i] = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    runtime_content_configure(values);
    say(o, "content profile: loaded content.bin\n");
}

typedef struct {
    char library[48];
    unsigned resolved_hle;
    unsigned resolved_native;
    unsigned unresolved;
} LibSummary;

static void record_lib_stat(LibSummary *libs, unsigned *count, size_t max_libs, const char *nid, int state) {
    const char *hash = strchr(nid, '#');
    const char *lib = hash ? hash + 1 : "?";
    unsigned at = 0;
    while (at < *count && strcmp(libs[at].library, lib)) ++at;
    if (at == *count && *count < max_libs) {
        snprintf(libs[at].library, sizeof(libs[at].library), "%s", lib);
        libs[at].resolved_hle = libs[at].resolved_native = libs[at].unresolved = 0;
        ++(*count);
    }
    if (at >= *count) return;
    if (state == 1) ++libs[at].resolved_hle;
    else if (state == 2) ++libs[at].resolved_native;
    else ++libs[at].unresolved;
}

#ifdef DCP_ANDROID_GPU
static void note_pixel_diagnostics(const char *key, const char *value, void *user) {
    if (strcmp(key, "pixel_diagnostics") == 0) *(int *)user = value[0] == '1';
}

/* Android apps get no user environment, so the desktop's variable is requested by a dcp.ini line or, for one start,
 * by the launcher's GPU Driver section. */
static int pixel_diagnostics_requested(const char *settings_file) {
    int requested = 0;
    dcp_ini_visit(settings_file, note_pixel_diagnostics, &requested);
    return requested;
}

static void note_quad_list_route(const char *key, const char *value, void *user) {
    if (strcmp(key, "quad_list_route") != 0) return;
    const char **route = user;
    *route = strcmp(value, "geometry") == 0 ? "geometry" : strcmp(value, "triangles") == 0 ? "triangles" : NULL;
}

/* The desktop's DCP_QUAD_LIST_ROUTE: an experimental Vulkan route for quad lists, tessellation unless dcp.ini names
 * geometry or triangles. */
static const char *requested_quad_list_route(const char *settings_file) {
    const char *route = NULL;
    dcp_ini_visit(settings_file, note_quad_list_route, &route);
    return route;
}

static void note_performance_hints(const char *key, const char *value, void *user) {
    if (strcmp(key, "android_performance_hints") == 0) *(int *)user = value[0] == '1';
}

static int performance_hints_requested(const char *settings_file) {
    int requested = 0;
    dcp_ini_visit(settings_file, note_performance_hints, &requested);
    return requested;
}

/* The video core starts once per process, before imports are resolved: its GNM and VideoOut functions are then
 * ordinary host imports behind guest veneers. A Vulkan device it cannot use ends the process with the reason. */
static int start_video_core(const DcpActiveGame *active, const char *user_dir, uint32_t sdk_version, uint32_t features,
                            int surface_wait_ms, Out *o) {
    static int started = 0;
    if (started) {
        say(o, "STOP: the video core already ran in this process; return to the launcher and boot again\n");
        return -1;
    }
    set_milestone("video core", "waiting for the game surface");
    if (!dcp_game_surface_wait(surface_wait_ms, &g_cancel_flag)) {
        say(o, "STOP: no game surface (Boot game must run in the game screen)\n");
        return -1;
    }
    set_milestone("video core", "Android surface acquired; loading the Vulkan driver");
    char driver_error[512] = "";
    char driver_report[2048] = "";
    const int driver_loaded = dcp_vulkan_driver_gipa(driver_error, sizeof(driver_error)) != NULL;
    dcp_vulkan_driver_describe(driver_report, sizeof(driver_report));
    say(o, "%s", driver_report);
    if (!driver_loaded) {
        say(o, "STOP: Vulkan driver: %s\n", driver_error);
        return -1;
    }
    set_milestone("video core", "Vulkan driver loaded; starting Vulkan and GPU memory");
    started = 1;
    static char settings[4300];
    snprintf(settings, sizeof(settings), "%s/dcp.ini", user_dir);
    const char *log_file = dcp_log_path();
    const int once = dcp_vulkan_driver_take_diagnostics_request();
    if ((once || pixel_diagnostics_requested(settings)) && log_file && log_file[0]) {
        setenv("DCP_PIXEL_DIAG", "1", 1);
        say(o, "pixel diagnostics: on (%s); samples stall the GPU and write PNGs\n",
            once ? "requested for this start" : "pixel_diagnostics = 1 in dcp.ini");
        const char *slash = strrchr(log_file, '/');
        if (slash && slash > log_file) {
            char diag_dir[4300];
            const size_t dir_len = (size_t)(slash - log_file);
            if (dir_len + 6 < sizeof(diag_dir)) {
                memcpy(diag_dir, log_file, dir_len);
                memcpy(diag_dir + dir_len, "/diag", 6);
                ensure_dir(diag_dir);
                dcpgpu_set_diag_dir(diag_dir, log_file);
            }
        }
    }
    const char *quad_list_route = requested_quad_list_route(settings);
    if (quad_list_route) {
        setenv("DCP_QUAD_LIST_ROUTE", quad_list_route, 1);
        say(o, "quad lists: %s route (quad_list_route = %s in dcp.ini, experimental)\n", quad_list_route,
            quad_list_route);
    } else {
        unsetenv("DCP_QUAD_LIST_ROUTE");
    }
    dcp_adpf_configure(performance_hints_requested(settings));
    const DcpGpuConfig config = {"Dragon's Crown Pro", active->title_id, user_dir, settings, sdk_version, 0, 1920, 1080,
                                 features, 0};
    dcpgpu_register_kernel();
    g_gpu_active = 1; /* page tracking faults start while the rasterizer registers guest memory */
    if (dcpgpu_init(&config) != 0) {
        const char *detail = dcpgpu_last_error();
        if (detail && detail[0]) {
            say(o, "STOP: video core initialization failed:\n%s\n", detail);
        } else {
            say(o, "STOP: video core initialization failed\n");
        }
        started = 0;
        g_gpu_active = 0;
        return -1;
    }
    say(o, "video core: Vulkan device and presenter ready, %u HLE symbols\n", dcpgpu_symbol_count());
    set_milestone("video core", "Vulkan device, GPU memory and presenter ready");
    return 0;
}
#endif

#ifdef DCP_ANDROID_GPU
/* "Vulkan, <driver name> (<family>)" from dcp_vulkan_driver_identity, or the system driver. */
static const char *graphics_label(char *out, size_t cap) {
    char identity[1024] = "";
    dcp_vulkan_driver_identity(identity, sizeof(identity));
    char family[32] = "", name[160] = "";
    const char *at = strstr(identity, "driver_family=");
    if (at) sscanf(at + 14, "%31[^\n]", family);
    at = strstr(identity, "driver_name=");
    if (at) sscanf(at + 12, "%159[^\n]", name);
    if (!family[0] || !strcmp(family, "system")) snprintf(out, cap, "Vulkan, system driver");
    else snprintf(out, cap, "Vulkan, %s (%s)", name, family);
    return out;
}
#endif

/* One block a tester can compare between builds: what this boot runs and what Android still lacks against desktop. */
static void say_startup_summary(Out *o, const DcpActiveGame *active, const DcpAndroidPatchPlan *plan,
                                const DcpAndroidPatchResult *patches) {
#ifdef DCP_ANDROID_GPU
    char graphics[224];
#endif
    char text[2600];
    snprintf(text, sizeof(text),
             "startup summary:\n"
             "  game: title %s, build %s, profile %s\n"
             "  patches and hooks applied (%u): %s\n"
             "  wanted but unavailable (%u): %s\n"
             "  desktop features not on Android: %s\n"
             "  settings: dcp.ini %s; cheats %s\n"
             "  audio: %s; Direct Touch: %s\n"
             "  saves: savedata/%s\n"
             "  graphics: %s\n"
             "  guest CPU: %s, LZCNT %s",
             active->title_id, plan->known_build ? plan->build_key : "unknown",
             plan->known_build ? plan->build_label : "none", patches->applied,
             patches->applied ? patches->applied_list : "none", patches->unavailable,
             patches->unavailable ? patches->unavailable_list : "none",
             patches->missing_list[0] ? patches->missing_list : "none", plan->settings.file_read ? "read" : "absent, defaults",
             runtime_cheats_available() ? "available" : "unavailable",
#ifdef DCP_AUDIO_AAUDIO
             "AAudio",
#else
             "none",
#endif
             touch_absolute_ready() ? "on" : "off (PS4 Touchpad)", active->savedata_dir,
#ifdef DCP_ANDROID_GPU
             graphics_label(graphics, sizeof(graphics)),
#else
             "none (package without the video core)",
#endif
             guest_cpu_backend_name(), guest_cpu_feature(GUEST_FEATURE_LZCNT) ? "provided" : "MISSING");
    say(o, "%s\n", text);
    dcp_log_block(text);
}

static void emit_graphics_blocker_note(Out *o, const char *library) {
    if (!library) return;
    if (strcmp(library, "libSceVideoOut") && strcmp(library, "libSceGnmDriver")) return;
    char status[256] = "";
    char probe_discard[512] = "";
    dcp_vulkan_probe(probe_discard, sizeof(probe_discard), status, sizeof(status));
#ifdef DCP_ANDROID_GPU
    say(o, "graphics blocker: game reached a %s function the video core does not provide\n", library);
#else
    say(o, "graphics blocker: game reached %s; this package was built without the video core (-Gpu)\n", library);
#endif
    if (status[0]) say(o, "vulkan capability status: %s\n", status);
}

static int run_guest_call(uintptr_t entry, const uint64_t *args, unsigned count, void *stack_top, uint64_t *ret_out) {
    if (guest_cpu_backend() == GUEST_CPU_NATIVE) {
        g_native_jmp_active = 1;
        if (sigsetjmp(g_native_jmp, 1) != 0) {
            g_native_jmp_active = 0;
            return 0;
        }
    }
    const uint64_t ret = guest_call_on_stack(entry, args, count, stack_top);
    g_native_jmp_active = 0;
    if (ret_out) *ret_out = ret;
    GuestFault fault;
    GuestContext ctx;
    if (guest_cpu_take_fault_context(&fault, &ctx)) {
        pthread_mutex_lock(&g_boot.lock);
        if (g_boot.stop_kind == STOP_NONE) {
            g_boot.stop_kind = STOP_GUEST_FAULT;
            snprintf(g_boot.stop_thread, sizeof(g_boot.stop_thread), "main");
            g_boot.fault_trap = fault.trap;
            g_boot.fault_error = fault.error;
            g_boot.fault_rip = fault.rip;
            g_boot.fault_rsp = ctx.gpr[GUEST_RSP];
            g_boot.fault_rbp = ctx.gpr[GUEST_RBP];
            g_boot.fault_rax = ctx.gpr[GUEST_RAX];
            g_boot.fault_rdi = ctx.gpr[GUEST_RDI];
            g_boot.fault_rsi = ctx.gpr[GUEST_RSI];
            g_boot.fault_rdx = ctx.gpr[GUEST_RDX];
            g_boot.fault_rcx = ctx.gpr[GUEST_RCX];
            snprintf(g_boot.stop_reason, sizeof(g_boot.stop_reason), "guest exception trap=0x%x error=0x%x",
                     fault.trap, fault.error);
        }
        pthread_mutex_unlock(&g_boot.lock);
        return 0;
    }
    return g_boot.stop_kind == STOP_NONE;
}

/* A stop lets a save the game is writing finish first, for at most this long. */
#define SAVE_STOP_WAIT_MS 5000
static int g_cancel_pending;
static int g_exit_game;

static void *cancel_after_save(void *arg) {
    (void)arg;
    const uint64_t started = mono_ms();
    int waited = 0;
    while (runtime_savedata_busy() && mono_ms() - started < SAVE_STOP_WAIT_MS) {
        if (!waited) dcp_log("game boot: stop waits for the save in progress");
        waited = 1;
        usleep(20000);
    }
    const int still_busy = runtime_savedata_busy();
    dcp_log("game boot: save shutdown: waited %llu ms, open save writes=%d, %s",
            (unsigned long long)(mono_ms() - started), runtime_file_save_writes(),
            still_busy ? "save still busy; stopping anyway (the next mount restores the previous save)" : "no save in progress");
    runtime_exit_step();
    g_cancel_flag = 1;
    record_stop_common(STOP_CANCELLED,
                       __atomic_load_n(&g_exit_game, __ATOMIC_ACQUIRE) ? "Exit Game chosen on the title screen"
                                                                       : "cancelled by the user",
                       -1);
    __atomic_store_n(&g_cancel_pending, 0, __ATOMIC_RELEASE);
    return NULL;
}

int dcp_game_save_busy(void) { return runtime_savedata_busy(); }

int dcp_game_background_blocked(void) {
#ifdef DCP_ANDROID_GPU
    if (runtime_online_active()) return 1;
#endif
    return runtime_savedata_busy();
}

/* Android's Exit Game: the stop a cancel makes, after any save in progress, instead of the desktop's process exit, so
 * the game screen returns to the launcher. */
int dcp_game_boot_request_exit(void) {
    if (__atomic_exchange_n(&g_exit_game, 1, __ATOMIC_ACQ_REL)) return 0;
    dcp_log("game boot: Exit Game chosen; stopping after any save in progress");
    dcp_game_boot_cancel();
    return 1;
}

int dcp_game_exit_requested(void) { return __atomic_load_n(&g_exit_game, __ATOMIC_ACQUIRE); }

/* Returns at once: the wait for a save runs on its own thread, never on the caller's (the UI thread). */
void dcp_game_boot_cancel(void) {
    if (__atomic_exchange_n(&g_cancel_pending, 1, __ATOMIC_ACQ_REL)) return;
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    const int failed = pthread_create(&thread, &attr, cancel_after_save, NULL);
    pthread_attr_destroy(&attr);
    if (failed) cancel_after_save(NULL);
}

int dcp_game_boot(const char *game_dir, char *report, size_t report_size) {
    static char discard[1];
    Out out = {report && report_size ? report : discard, report && report_size ? report_size : 1, 0};
    Out *o = &out;
    o->buf[0] = 0;

    size_t leftover = 0;
    runtime_thread_counts(NULL, NULL, &leftover);
    if (guest_cpu_halted() && leftover) {
        say(o, "STOP: %zu guest thread(s) of the previous boot are still alive; restart the app\n", leftover);
        return -1;
    }
    guest_cpu_halt_reset();
    g_cancel_flag = 0;
    __atomic_store_n(&g_exit_game, 0, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g_boot.lock);
    memset(&g_boot.active, 0, sizeof(g_boot) - offsetof(BootState, active));
    g_boot.active = 1;
    g_boot.started_ms = mono_ms();
    g_boot.milestone_ms = g_boot.started_ms;
    snprintf(g_boot.phase, sizeof(g_boot.phase), "validating installed build");
    snprintf(g_boot.last_milestone, sizeof(g_boot.last_milestone), "boot requested");
    pthread_mutex_unlock(&g_boot.lock);

    set_milestone("validating installed build", "checking installed game files");
    char check[4096];
    const DcpGameState state = dcp_game_check(game_dir, check, sizeof(check));
    say(o, "%s", check);
    if (state != DCP_GAME_TARGET && state != DCP_GAME_OTHER_BUILD) {
        say(o, state == DCP_GAME_STORAGE_UNAVAILABLE ? "STOP: game storage unavailable\n"
                                                     : "STOP: no valid supported build is installed\n");
        g_boot.active = 0;
        return -1;
    }

    DcpActiveGame active;
    if (dcp_game_active_info(game_dir, &active) != 0) {
        say(o, "STOP: cannot locate active prepared game and boot image paths\n");
        g_boot.active = 0;
        return -1;
    }
    say(o, "active game: %s (title ID %s, savedata %s)\n", active.build_label, active.title_id, active.savedata_dir);

    char user_dir[4200];
    snprintf(user_dir, sizeof(user_dir), "%s/user", game_dir ? game_dir : ".");
    ensure_dir(user_dir);
    char gpu_record[4300];
    snprintf(gpu_record, sizeof(gpu_record), "%s/gpu_runtime.txt", user_dir);
    setenv("DCP_GPU_RUNTIME_RECORD", gpu_record, 1);
    char settings_file[4300];
    snprintf(settings_file, sizeof(settings_file), "%s/dcp.ini", user_dir);
    static DcpAndroidPatchPlan plan;
    dcp_android_patches_plan(active.image_dir, active.app0, settings_file, user_dir, &g_cancel_flag, &plan);
    say(o, "game build: %s%s\n", plan.known_build ? plan.build_key : "unknown",
        plan.known_build ? "" : " (no desktop profile: the shared patches stay off)");

    set_milestone("initializing CPU backend", guest_cpu_backend_name());
    char cpu_error[256] = "";
    if (guest_cpu_init(cpu_error, sizeof(cpu_error)) != 0) {
        say(o, "STOP: guest CPU backend (%s) unavailable: %s\n", guest_cpu_backend_name(), cpu_error);
        g_boot.active = 0;
        return -1;
    }
    say(o, "guest CPU: %s ready\n", guest_cpu_backend_name());

    set_milestone("configuring filesystem and runtime", "mounting /app0 and user storage");
    runtime_file_configure(active.app0, user_dir);
    runtime_savedata_configure(active.savedata_dir);
    runtime_savedata_set_journal(1); /* the process can be killed mid-save; the next mount rolls an unfinished one back */
    trophy_runtime_configure(active.app0, user_dir);
    boss_battle_record_configure(user_dir);
    runtime_dcp_set_neo_mode(plan.render_pro_memory);
    runtime_set_language(1); /* English default */
    runtime_user_login(0);
    load_content_profile(active.image_dir, o);

    set_milestone("reserving guest memory", "preparing compact address range");
    runtime_memory_reserve();
    const uint64_t user_top = runtime_memory_user_top();
    if (runtime_memory_prepare() != 0) {
        say(o, "STOP: guest memory pool unavailable (reserved top 0x%" PRIx64 ")\n", user_top);
        g_boot.active = 0;
        return -1;
    }
    runtime_memory_set_code_invalidate(guest_code_invalidate_cb);
    say(o, "guest memory: 0x%" PRIx64 "-0x%" PRIx64 " (%" PRIu64 " GiB) ready\n", USER_MIN, user_top,
        user_top > USER_MIN ? (user_top - USER_MIN) >> 30 : 0);

    set_milestone("loading boot image", "parsing boot.bin");
    char boot_path[4200];
    snprintf(boot_path, sizeof(boot_path), "%s/boot.bin", active.image_dir);
    FILE *f = fopen(boot_path, "rb");
    if (!f) {
        say(o, "STOP: cannot open %s\n", boot_path);
        g_boot.active = 0;
        return -1;
    }
    const uint64_t page_size = (uint64_t)sysconf(_SC_PAGESIZE);
    BootTables b;
    memset(&b, 0, sizeof(b));
    const char *boot_err = boot_tables_read_header(f, &b);
    if (!boot_err) boot_err = boot_tables_read_tables(f, page_size, &b);
    if (boot_err) {
        say(o, "STOP: boot.bin: %s\n", boot_err);
        fclose(f);
        boot_tables_free(&b);
        g_boot.active = 0;
        return -1;
    }

    runtime_start(b.capabilities);
    const size_t image_bytes = (size_t)((b.size + page_size - 1) & ~(page_size - 1));
    /* Hook stubs sit right after the image, within the rel32 reach of every site. */
    const size_t hook_bytes = (size_t)((plan.stub_bytes + page_size - 1) & ~(page_size - 1));
    unsigned char *image = runtime_low_map(image_bytes + hook_bytes, PROT_READ | PROT_WRITE);
    unsigned char *traps = NULL;
    unsigned char *data_traps = NULL;
    unsigned char *main_stack = NULL;
    unsigned char *params_page = NULL;
    size_t trap_bytes = 0;
    size_t data_trap_bytes = 0;
    int exit_status = -1;

    if (!image) {
        say(o, "STOP: cannot map %" PRIu64 "-byte boot image below guest range\n", b.size);
        fclose(f);
        goto cleanup;
    }
    if (fread(image, 1, (size_t)b.size, f) != b.size || fgetc(f) != EOF) {
        say(o, "STOP: boot.bin image payload truncated or unexpected size\n");
        fclose(f);
        goto cleanup;
    }
    fclose(f);
    f = NULL;

    trap_bytes = (size_t)((((b.import_count + 1) * 32u) + page_size - 1) & ~(page_size - 1));
    data_trap_bytes = (size_t)((b.import_count + 1) * page_size);
    traps = runtime_low_map(trap_bytes, PROT_READ | PROT_WRITE);
    data_traps = runtime_low_map(data_trap_bytes, PROT_NONE);
    if (!traps || !data_traps) {
        say(o, "STOP: cannot allocate import trap tables\n");
        goto cleanup;
    }

    const uintptr_t trap_veneer = guest_host_function((const void *)unresolved_trap, "unresolved_trap");
    if (!trap_veneer) {
        say(o, "STOP: cannot allocate FEX veneer for unresolved import trap\n");
        goto cleanup;
    }
    for (uint64_t i = 0; i < b.import_count; ++i) {
        unsigned char *t = traps + i * 32;
        memset(t, 0xcc, 32);
        const uint32_t idx = (uint32_t)i;
        /* Shift SysV args (rdi, rsi, rdx) -> (rsi, rdx, rcx), load edi = import_id, tail-jump to veneer. */
        t[0] = 0x48; t[1] = 0x89; t[2] = 0xd1; /* mov rcx, rdx */
        t[3] = 0x48; t[4] = 0x89; t[5] = 0xf2; /* mov rdx, rsi */
        t[6] = 0x48; t[7] = 0x89; t[8] = 0xfe; /* mov rsi, rdi */
        t[9] = 0xbf; memcpy(t + 10, &idx, 4);  /* mov edi, idx */
        t[14] = 0x48; t[15] = 0xb8; memcpy(t + 16, &trap_veneer, 8); /* movabs rax, trap_veneer */
        t[24] = 0xff; t[25] = 0xe0;            /* jmp rax */
    }

#ifdef DCP_ANDROID_GPU
    {
        uint64_t sdk = 0;
        if (b.procparam && b.procparam + 24 <= b.size) memcpy(&sdk, image + b.procparam + 16, sizeof(sdk));
        const int surface_wait_ms = plan.surface_missing ? 0 : DCP_GAME_SURFACE_WAIT_MS;
        if (start_video_core(&active, user_dir, (uint32_t)sdk, plan.gpu_features, surface_wait_ms, o) != 0) goto cleanup;
    }
#endif
    set_milestone("resolving imports and relocations", "binding HLE veneers and native modules");
#ifdef DCP_ANDROID_GPU
    dcp_android_check_online_imports(&b);
#endif
    const int native_libc = (b.capabilities & 1) != 0;
    unsigned char *seen_import = calloc(b.import_count ? (size_t)b.import_count : 1, 1);
    LibSummary libs[48];
    unsigned lib_count = 0;
    uint64_t reloc_internal = 0, reloc_hle_fn = 0, reloc_hle_data = 0, reloc_native = 0, reloc_unresolved = 0;

    for (uint64_t i = 0; i < b.reloc_count; ++i) {
        const BootReloc *r = &b.relocs[i];
        uintptr_t value = 0;
        if (r->kind == 0) {
            value = (uintptr_t)image + r->value;
            ++reloc_internal;
        } else {
            const uint64_t id = r->value;
            const char *name = b.names[id];
            const int is_data = r->kind == 2;
            const uintptr_t resolved = runtime_resolve(name, is_data);
            int lib_state = 0;
            if (resolved) {
                if (is_data) {
                    value = resolved + r->addend;
                    ++reloc_hle_data;
                } else {
                    if (r->addend != 0) {
                        say(o, "STOP: function import %s has unsupported non-zero addend %" PRId64 "\n", name,
                            r->addend);
                        free(seen_import);
                        goto cleanup;
                    }
                    const char *sym = runtime_import_name(name);
                    const uintptr_t veneer = guest_host_function((const void *)resolved, sym ? sym : name);
                    if (!veneer) {
                        say(o, "STOP: cannot allocate FEX veneer for %s\n", sym ? sym : name);
                        free(seen_import);
                        goto cleanup;
                    }
                    value = veneer;
                    ++reloc_hle_fn;
                }
                lib_state = 1;
            } else if (native_libc && b.bindings[id]) {
                const uint64_t addr = b.bindings[id];
                if (b.binding_kinds[id] != r->kind ||
                    !mapped_in_segments(b.segments, b.segment_count, addr, (uint64_t)r->addend + 1)) {
                    say(o, "STOP: native export kind/range mismatch for %s\n", name);
                    free(seen_import);
                    goto cleanup;
                }
                value = (uintptr_t)image + addr + r->addend;
                ++reloc_native;
                lib_state = 2;
            } else {
                value = is_data ? (uintptr_t)(data_traps + page_size * id + r->addend)
                                : (uintptr_t)(traps + 32 * id);
                ++reloc_unresolved;
                lib_state = 0;
            }
            if (seen_import && !seen_import[id]) {
                seen_import[id] = 1;
                record_lib_stat(libs, &lib_count, sizeof(libs) / sizeof(*libs), name, lib_state);
            }
        }
        memcpy(image + r->target, &value, 8);
    }
    free(seen_import);

    say(o, "image: %" PRIu64 " bytes at %p (40-bit: %s)\n", b.size, (void *)image,
        (uintptr_t)image + image_bytes <= (UINT64_C(1) << 40) && (uintptr_t)image >= LOW_MIN ? "yes" : "NO");
    say(o, "relocations: %" PRIu64 " internal, %" PRIu64 " HLE function veneers, %" PRIu64 " HLE data, %" PRIu64
           " native module bindings, %" PRIu64 " unresolved trap slots\n",
        reloc_internal, reloc_hle_fn, reloc_hle_data, reloc_native, reloc_unresolved);
    for (unsigned i = 0; i < lib_count; ++i) {
        if (!strcmp(libs[i].library, "libSceGnmDriver") || !strcmp(libs[i].library, "libSceVideoOut")) {
            say(o, "  graphics library %-24s: %u resolved, %u unresolved\n", libs[i].library,
                libs[i].resolved_hle + libs[i].resolved_native, libs[i].unresolved);
            dcp_log("game boot: %s imports: %u resolved, %u unresolved", libs[i].library,
                    libs[i].resolved_hle + libs[i].resolved_native, libs[i].unresolved);
        }
        if (libs[i].unresolved) {
            say(o, "  unresolved library %-24s: %u HLE, %u native, %u unresolved\n", libs[i].library,
                libs[i].resolved_hle, libs[i].resolved_native, libs[i].unresolved);
        }
    }
    dcp_record_gpu_milestone("GNM and VideoOut imports resolved");

    /* The desktop loader's patches and hooks, before the segments are protected. Hook stubs reach their handlers
     * through FEX veneers, and handlers reach game functions through guest_call. */
    unsigned char *const hook_stubs = image + image_bytes;
    guest_hooks_set_handler_address(guest_host_function);
    guest_hooks_set_guest_call(guest_call);
    guest_hooks_set_guest_call_xmm(guest_call_xmm);
    static DcpAndroidPatchResult patches;
    dcp_android_patches_install(&plan, active.app0, active.image_dir, image, b.size, b.entry, b.segments, b.segment_count,
                                hook_stubs, &patches);
    say_startup_summary(o, &active, &plan, &patches);

    if (mprotect(traps, trap_bytes, PROT_READ | PROT_EXEC) != 0) {
        say(o, "STOP: mprotect(traps) failed (errno %d)\n", errno);
        goto cleanup;
    }
    if (mprotect(image, image_bytes, PROT_NONE) != 0) {
        say(o, "STOP: mprotect(image, PROT_NONE) failed (errno %d)\n", errno);
        goto cleanup;
    }
    for (uint64_t i = 0; i < b.segment_count; ++i) {
        const BootSegment *s = &b.segments[i];
        const size_t seg_bytes = (size_t)((s->size + page_size - 1) & ~(page_size - 1));
        if (protect_segment(image + s->address, seg_bytes, (unsigned)s->flags) != 0) {
            say(o, "STOP: mprotect(segment %" PRIu64 ") failed (errno %d)\n", i, errno);
            goto cleanup;
        }
    }
    if (mprotect(hook_stubs, hook_bytes, PROT_READ | PROT_EXEC) != 0) {
        say(o, "STOP: mprotect(hook stubs) failed (errno %d)\n", errno);
        goto cleanup;
    }
    if (!boot_tables_executable(&b, b.entry)) {
        say(o, "STOP: entry +0x%" PRIx64 " is not in an executable segment\n", b.entry);
        goto cleanup;
    }
    for (uint64_t m = 0; m < b.module_count; ++m) {
        if (!boot_tables_executable(&b, b.modules[m].init)) {
            say(o, "STOP: module %" PRIu64 " init +0x%" PRIx64 " is not executable\n", m, b.modules[m].init);
            goto cleanup;
        }
    }
    guest_cpu_invalidate_code((uint64_t)(uintptr_t)image, image_bytes + hook_bytes);
    guest_cpu_invalidate_code((uint64_t)(uintptr_t)traps, trap_bytes);

    pthread_mutex_lock(&g_boot.lock);
    g_boot.image = image;
    g_boot.image_size = b.size;
    g_boot.data_traps = data_traps;
    g_boot.page_size = page_size;
    g_boot.import_count = b.import_count;
    g_boot.import_names = b.names;
    g_boot.module_count = b.module_count;
    memcpy(g_boot.modules, b.modules, sizeof(g_boot.modules));
    pthread_mutex_unlock(&g_boot.lock);

    set_milestone("preparing guest TLS and main stack", "attaching guest main thread");
    if (native_libc) {
        for (uint64_t m = 0; m < b.module_count; ++m) {
            if (b.modules[m].tls_module) {
                runtime_set_module_tls(b.modules[m].tls_module, image + b.modules[m].tls_address,
                                       b.modules[m].tls_filesz, b.modules[m].tls_memsz);
            }
        }
        runtime_set_main_tls(image + b.main_tls[0], b.main_tls[1], b.main_tls[2], b.main_tls[3]);
        runtime_thread_attach_main();
        runtime_set_procparam(b.procparam ? image + b.procparam : NULL);
    }

    main_stack = runtime_low_map(MAIN_STACK_BYTES, PROT_READ | PROT_WRITE);
    params_page = runtime_low_map((size_t)page_size, PROT_READ | PROT_WRITE);
    if (!main_stack || !params_page) {
        say(o, "STOP: cannot allocate guest main stack or process parameters\n");
        goto cleanup;
    }
    mprotect(main_stack, (size_t)page_size, PROT_NONE); /* bottom guard page */
    void *const stack_top = main_stack + MAIN_STACK_BYTES;

    typedef struct {
        uint64_t argc;
        uint64_t argv[2];
        char arg0_str[32];
    } GuestEntryParams;
    GuestEntryParams *params = (GuestEntryParams *)params_page;
    memset(params, 0, sizeof(*params));
    memcpy(params->arg0_str, "/app0/eboot.bin", sizeof("/app0/eboot.bin"));
    params->argc = 1;
    params->argv[0] = (uint64_t)(uintptr_t)params->arg0_str;
    params->argv[1] = 0;

    const uintptr_t exit_veneer = guest_host_function((const void *)guest_exit_cb, "guest_exit");
    if (!exit_veneer) {
        say(o, "STOP: cannot allocate FEX veneer for guest exit callback\n");
        goto cleanup;
    }

    runtime_set_stop_handler(on_runtime_stop);
    runtime_thread_set_fault_handler(on_guest_thread_fault);
    runtime_set_cancel_flag(&g_cancel_flag);

    Heartbeat hb;
    heartbeat_start(&hb);

    int ok = 1;
    if (native_libc) {
        for (uint64_t m = 0; m < b.module_count && ok && !g_cancel_flag; ++m) {
            char msg[128];
            snprintf(msg, sizeof(msg), "starting linked module %" PRIu64 " at +0x%" PRIx64, m, b.modules[m].init);
            set_milestone("linked module initialization", msg);
            pthread_mutex_lock(&g_boot.lock);
            g_boot.guest_started = 1;
            pthread_mutex_unlock(&g_boot.lock);

            const uint64_t init_args[3] = {0, 0, 0};
            uint64_t init_ret = 0;
            ok = run_guest_call((uintptr_t)(image + b.modules[m].init), init_args, 3, stack_top, &init_ret);
            if (!ok) break;
            if ((int32_t)init_ret != 0) {
                snprintf(msg, sizeof(msg), "linked module %" PRIu64 " init returned %d", m, (int32_t)init_ret);
                record_stop_common(STOP_RUNTIME_STOP, msg, (int32_t)init_ret);
                ok = 0;
                break;
            }
            snprintf(msg, sizeof(msg), "linked module %" PRIu64 " initialized cleanly", m);
            set_milestone("linked module initialization", msg);
        }
    }

    if (ok && !g_cancel_flag) {
        char msg[128];
        snprintf(msg, sizeof(msg), "entering game entry point at +0x%" PRIx64, b.entry);
        set_milestone("guest entry point", msg);
        dcp_record_gpu_milestone("Game entry point reached");
        pthread_mutex_lock(&g_boot.lock);
        g_boot.guest_started = 1;
        pthread_mutex_unlock(&g_boot.lock);

        const uint64_t entry_args[2] = {(uint64_t)(uintptr_t)params, (uint64_t)exit_veneer};
        uint64_t entry_ret = 0;
        dcp_adpf_register_current_thread(DCP_ADPF_TICK);
        ok = run_guest_call((uintptr_t)(image + b.entry), entry_args, 2, stack_top, &entry_ret);
        dcp_adpf_unregister_current_thread();
        if (ok && g_boot.stop_kind == STOP_NONE) {
            record_stop_common(STOP_RETURNED, "game entry point returned unexpectedly", (int)entry_ret);
        }
    }

    heartbeat_stop(&hb);
    const size_t stuck = drain_guest_threads();
    char hints[320];
    dcp_adpf_describe(hints, sizeof(hints));
    dcp_adpf_shutdown();
    runtime_set_stop_handler(NULL);
    runtime_thread_set_fault_handler(NULL);
    if (!stuck) runtime_set_cancel_flag(NULL); /* armed while a thread of this boot can still wait */
    guest_cpu_thread_exit();

    size_t t_created = 0, t_exited = 0, t_active = 0;
    size_t f_opens = 0, f_reads = 0, f_missing = 0;
    uint64_t f_bytes = 0;
    runtime_thread_counts(&t_created, &t_exited, &t_active);
    runtime_file_counts(&f_opens, &f_reads, &f_bytes, &f_missing);

    const uint64_t now = mono_ms();
    const double total_s = (double)(now - g_boot.started_ms) / 1000.0;
    const double since_s = (double)(now - g_boot.milestone_ms) / 1000.0;

    say(o, "\n--- game boot summary ---\n");
    say(o, "boot phase: %s\n", g_boot.phase);
    say(o, "guest execution started: %s\n", g_boot.guest_started ? "yes" : "no");
    say(o, "guest threads: %zu active, %zu created, %zu exited\n", t_active, t_created, t_exited);
    say(o, "filesystem: %zu opened, %zu reads (%.2f MiB), %zu not found\n", f_opens, f_reads,
        (double)f_bytes / (double)(1u << 20), f_missing);
    say(o, "last successful milestone: %s (%.1f s ago; total %.1f s)\n", g_boot.last_milestone, since_s, total_s);
    say(o, "%s\n", hints);

    switch (g_boot.stop_kind) {
    case STOP_MISSING_IMPORT: {
        char caller_desc[160];
        describe_guest_address(g_boot.caller_rip, caller_desc, sizeof(caller_desc));
        say(o, "outcome: STOPPED at missing import\n");
        say(o, "missing import: %s\n", g_boot.missing_symbol);
        say(o, "  NID: %s\n", g_boot.missing_nid);
        say(o, "  library: %s\n", g_boot.missing_library);
        say(o, "  guest caller: %s\n", caller_desc);
        say(o, "  arguments: rdi=0x%" PRIx64 " rsi=0x%" PRIx64 " rdx=0x%" PRIx64 "\n", g_boot.arg0, g_boot.arg1,
            g_boot.arg2);
        say(o, "  registers: rip=0x%" PRIx64 " rsp=0x%" PRIx64 " rbp=0x%" PRIx64 " rax=0x%" PRIx64 "\n",
            g_boot.fault_rip, g_boot.fault_rsp, g_boot.fault_rbp, g_boot.fault_rax);
        emit_graphics_blocker_note(o, g_boot.missing_library);
        break;
    }
    case STOP_GUEST_FAULT: {
        char rip_desc[160];
        describe_guest_address(g_boot.fault_rip, rip_desc, sizeof(rip_desc));
        say(o, "outcome: STOPPED at guest exception (%s)\n", g_boot.stop_reason);
        say(o, "  trap=0x%x error=0x%x thread='%s'\n", g_boot.fault_trap, g_boot.fault_error, g_boot.stop_thread);
        say(o, "  guest RIP: %s\n", rip_desc);
        say(o, "  registers: rsp=0x%" PRIx64 " rbp=0x%" PRIx64 " rax=0x%" PRIx64 " rdi=0x%" PRIx64 " rsi=0x%" PRIx64
               " rdx=0x%" PRIx64 " rcx=0x%" PRIx64 "\n",
            g_boot.fault_rsp, g_boot.fault_rbp, g_boot.fault_rax, g_boot.fault_rdi, g_boot.fault_rsi, g_boot.fault_rdx,
            g_boot.fault_rcx);
#ifdef DCP_ANDROID_GPU
        char game_context[192];
        if (runtime_kraken_crash_context(game_context, sizeof(game_context))) say(o, "Crash context: %s\n", game_context);
#endif
        break;
    }
    case STOP_GUEST_EXIT:
        say(o, "outcome: guest exited with status %d (%s)\n", g_boot.stop_code, g_boot.stop_reason);
        exit_status = g_boot.stop_code == 0 ? 0 : -1;
        break;
    case STOP_CANCELLED:
        say(o, "outcome: %s\n", dcp_game_exit_requested() ? "Exit Game" : "cancelled by user");
        break;
    case STOP_RUNTIME_STOP:
    case STOP_RETURNED:
    case STOP_NONE:
        say(o, "outcome: stopped (%s, code %d)\n", g_boot.stop_reason[0] ? g_boot.stop_reason : "unknown",
            g_boot.stop_code);
        break;
    }

    runtime_report();
    runtime_equeue_report();
    fflush(NULL);

cleanup:
    pthread_mutex_lock(&g_boot.lock);
    g_boot.active = 0;
    g_boot.image = NULL;
    g_boot.data_traps = NULL;
    g_boot.import_names = NULL;
    g_boot.import_count = 0;
    pthread_mutex_unlock(&g_boot.lock);
    runtime_memory_set_code_invalidate(NULL);
    /* Wait briefly only if there are no active guest threads before unmapping; worker retirement reclaims everything. */
    size_t remaining_active = 0;
    runtime_thread_counts(NULL, NULL, &remaining_active);
    if (remaining_active == 0) {
        if (params_page) munmap(params_page, (size_t)page_size);
        if (main_stack) munmap(main_stack, MAIN_STACK_BYTES);
        if (data_traps) munmap(data_traps, data_trap_bytes);
        if (traps) munmap(traps, trap_bytes);
        if (image) munmap(image, image_bytes + hook_bytes);
        boot_tables_free(&b);
    }
    return exit_status;
}

/* Async-signal-safe helpers for jni_bridge.cpp OnFault. */
static size_t sig_append(char *out, size_t size, size_t used, const char *s) {
    while (s && *s && used + 1 < size) out[used++] = *s++;
    return used;
}

static size_t sig_hex(char *out, size_t size, size_t used, uint64_t v) {
    static const char kHex[] = "0123456789abcdef";
    char tmp[16];
    size_t n = 0;
    do {
        tmp[n++] = kHex[v & 15];
        v >>= 4;
    } while (v);
    used = sig_append(out, size, used, "0x");
    while (n && used + 1 < size) out[used++] = tmp[--n];
    return used;
}

size_t dcp_game_boot_describe_fault(int sig, void *info_, void *context_, char *out, size_t size) {
    if (!out || size < 2 || !g_boot.active) return 0;
    size_t n = 0;
    n += guest_cpu_signal_describe(sig, info_, context_, out + n, size - n);
    siginfo_t *info = (siginfo_t *)info_;
    if (info && g_boot.data_traps && g_boot.page_size && g_boot.import_count) {
        const uintptr_t addr = (uintptr_t)info->si_addr;
        const uintptr_t base = (uintptr_t)g_boot.data_traps;
        const uintptr_t span = (uintptr_t)(g_boot.import_count * g_boot.page_size);
        if (addr >= base && addr < base + span) {
            const uint64_t id = (uint64_t)((addr - base) / g_boot.page_size);
            const char *nid = g_boot.import_names ? g_boot.import_names[id] : "?";
            n = sig_append(out, size, n, "DCP unresolved data import: ");
            n = sig_append(out, size, n, nid);
            n = sig_append(out, size, n, " offset ");
            n = sig_hex(out, size, n, (uint64_t)((addr - base) % g_boot.page_size));
            n = sig_append(out, size, n, "\n");
        }
    }
    if (g_boot.phase[0]) {
        n = sig_append(out, size, n, "DCP boot phase: ");
        n = sig_append(out, size, n, g_boot.phase);
        n = sig_append(out, size, n, " | last milestone: ");
        n = sig_append(out, size, n, g_boot.last_milestone);
        if (g_boot.last_gpu_milestone[0]) {
            n = sig_append(out, size, n, " | last GPU milestone: ");
            n = sig_append(out, size, n, g_boot.last_gpu_milestone);
        }
        n = sig_append(out, size, n, "\n");
    }
    out[n] = 0;
    return n;
}
