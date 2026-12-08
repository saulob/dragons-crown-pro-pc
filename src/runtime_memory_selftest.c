/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime_memory_selftest.h"

#include "guest_cpu.h"
#include "runtime.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
int runtime_memory_selftest_run(char *report, size_t report_size, MemorySelfTestSummary *summary,
                                MemorySelfTestResolve resolve, MemorySelfTestProgress progress, int guest_cpu) {
    (void)resolve; (void)progress; (void)guest_cpu;
    if (summary) *summary = (MemorySelfTestSummary){0, 0, 1};
    if (report && report_size) snprintf(report, report_size, "SKIP  memory self-test: Linux and Android only\n");
    return 0;
}
#else
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define GUEST_PAGE UINT64_C(16384)
#define USER_MIN UINT64_C(0x1000000000)
#define LOW_MIN UINT64_C(0x0800000000)
#define CPU_READ 1
#define CPU_RW 3
#define CPU_RWX 7
#define FIXED 0x10
#define NO_OVERWRITE 0x80

typedef uint64_t (ABI *DirectSize)(void);
typedef int32_t (ABI *Allocate)(int64_t low, int64_t high, uint64_t size, uint64_t alignment, int type, int64_t *out);
typedef int32_t (ABI *MapDirect)(void **address, uint64_t size, int prot, int flags, int64_t physical, uint64_t alignment);
typedef int32_t (ABI *Release)(uint64_t start, uint64_t size);
typedef int32_t (ABI *Unmap)(void *address, uint64_t size);
typedef int32_t (ABI *MapFlexible)(void **address, uint64_t size, int prot, int flags, const char *name);

typedef struct {
    char *buf;
    size_t size, used;
    MemorySelfTestSummary *summary;
    MemorySelfTestProgress progress;
    const char *step;
    struct timespec started;
} Report;

static double elapsed_ms(const struct timespec *since) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)(now.tv_sec - since->tv_sec) * 1000.0 + (double)(now.tv_nsec - since->tv_nsec) / 1e6;
}

static void progress(Report *r, const char *format, va_list args) {
    if (!r->progress) return;
    char text[512];
    vsnprintf(text, sizeof(text), format, args);
    r->progress(text);
}

/* Logged before the step runs, so a step that never returns is named in the log. */
__attribute__((format(printf, 3, 4))) static void begin(Report *r, const char *name, const char *format, ...) {
    r->step = name;
    clock_gettime(CLOCK_MONOTONIC, &r->started);
    if (!r->progress) return;
    char detail[400], text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(detail, sizeof(detail), format, args);
    va_end(args);
    snprintf(text, sizeof(text), "BEGIN %s: %s", name, detail);
    r->progress(text);
}

__attribute__((format(printf, 2, 3))) static void note(Report *r, const char *format, ...) {
    va_list args;
    va_start(args, format);
    progress(r, format, args);
    va_end(args);
}

__attribute__((format(printf, 4, 5))) static void line(Report *r, const char *kind, const char *name, const char *format, ...) {
    if (!strcmp(kind, "PASS")) ++r->summary->passed;
    else if (!strcmp(kind, "FAIL")) ++r->summary->failed;
    else if (!strcmp(kind, "SKIP")) ++r->summary->skipped;
    char detail[400], text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(detail, sizeof(detail), format, args);
    va_end(args);
    if (r->step)
        snprintf(text, sizeof(text), "%-4s  %s: %s (%.1f ms)", kind, name, detail, elapsed_ms(&r->started));
    else
        snprintf(text, sizeof(text), "%-4s  %s: %s", kind, name, detail);
    if (r->progress) r->progress(text);
    if (r->used + 1 >= r->size) return;
    const int n = snprintf(r->buf + r->used, r->size - r->used, "%s\n", text);
    r->used = n < 0 || (size_t)n >= r->size - r->used ? r->size - 1 : r->used + (size_t)n;
}

#define CHECK(r, ok, name, ...) line((r), (ok) ? "PASS" : "FAIL", (name), __VA_ARGS__)

/* /proc/self/maps: the permissions of the mapping holding `address` ("" when none), and how many mappings
 * intersect [low, high). */
static void maps_at(uintptr_t address, char perms_out[8]) {
    perms_out[0] = 0;
    FILE *maps = fopen("/proc/self/maps", "r");
    char text[512];
    while (maps && fgets(text, sizeof(text), maps)) {
        unsigned long start, end;
        char perms[8];
        if (sscanf(text, "%lx-%lx %7s", &start, &end, perms) == 3 && address >= start && address < end) {
            snprintf(perms_out, 8, "%s", perms);
            break;
        }
    }
    if (maps) fclose(maps);
}

