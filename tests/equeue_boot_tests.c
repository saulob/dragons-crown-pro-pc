/* SPDX-License-Identifier: GPL-2.0-or-later
 * Cross-platform headless tests for the portable runtime primitives introduced for Android boot:
 * kernel equeue (user/edge/timer/hrtimer/kqueue/cancel), thread name/counts, _nanosleep, runtime_stop,
 * and filesystem mount/read telemetry in an isolated temp directory. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define MKDIR(p) _mkdir(p)
#define RMDIR(p) _rmdir(p)
#else
#define MKDIR(p) mkdir((p), 0755)
#define RMDIR(p) rmdir(p)
#endif

static int checks, failures;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++failures;                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #cond);                       \
        }                                                                        \
    } while (0)

#define ERR(n) ((int32_t)(UINT32_C(0x80020000) | (n)))

typedef struct {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    uint64_t data;
    void *udata;
} EqEvent;
typedef struct {
    int64_t sec, nsec;
} EqTimespec;

/* Minimal stubs for subsystems outside this focused test target (runtime.c dispatches to them). */
__thread sigjmp_buf *runtime_fault_recover;
#ifndef _WIN32
void *runtime_stack_acquire(size_t size) { (void)size; return NULL; }
void runtime_stack_release(void *stack, size_t size) { (void)stack; (void)size; }
#endif
int runtime_savedata_protects(const char *host_path) { (void)host_path; return 0; }
int runtime_savedata_before_change(const char *host_path) { (void)host_path; return 0; }
int runtime_savedata_journaling(void) { return 0; }
void runtime_log_mark_clean_exit(void) {}
void runtime_log_flush(void) {}
void runtime_log_finalize(void) {}
void dcp_startup_phase(const char *phase) { (void)phase; }
uintptr_t runtime_memory_resolve(const char *n) { (void)n; return 0; }
void runtime_memory_report(void) {}
uintptr_t runtime_savedata_resolve(const char *n) { (void)n; return 0; }
void runtime_savedata_report(void) {}
uintptr_t runtime_fiber_resolve(const char *n) { (void)n; return 0; }
void runtime_fiber_report(void) {}
uintptr_t runtime_audio_resolve(const char *n) { (void)n; return 0; }
void runtime_audio_report(void) {}
uintptr_t runtime_pad_resolve(const char *n) { (void)n; return 0; }
void runtime_pad_report(void) {}
uintptr_t runtime_font_resolve(const char *n) { (void)n; return 0; }
uintptr_t runtime_services_resolve(const char *n) { (void)n; return 0; }
uintptr_t runtime_online_resolve(const char *n) { (void)n; return 0; }
uintptr_t dcpgpu_resolve(const char *n) { (void)n; return 0; }

static volatile int test_cancel_flag = 0;
static int stop_calls = 0;
static int last_stop_code = 0;
static void test_stop_handler(const char *reason, int code) {
    (void)reason;
    ++stop_calls;
    last_stop_code = code;
}

typedef int32_t(ABI *EqCreate)(int64_t *, const char *);
typedef int32_t(ABI *EqDelete)(int64_t);
typedef int32_t(ABI *EqWait)(int64_t, EqEvent *, int, int *, uint32_t *);
typedef int32_t(ABI *EqAddUser)(int64_t, int);
typedef int32_t(ABI *EqTriggerUser)(int64_t, int, void *);
typedef int32_t(ABI *EqDeleteUser)(int64_t, int);
typedef int32_t(ABI *EqAddTimer)(int64_t, int, uint32_t, void *);
typedef int32_t(ABI *EqDeleteTimer)(int64_t, int);
typedef int32_t(ABI *EqAddHrTimer)(int64_t, int, const EqTimespec *, void *);
typedef int32_t(ABI *EqDeleteHrTimer)(int64_t, int);
typedef void *(ABI *EqGetUdata)(const EqEvent *);
typedef uint64_t(ABI *EqGetId)(const EqEvent *);
typedef int32_t(ABI *EqGetFilter)(const EqEvent *);
typedef uint64_t(ABI *EqGetData)(const EqEvent *);
typedef int32_t(ABI *PosixKqueue)(void);
typedef int32_t(ABI *PosixKevent)(int32_t, const EqEvent *, uint64_t, EqEvent *, uint64_t, const EqTimespec *);

