#include "runtime_log.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

/* Longer than crash_dump.c's 60 s wait for a minidump, so a waiting thread never cuts the owner's report short. */
#define FATAL_OWNER_WAIT_MS 90000

static char session_log_path[4200];
static int detailed_logging = 1;
static int clean_exit;
static int crash_reported;
static int finalized;
static void (*volatile fatal_reporter)(const char *what, int status);
static atomic_int fatal_claimed;
static _Thread_local int fatal_owner;

static void pause_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec delay = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&delay, NULL);
#endif
}

void runtime_log_set_fatal_reporter(void (*reporter)(const char *what, int status)) { fatal_reporter = reporter; }

void runtime_log_fatal(const char *what, int status) {
    if (!what) what = "fatal stop";
    if (fatal_owner) {
        fflush(NULL);
        runtime_log_flush();
        _Exit(status);
    }
    if (atomic_exchange(&fatal_claimed, 1)) {
        for (int waited = 0; waited < FATAL_OWNER_WAIT_MS; waited += 50) pause_ms(50);
        _Exit(status);
    }
    fatal_owner = 1;
    runtime_log_mark_crash();
    fflush(NULL);
    void (*reporter)(const char *, int) = fatal_reporter;
    if (reporter) reporter(what, status);
    /* Appended like the reporter's own lines: a stdio write at the log's stale position would overwrite them. */
    char line[320];
    snprintf(line, sizeof(line), "Runtime: %.200s; the process ends with status %d\n", what, status);
#ifdef _WIN32
    if (!runtime_log_write_direct(line)) fputs(line, stderr);
#else
    fputs(line, stderr);
#endif
    fflush(NULL);
    runtime_log_flush();
    _Exit(status);
}

int runtime_log_should_remove(int detailed, int clean, int crashed) {
    return !detailed && clean && !crashed;
}

void runtime_log_set_detailed(int enabled) { detailed_logging = enabled != 0; }

void runtime_log_mark_clean_exit(void) { clean_exit = 1; }

void runtime_log_mark_crash(void) { crash_reported = 1; }

void runtime_log_set_session_path(const char *path) {
    snprintf(session_log_path, sizeof(session_log_path), "%s", path ? path : "");
    clean_exit = 0;
    crash_reported = 0;
    finalized = 0;
}

const char *runtime_log_session_path(void) { return session_log_path; }

void runtime_log_finalize(void) {
    if (finalized) return;
    finalized = 1;
    if (!runtime_log_should_remove(detailed_logging, clean_exit, crash_reported)) return;
    if (!session_log_path[0]) return;
    runtime_log_flush();
    runtime_log_release();
    remove(session_log_path);
}

void runtime_log_install_cleanup(void) {
    static int installed;
    if (installed) return;
    installed = 1;
    atexit(runtime_log_finalize);
}