static unsigned maps_between(uintptr_t low, uintptr_t high) {
    unsigned count = 0;
    FILE *maps = fopen("/proc/self/maps", "r");
    char text[512];
    while (maps && fgets(text, sizeof(text), maps)) {
        unsigned long start, end;
        if (sscanf(text, "%lx-%lx", &start, &end) == 2 && start < high && end > low) ++count;
    }
    if (maps) fclose(maps);
    return count;
}

static uint64_t status_kib(const char *key) {
    FILE *status = fopen("/proc/self/status", "r");
    char text[256];
    uint64_t value = 0;
    const size_t n = strlen(key);
    while (status && fgets(text, sizeof(text), status))
        if (!strncmp(text, key, n) && text[n] == ':') { value = strtoull(text + n + 1, NULL, 10); break; }
    if (status) fclose(status);
    return value;
}

static int below_tib(const void *p) { return (uintptr_t)p < (UINT64_C(1) << 40); }

/* mov rax,[rdi]; add rax,rsi; mov [rdi+8],rax; ret */
static const uint8_t k_add[] = {0x48, 0x8b, 0x07, 0x48, 0x01, 0xf0, 0x48, 0x89, 0x47, 0x08, 0xc3};
/* sub rsp,8; call rsi; add rsp,8; ret: calls a host function with the guest pointer still in rdi */
static const uint8_t k_call[] = {0x48, 0x83, 0xec, 0x08, 0xff, 0xd6, 0x48, 0x83, 0xc4, 0x08, 0xc3};

static uint64_t GUEST_HOST_ABI host_touch(uint64_t pointer) {
    uint64_t *value = (uint64_t *)(uintptr_t)pointer;
    value[2] = value[0] ^ UINT64_C(0xa5a5a5a5);
    return value[2];
}

typedef struct {
    DirectSize direct_size;
    Allocate allocate;
    MapDirect map;
    Release release;
    Unmap unmap;
    MapFlexible flexible;
} Exports;

static void guest_access(Report *r, const Exports *x) {
    char error[256], code_perms[8], data_perms[8];
    begin(r, "guest CPU", "initializing %s", guest_cpu_backend_name());
    if (guest_cpu_init(error, sizeof(error)) != 0) {
        line(r, "SKIP", "guest access", "%s backend unavailable: %s", guest_cpu_backend_name(), error);
        return;
    }
    begin(r, "guest mappings", "one 32 KiB direct range: code page (CPU RWX) and data page (CPU RW)");
    int64_t phys = 0;
    void *code = NULL, *data = NULL;
    const int allocated = !x->allocate(0, (int64_t)x->direct_size(), 2 * GUEST_PAGE, GUEST_PAGE, 0, &phys);
    if (!allocated || x->map(&code, GUEST_PAGE, CPU_RWX, 0, phys, GUEST_PAGE) ||
        x->map(&data, GUEST_PAGE, CPU_RW, 0, phys + (int64_t)GUEST_PAGE, GUEST_PAGE)) {
        line(r, "FAIL", "guest mappings", "cannot map guest code and data");
        if (code) x->unmap(code, GUEST_PAGE);
        if (allocated) x->release((uint64_t)phys, 2 * GUEST_PAGE);
        return;
    }
    maps_at((uintptr_t)code, code_perms);
    maps_at((uintptr_t)data, data_perms);
    CHECK(r, code_perms[0] == 'r' && data_perms[0] == 'r' && data_perms[1] == 'w', "guest mappings",
          "code %p-%p (host %s), data %p-%p (host %s), physical 0x%" PRIx64, code,
          (void *)((uintptr_t)code + GUEST_PAGE), code_perms, data, (void *)((uintptr_t)data + GUEST_PAGE), data_perms,
          (uint64_t)phys);

    begin(r, "guest code", "writing %zu + %zu bytes at %p and %p, then invalidating translations", sizeof(k_add),
          sizeof(k_call), code, (void *)((uintptr_t)code + 64));
    memcpy(code, k_add, sizeof(k_add));
    memcpy((uint8_t *)code + 64, k_call, sizeof(k_call));
    guest_cpu_invalidate_code((uint64_t)(uintptr_t)code, GUEST_PAGE);
    line(r, "PASS", "guest code", "written and invalidated");
    uint64_t *values = data;
    values[0] = UINT64_C(0x123456789);

    uint64_t stack_low, stack_high, return_address;
    guest_cpu_call_info(&stack_low, &stack_high, &return_address);
    begin(r, "guest access", "entry rip %p, rdi %p, rsi 5, expected 0x12345678e; guest stack 0x%" PRIx64 "-0x%" PRIx64
          " (0 = created by this call), return stub 0x%" PRIx64, code, data, stack_low, stack_high, return_address);
    note(r, "guest access: entering guest code");
    const uint64_t add_args[2] = {(uint64_t)(uintptr_t)data, 5};
    const uint64_t sum = guest_call((uintptr_t)code, add_args, 2);
    GuestFault fault;
    const int faulted = guest_cpu_take_fault(&fault);
    guest_cpu_call_info(&stack_low, &stack_high, &return_address);
    note(r, "guest access: returned 0x%" PRIx64 " (guest stack 0x%" PRIx64 "-0x%" PRIx64 ")", sum, stack_low, stack_high);
    CHECK(r, !faulted && sum == UINT64_C(0x12345678e) && values[1] == sum, "guest access",
          "%s guest code read and wrote guest data (0x%" PRIx64 ")%s", guest_cpu_backend_name(), values[1],
          faulted ? ", stopped by a guest fault" : "");

    const uintptr_t touch = guest_host_function((const void *)host_touch, "memory_selftest_touch");
    begin(r, "guest pointer to host", "entry rip %p, host function veneer 0x%" PRIxPTR ", expected 0x%" PRIx64,
          (void *)((uintptr_t)code + 64), touch, values[0] ^ UINT64_C(0xa5a5a5a5));
    const uint64_t call_args[2] = {(uint64_t)(uintptr_t)data, touch};
    const uint64_t touched = touch ? guest_call((uintptr_t)code + 64, call_args, 2) : 0;
    const int call_faulted = guest_cpu_take_fault(&fault);
    CHECK(r, touch && !call_faulted && touched == (values[0] ^ UINT64_C(0xa5a5a5a5)) && values[2] == touched,
          "guest pointer to host", "a guest pointer passed to a host function addresses the same memory (0x%" PRIx64 ")",
          touched);

    begin(r, "guest cleanup", "invalidating, unmapping code and data, releasing the range, ending the guest thread");
    guest_cpu_invalidate_code((uint64_t)(uintptr_t)code, GUEST_PAGE);
    const int unmapped = !x->unmap(code, GUEST_PAGE) && !x->unmap(data, GUEST_PAGE);
    const int released = !x->release((uint64_t)phys, 2 * GUEST_PAGE);
    guest_cpu_thread_exit();
    CHECK(r, unmapped && released, "guest cleanup", "code and data unmapped, physical range released");
}