static EqTriggerUser g_trigger_user;
typedef struct {
    int64_t eq;
    int id;
    void *udata;
} TriggerArgs;

static void *delayed_trigger(void *arg) {
    TriggerArgs *a = (TriggerArgs *)arg;
#ifdef _WIN32
    Sleep(25);
#else
    usleep(25000);
#endif
    g_trigger_user(a->eq, a->id, a->udata);
    return NULL;
}

static void *delayed_cancel(void *arg) {
    (void)arg;
#ifdef _WIN32
    Sleep(25);
#else
    usleep(25000);
#endif
    test_cancel_flag = 1;
    runtime_equeue_cancel_all();
    return NULL;
}

static void test_equeue(void) {
    EqCreate eq_create = (EqCreate)runtime_equeue_resolve("D0OdFMjp46I#libkernel");
    EqDelete eq_delete = (EqDelete)runtime_equeue_resolve("jpFjmgAC5AE#libkernel");
    EqWait eq_wait = (EqWait)runtime_equeue_resolve("fzyMKs9kim0#libkernel");
    EqAddUser eq_add_user = (EqAddUser)runtime_equeue_resolve("4R6-OvI2cEA#libkernel");
    EqAddUser eq_add_user_edge = (EqAddUser)runtime_equeue_resolve("WDszmSbWuDk#libkernel");
    g_trigger_user = (EqTriggerUser)runtime_equeue_resolve("F6e0kwo4cnk#libkernel");
    EqDeleteUser eq_del_user = (EqDeleteUser)runtime_equeue_resolve("LJDwdSNTnDg#libkernel");
    EqAddTimer eq_add_timer = (EqAddTimer)runtime_equeue_resolve("57ZK+ODEXWY#libkernel");
    EqDeleteTimer eq_del_timer = (EqDeleteTimer)runtime_equeue_resolve("YWQFUyXIVdU#libkernel");
    EqAddHrTimer eq_add_hr = (EqAddHrTimer)runtime_equeue_resolve("R74tt43xP6k#libkernel");
    EqDeleteHrTimer eq_del_hr = (EqDeleteHrTimer)runtime_equeue_resolve("J+LF6LwObXU#libkernel");
    EqGetUdata eq_udata = (EqGetUdata)runtime_equeue_resolve("vz+pg2zdopI#libkernel");
    EqGetId eq_id = (EqGetId)runtime_equeue_resolve("mJ7aghmgvfc#libkernel");
    EqGetFilter eq_filter = (EqGetFilter)runtime_equeue_resolve("23CPPI1tyBY#libkernel");
    EqGetData eq_data = (EqGetData)runtime_equeue_resolve("kwGyyjohI50#libkernel");
    PosixKqueue kqueue_fn = (PosixKqueue)runtime_equeue_resolve("nh2IFMgKTv8#libkernel");
    PosixKevent kevent_fn = (PosixKevent)runtime_equeue_resolve("RW-GEfpnsqg#libkernel");

    CHECK(eq_create && eq_delete && eq_wait && eq_add_user && eq_add_user_edge && g_trigger_user && eq_del_user);
    CHECK(eq_add_timer && eq_del_timer && eq_add_hr && eq_del_hr && eq_udata && eq_id && eq_filter && eq_data);
    CHECK(kqueue_fn && kevent_fn);

    int64_t eq = 0;
    CHECK(eq_create(NULL, "bad") == ERR(22));
    CHECK(eq_create(&eq, "0123456789012345678901234567890123") == ERR(63));
    CHECK(eq_create(&eq, "boot-eq") == 0 && eq >= 0x40000);
    CHECK(eq_delete(999999) == ERR(9));

    /* Level-triggered user event stays active until deleted; edge-triggered clears after wait. */
    CHECK(eq_add_user(eq, 7) == 0);
    CHECK(eq_add_user_edge(eq, 8) == 0);
    EqEvent ev[4];
    int out = 0;
    uint32_t zero_us = 0;
    CHECK(eq_wait(eq, ev, 4, &out, &zero_us) == ERR(60) && out == 0);

    void *marker = (void *)(uintptr_t)0xCAFEBABE;
    CHECK(g_trigger_user(eq, 8, marker) == 0);
    CHECK(eq_wait(eq, ev, 4, &out, &zero_us) == 0 && out == 1);
    CHECK(eq_id(&ev[0]) == 8 && eq_filter(&ev[0]) == -11 && eq_udata(&ev[0]) == marker);
    CHECK(eq_wait(eq, ev, 4, &out, &zero_us) == ERR(60) && out == 0); /* edge cleared */

    CHECK(g_trigger_user(eq, 7, marker) == 0);
    CHECK(eq_wait(eq, ev, 4, &out, &zero_us) == 0 && out == 1 && eq_id(&ev[0]) == 7);
    CHECK(eq_wait(eq, ev, 4, &out, &zero_us) == 0 && out == 1 && eq_id(&ev[0]) == 7); /* level persists */
    CHECK(eq_del_user(eq, 7) == 0);
    CHECK(eq_del_user(eq, 7) == ERR(2));

    /* Cross-thread wakeup. */
    TriggerArgs ta = {eq, 8, (void *)(uintptr_t)0x1234};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, delayed_trigger, &ta) == 0);
    uint32_t wait_us = 500000;
    CHECK(eq_wait(eq, ev, 4, &out, &wait_us) == 0 && out == 1 && eq_udata(&ev[0]) == ta.udata);
    pthread_join(th, NULL);

    /* Timer and HR timer events. */
    void *t_udata = (void *)(uintptr_t)0x5555;
    CHECK(eq_add_timer(eq, 11, 15000, t_udata) == 0);
    CHECK(eq_wait(eq, ev, 4, &out, &wait_us) == 0 && out == 1 && eq_id(&ev[0]) == 11 && eq_filter(&ev[0]) == -7 &&
          eq_data(&ev[0]) >= 1 && eq_udata(&ev[0]) == t_udata);
    CHECK(eq_del_timer(eq, 11) == 0);

    EqTimespec hr = {0, 10000000};
    CHECK(eq_add_hr(eq, 12, &hr, t_udata) == 0);
    CHECK(eq_wait(eq, ev, 4, &out, &wait_us) == 0 && out == 1 && eq_id(&ev[0]) == 12 && eq_filter(&ev[0]) == -15);
    CHECK(eq_del_hr(eq, 12) == ERR(2)); /* oneshot removed automatically */

    /* Cooperative cancel wakes a blocked waiter promptly. */
    test_cancel_flag = 0;
    runtime_set_cancel_flag(&test_cancel_flag);
    CHECK(pthread_create(&th, NULL, delayed_cancel, NULL) == 0);
    uint32_t long_us = 5000000;
    CHECK(eq_wait(eq, ev, 4, &out, &long_us) == ERR(85) && out == 0);
    pthread_join(th, NULL);
    runtime_set_cancel_flag(NULL);
    test_cancel_flag = 0;

    CHECK(eq_delete(eq) == 0);

    /* POSIX kqueue / kevent add + trigger + wait + delete. */
    int32_t kq = kqueue_fn();
    CHECK(kq >= 0x40000);
    EqEvent add_ev = {.ident = 42, .filter = -11, .flags = 1 | 0x20, .fflags = 0, .data = 0, .udata = NULL};
    CHECK(kevent_fn(kq, &add_ev, 1, NULL, 0, NULL) == 0);
    EqEvent trig_ev = {.ident = 42, .filter = -11, .flags = 0, .fflags = 0x1000000u, .data = 0, .udata = marker};
    EqTimespec poll_ts = {0, 0};
    CHECK(kevent_fn(kq, &trig_ev, 1, ev, 4, &poll_ts) == 1 && ev[0].ident == 42 && ev[0].udata == marker);
    EqEvent del_ev = {.ident = 42, .filter = -11, .flags = 2};
    CHECK(kevent_fn(kq, &del_ev, 1, NULL, 0, NULL) == 0);
    CHECK(eq_delete(kq) == 0);
}