int runtime_memory_selftest_run(char *report, size_t report_size, MemorySelfTestSummary *summary,
                                MemorySelfTestResolve resolve, MemorySelfTestProgress progress_fn, int guest_cpu) {
    MemorySelfTestSummary local = {0, 0, 0};
    if (!summary) summary = &local;
    *summary = local;
    static char discard[1];
    Report rep = {report && report_size ? report : discard, report && report_size ? report_size : 1, 0, summary,
                  progress_fn, NULL, {0, 0}};
    Report *r = &rep;
    r->buf[0] = 0;
    if (!resolve) resolve = runtime_memory_resolve;

    begin(r, "exports", "resolving 6 memory imports by NID");
    const Exports x = {
        (DirectSize)resolve("pO96TwzOm5E#libkernel"), (Allocate)resolve("rTXw65xmLIA#libkernel"),
        (MapDirect)resolve("L-Q3LEjIbgA#libkernel"),  (Release)resolve("MBuItvba6z8#libkernel"),
        (Unmap)resolve("cQke9UuBQOk#libkernel"),      (MapFlexible)resolve("mL8NDH86iQI#libkernel"),
    };
    CHECK(r, x.direct_size && x.allocate && x.map && x.release && x.unmap && x.flexible, "exports",
          "the game's memory imports resolve by NID");
    if (!x.direct_size || !x.allocate || !x.map || !x.release || !x.unmap || !x.flexible) return (int)summary->failed;

    begin(r, "reservation", "reserving the PS4 user range from 0x%" PRIx64, USER_MIN);
    runtime_memory_reserve();
    const uint64_t top = runtime_memory_user_top();
    char perms[8];
    maps_at((uintptr_t)top - 1, perms);
    CHECK(r, !strcmp(perms, "---p") && top > USER_MIN, "reservation",
          "0x%" PRIx64 "-0x%" PRIx64 " (%" PRIu64 " GiB) reserved PROT_NONE: address space only, nothing committed",
          USER_MIN, top, (top - USER_MIN) >> 30);
    if (strcmp(perms, "---p") || top <= USER_MIN) return (int)summary->failed;
    begin(r, "memory pool", "creating the direct memory pool");
    const int prepared = runtime_memory_prepare();
    CHECK(r, prepared == 0, "memory pool", "%" PRIu64 " MiB direct pool backed by a sparse memfd",
          x.direct_size() >> 20);
    if (prepared) return (int)summary->failed;
    begin(r, "repeated initialization", "second reserve and prepare");
    runtime_memory_reserve();
    CHECK(r, runtime_memory_prepare() == 0 && runtime_memory_user_top() == top, "repeated initialization",
          "a second reserve and prepare change nothing");
    const unsigned mappings_before = maps_between(USER_MIN, top);
    const uint64_t rss_before = status_kib("VmRSS");

    for (int round = 0; round < 3; ++round) {
        const char *cycle = round ? "map and unmap cycle" : NULL;
        begin(r, cycle ? cycle : "direct memory", "round %d of 3: 64 KiB allocated, mapped twice, remapped, unmapped, released",
              round + 1);
        int64_t phys = -1;
        void *a = NULL, *b = NULL;
        int ok = !x.allocate(0, (int64_t)x.direct_size(), 4 * GUEST_PAGE, 64 * 1024, 0, &phys) && phys >= 0 &&
                 !((uint64_t)phys % (64 * 1024));
        if (!cycle) CHECK(r, ok, "direct allocation", "64 KiB-aligned physical offset 0x%" PRIx64, (uint64_t)phys);
        ok = ok && !x.map(&a, 4 * GUEST_PAGE, CPU_RW, 0, phys, 2 * 1024 * 1024) && !x.map(&b, 4 * GUEST_PAGE, CPU_RW, 0, phys, 2 * 1024 * 1024);
        const int placed = ok && (uintptr_t)a >= USER_MIN && (uintptr_t)a + 4 * GUEST_PAGE <= top &&
                           !((uintptr_t)a % (2 * 1024 * 1024)) && !((uintptr_t)b % (2 * 1024 * 1024)) && below_tib(a) && below_tib(b);
        if (!cycle) {
            CHECK(r, placed, "placement", "%p and %p (2 MiB aligned), inside the reservation and below 1 TiB", a, b);
            CHECK(r, ok && placed && !runtime_memory_is_mapped((uintptr_t)a + 4 * GUEST_PAGE, 1) &&
                         runtime_memory_is_mapped((uintptr_t)a, 4 * GUEST_PAGE), "boundaries",
                  "the mapping ends exactly at its size");
        }
        if (ok && placed) {
            uint64_t *pa = a, *pb = b;
            for (unsigned i = 0; i < 4 * GUEST_PAGE / 8; i += 512) pa[i] = UINT64_C(0x5a5a000000000000) | i;
            int same = 1;
            for (unsigned i = 0; i < 4 * GUEST_PAGE / 8; i += 512) same &= pb[i] == (UINT64_C(0x5a5a000000000000) | i);
            if (!cycle) CHECK(r, same, "write and read", "writes through one mapping read back through the other (one direct range)");

            void *ro = a;
            const int32_t protect = x.map(&ro, GUEST_PAGE, CPU_READ, FIXED, phys, 0);
            maps_at((uintptr_t)a, perms);
            const int read_only = !protect && ro == a && perms[0] == 'r' && perms[1] == '-' && pa[0] == pb[0];
            void *rw = a;
            const int restored = !x.map(&rw, GUEST_PAGE, CPU_RW, FIXED, phys, 0);
            maps_at((uintptr_t)a, perms);
            if (!cycle) CHECK(r, read_only && restored && perms[1] == 'w', "protection change",
                              "a fixed remap made the page read-only (data kept), then writable again");

            void *misaligned = (uint8_t *)a + 4096;
            if (!cycle) CHECK(r, x.map(&misaligned, GUEST_PAGE, CPU_RW, FIXED, phys, 0) != 0, "alignment",
                              "a fixed address off the 16 KiB guest page is refused");
        }
        if (a) x.unmap(a, 4 * GUEST_PAGE);
        if (b) x.unmap(b, 4 * GUEST_PAGE);
        if (a) {
            maps_at((uintptr_t)a, perms);
            if (!cycle) CHECK(r, !strcmp(perms, "---p") && !runtime_memory_is_mapped((uintptr_t)a, 1), "unmap",
                              "the range returns to the PROT_NONE reservation");
        }
        if (phys >= 0) {
            const int released = !x.release((uint64_t)phys, 4 * GUEST_PAGE);
            const int again = x.release((uint64_t)phys, 4 * GUEST_PAGE) != 0;
            if (!cycle) CHECK(r, released && again, "release", "the physical range is freed once; a second release is refused");
        }
        if (cycle && !(ok && placed)) line(r, "FAIL", cycle, "round %d could not map", round + 1);
    }

    begin(r, "flexible memory", "mapping 128 KiB of flexible memory");
    void *flexible = NULL;
    const int32_t flex = x.flexible(&flexible, 8 * GUEST_PAGE, CPU_RW, 0, "selftest");
    int flex_ok = !flex && (uintptr_t)flexible >= USER_MIN && (uintptr_t)flexible < top;
    if (flex_ok) {
        memset(flexible, 0x3c, 8 * GUEST_PAGE);
        flex_ok = ((uint8_t *)flexible)[8 * GUEST_PAGE - 1] == 0x3c;
        x.unmap(flexible, 8 * GUEST_PAGE);
    }
    CHECK(r, flex_ok, "flexible memory", "128 KiB at %p written, read and unmapped", flexible);

    /* A host page outside the guest range: the guest must not be able to map over it. */
    begin(r, "host mappings", "a fixed guest mapping over a host page");
    uint8_t *host = mmap(NULL, 2 * GUEST_PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (host != MAP_FAILED) {
        uint8_t *aligned = (uint8_t *)(((uintptr_t)host + GUEST_PAGE - 1) & ~(uintptr_t)(GUEST_PAGE - 1));
        memset(aligned, 0x77, 64);
        char before[8], after[8];
        maps_at((uintptr_t)aligned, before);
        void *over = aligned;
        const int32_t refused = x.flexible(&over, GUEST_PAGE, CPU_RW, FIXED, "selftest");
        maps_at((uintptr_t)aligned, after);
        CHECK(r, refused && aligned[0] == 0x77 && aligned[63] == 0x77 && !strcmp(before, after), "host mappings",
              "a fixed guest mapping over host memory at %p is refused; the host page is unchanged", (void *)aligned);
        munmap(host, 2 * GUEST_PAGE);
    } else {
        line(r, "SKIP", "host mappings", "no host page to compare");
    }
    begin(r, "above the reservation", "fixed mappings at 0x%" PRIx64 " and on the page below it", top);
    char above_before[8], above_after[8];
    maps_at((uintptr_t)top, above_before);
    void *above = (void *)(uintptr_t)top;
    const int32_t above_refused = x.flexible(&above, GUEST_PAGE, CPU_RW, FIXED, "selftest");
    maps_at((uintptr_t)top, above_after);
    CHECK(r, above_refused && !strcmp(above_before, above_after), "above the reservation",
          "a fixed mapping at 0x%" PRIx64 " (the end of this host's range) is refused, the address space unchanged", top);
    void *last = (void *)(uintptr_t)(top - GUEST_PAGE);
    const int32_t last_page = x.flexible(&last, GUEST_PAGE, CPU_RW, FIXED | NO_OVERWRITE, "selftest");
    CHECK(r, !last_page && last == (void *)(uintptr_t)(top - GUEST_PAGE), "last page",
          "the reservation's last 16 KiB page maps");
    if (!last_page) x.unmap(last, GUEST_PAGE);

    begin(r, "host memory for the guest", "16 KiB below 0x%" PRIx64, USER_MIN);
    void *low = runtime_low_map(GUEST_PAGE, PROT_READ | PROT_WRITE);
    CHECK(r, low && (uintptr_t)low >= LOW_MIN && (uintptr_t)low < USER_MIN, "host memory for the guest",
          "image and stack memory at %p, below the guest range and inside 40 bits", low);

    if (guest_cpu) guest_access(r, &x);
    else line(r, "SKIP", "guest access", "not requested");

    begin(r, "cleanup", "counting host mappings in the guest range");
    const unsigned mappings_after = maps_between(USER_MIN, top);
    CHECK(r, mappings_after == mappings_before, "cleanup", "%u host mappings in the guest range before, %u after",
          mappings_before, mappings_after);
    line(r, "INFO", "address space", "VmSize %" PRIu64 " MiB (reservation and pool views); VmRSS %" PRIu64 " -> %" PRIu64
         " MiB resident", status_kib("VmSize") >> 10, rss_before >> 10, status_kib("VmRSS") >> 10);
    line(r, "INFO", "limits", "this reserves and maps memory only; it does not show that the game fits in %" PRIu64
         " GiB of guest address space", (top - USER_MIN) >> 30);
    r->step = NULL;
    if (r->used + 1 < r->size)
        snprintf(r->buf + r->used, r->size - r->used, "%u passed, %u failed, %u skipped\n", summary->passed,
                 summary->failed, summary->skipped);
    return (int)summary->failed;
}
#endif