static void *ABI named_worker(void *arg) {
    (void)arg;
    return (void *)(uintptr_t)0x99;
}

static void test_thread_and_kernel_additions(void) {
    typedef int32_t(ABI *ThreadCreate)(void **, void **, void *(ABI *)(void *), void *, const char *);
    typedef int32_t(ABI *ThreadJoin)(void *, void **);
    typedef int32_t(ABI *ThreadGetName)(void *, char *);
    typedef int32_t(ABI *Nanosleep)(const EqTimespec *, EqTimespec *);

    ThreadCreate t_create = (ThreadCreate)runtime_thread_resolve("6UgtwV+0zb4#libkernel");
    ThreadJoin t_join = (ThreadJoin)runtime_thread_resolve("onNY9Byn-W8#libkernel");
    ThreadGetName t_getname = (ThreadGetName)runtime_thread_resolve("How7B8Oet6k#libkernel");
    Nanosleep ns_fn = (Nanosleep)runtime_kernel_resolve("NhpspxdjEKU#libkernel");
    CHECK(t_create && t_join && t_getname && ns_fn);

    void *th = NULL, *res = NULL;
    CHECK(t_create(&th, NULL, named_worker, NULL, "boot-worker") == 0);
    char name[32] = "";
    CHECK(t_getname(th, name) == 0 && strcmp(name, "boot-worker") == 0);
    CHECK(t_join(th, &res) == 0 && res == (void *)(uintptr_t)0x99);

    size_t c = 0, e = 0, a = 0;
    runtime_thread_counts(&c, &e, &a);
    CHECK(c >= 1 && e >= 1 && a == 0);

    EqTimespec req = {0, 1000000}, rem = {1, 1};
    CHECK(ns_fn(&req, &rem) == 0 && rem.sec == 0 && rem.nsec == 0);

    runtime_set_stop_handler(test_stop_handler);
    CHECK(runtime_stop("test stop", 42) == 0); /* native returns 0 after invoking handler */
    CHECK(stop_calls == 1 && last_stop_code == 42);
    runtime_set_stop_handler(NULL);
}

static void test_filesystem_telemetry(void) {
    const char *base = getenv("TMPDIR");
#ifdef _WIN32
    if (!base) base = getenv("TEMP");
#endif
    if (!base || !*base) base = "/tmp";
    char root[512], app0[600], user[600], sample[700];
    snprintf(root, sizeof(root), "%s/dcp-equeue-boot-%d", base, (int)getpid());
    snprintf(app0, sizeof(app0), "%s/app0", root);
    snprintf(user, sizeof(user), "%s/user", root);
    snprintf(sample, sizeof(sample), "%s/hello.txt", app0);

    MKDIR(root);
    MKDIR(app0);
    MKDIR(user);
    FILE *f = fopen(sample, "wb");
    CHECK(f != NULL);
    if (f) {
        fwrite("dragons-crown-boot", 1, 18, f);
        fclose(f);
    }

    runtime_file_configure(app0, user);
    int64_t fd = runtime_file_open("/app0/hello.txt", 0, 0);
    CHECK(fd >= 0);
    char buf[32] = "";
    int64_t n = fd >= 0 ? runtime_file_read((int)fd, buf, sizeof(buf)) : -1;
    CHECK(n == 18 && memcmp(buf, "dragons-crown-boot", 18) == 0);
    if (fd >= 0) runtime_file_close((int)fd);

    size_t opens = 0, reads = 0, missing = 0;
    uint64_t bytes = 0;
    runtime_file_counts(&opens, &reads, &bytes, &missing);
    CHECK(opens >= 1 && reads >= 1 && bytes >= 18);

    remove(sample);
    RMDIR(app0);
    RMDIR(user);
    RMDIR(root);
}

static void test_runtime_dispatch(void) {
    runtime_start(1);
    CHECK(runtime_resolve("D0OdFMjp46I#libkernel", 0) != 0); /* sceKernelCreateEqueue via runtime_equeue_resolve */
    CHECK(runtime_resolve("How7B8Oet6k#libkernel", 0) != 0); /* scePthreadGetname */
    CHECK(runtime_resolve("NhpspxdjEKU#libkernel", 0) != 0); /* _nanosleep */
    CHECK(runtime_resolve("f7uOxY9mM1U#libkernel", 1) != 0); /* __stack_chk_guard */
    CHECK(runtime_resolve("ZT4ODD2Ts9o#libSceLibcInternal", 1) != 0); /* Need_sceLibcInternal */
    CHECK(runtime_resolve("djxxOmW6-aw#libkernel", 1) != 0); /* __progname */
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_runtime_dispatch();
    test_equeue();
    test_thread_and_kernel_additions();
    test_filesystem_telemetry();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
