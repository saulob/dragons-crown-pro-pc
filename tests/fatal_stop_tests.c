/* DCP-B6DQLU: a GPU assertion ended the process with _Exit(23) and raised no exception, so it left no crash report.
 * runtime_log_fatal now marks the crash, lets the reporter write it (Windows: a FATAL line and a minidump through
 * crash_dump.c, as the loader registers it), drains the log and ends with the same status. Each case runs in a child
 * process of this test, in its own temporary folder, with a 30 s limit. */
#include "runtime_log.h"
#ifdef _WIN32
#include "crash_dump.h"
#include <windows.h>
#else
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHILD_LIMIT_MS 30000
#define MOST_DUMP_BYTES (8u * 1024u * 1024u)
#define FOLDER_PREFIX "dcp_fatal_stop_tests_"
#ifdef _WIN32
#define SEPARATOR "\\"
#else
#define SEPARATOR "/"
#endif

static int failures;
#define CHECK(condition) do { if (!(condition)) { printf("FAILED: %s (line %d)\n", #condition, __LINE__); ++failures; } } while (0)

static const char kDeviceLost[] = "GPU device lost: submit role=draw lifecycle=presentable window=1920x1080 swapchain=1920x1080 "
                                  "generation=1 recreation_pending=no acquire=VK_SUCCESS present=VK_SUCCESS\n";
static const char kAssertion[] = "STOP: GPU library assertion failed (see GPU log above)\n";

static void pause_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec delay = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&delay, NULL);
#endif
}

/* ---- child side: everything below ends the process through runtime_log_fatal ---- */

static atomic_int owner_reporting;

#ifdef _WIN32
static void dump_reporter(const char *what, int status) {
    (void)status;
    runtime_log_flush();
    dcp_crash_dump_fatal_stop(what);
}
#endif

static void reentering_reporter(const char *what, int status) {
    (void)status;
    printf("reporter entered for %s\n", what);
    runtime_log_fatal("a failure inside the report", 24);
}

static void slow_reporter(const char *what, int status) {
    atomic_store(&owner_reporting, 1);
    pause_ms(400);
    printf("owner reported %s with status %d\n", what, status);
}

#ifdef _WIN32
static DWORD WINAPI second_stop(LPVOID unused) {
#else
static void *second_stop(void *unused) {
#endif
    (void)unused;
    while (!atomic_load(&owner_reporting)) pause_ms(5);
    runtime_log_fatal("a second assertion on another thread", 24);
}

static int child_main(const char *mode, const char *dir) {
    char file[4200], log[4200];
    snprintf(file, sizeof(file), "%s" SEPARATOR "dragons_crown_pro_001.log", dir);
    if (!runtime_log_start(dir, file, log, sizeof(log))) return 91;
    printf("%s", kDeviceLost);
    fputs(kAssertion, stderr);
    if (!strcmp(mode, "stop")) {
#ifdef _WIN32
        if (!dcp_crash_dump_install()) return 92;
        runtime_log_set_fatal_reporter(dump_reporter);
#endif
        runtime_log_fatal("GPU library assertion failed", 23);
    }
    if (!strcmp(mode, "reenter")) {
        runtime_log_set_fatal_reporter(reentering_reporter);
        runtime_log_fatal("GPU library assertion failed", 23);
    }
    if (!strcmp(mode, "concurrent")) {
        runtime_log_set_fatal_reporter(slow_reporter);
#ifdef _WIN32
        HANDLE thread = CreateThread(NULL, 0, second_stop, NULL, 0, NULL);
        if (!thread) return 93;
#else
        pthread_t thread;
        if (pthread_create(&thread, NULL, second_stop, NULL)) return 93;
#endif
        runtime_log_fatal("GPU library assertion failed", 23);
    }
    return 94;
}

/* ---- parent side ---- */

typedef struct {
    int finished;
    int status;
    unsigned elapsed_ms;
} ChildResult;

static ChildResult run_child(const char *mode, const char *dir) {
    ChildResult result = {0, -1, 0};
#ifdef _WIN32
    char exe[MAX_PATH], command[4600];
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return result;
    snprintf(command, sizeof(command), "\"%s\" child %s \"%s\"", exe, mode, dir);
    STARTUPINFOA startup;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process;
    const DWORD started = GetTickCount();
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process)) return result;
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, CHILD_LIMIT_MS) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        result.finished = 1;
        result.status = (int)code;
    } else {
        TerminateProcess(process.hProcess, 99);
        WaitForSingleObject(process.hProcess, 5000);
    }
    result.elapsed_ms = GetTickCount() - started;
    CloseHandle(process.hProcess);
#else
    fflush(NULL);
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    const pid_t pid = fork();
    if (pid < 0) return result;
    if (pid == 0) _exit(child_main(mode, dir));
    int status = 0;
    for (unsigned waited = 0; waited < CHILD_LIMIT_MS; waited += 10) {
        if (waitpid(pid, &status, WNOHANG) == pid) {
            result.finished = 1;
            result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            break;
        }
        pause_ms(10);
    }
    if (!result.finished) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    clock_gettime(CLOCK_MONOTONIC, &now);
    result.elapsed_ms = (unsigned)((now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000);
#endif
    if (!result.finished) printf("FAILED: child '%s' did not end within %d ms and was stopped\n", mode, CHILD_LIMIT_MS);
    return result;
}

static char *read_file(const char *path, size_t *size) {
    FILE *in = fopen(path, "rb");
    if (!in) return NULL;
    char *data = NULL;
    if (!fseek(in, 0, SEEK_END)) {
        const long length = ftell(in);
        if (length >= 0 && length <= 64L * 1024 * 1024 && !fseek(in, 0, SEEK_SET)) {
            data = malloc((size_t)length + 1);
            if (data && fread(data, 1, (size_t)length, in) != (size_t)length) {
                free(data);
                data = NULL;
            }
            if (data) {
                data[length] = 0;
                *size = (size_t)length;
            }
        }
    }
    fclose(in);
    return data;
}

static int holds(const char *data, size_t size, const char *part) {
    const size_t length = strlen(part);
    for (size_t at = 0; data && length <= size && at <= size - length; ++at)
        if (!memcmp(data + at, part, length)) return 1;
    return 0;
}

static int count(const char *text, const char *part) {
    int found = 0;
    for (const char *at = text ? strstr(text, part) : NULL; at; at = strstr(at + 1, part)) ++found;
    return found;
}

static char root[4096];

/* Removes only this test's own files: a path inside its temporary folder, with one of the names it writes. */
static void remove_own(const char *dir, const char *name) {
    char path[4400];
    if (!dir[0] || strncmp(dir, root, strlen(root)) || !strstr(dir, FOLDER_PREFIX)) return;
    if (strcmp(name, "dragons_crown_pro_001.log") && strcmp(name, "dragons_crown_pro_001.dmp")) return;
    snprintf(path, sizeof(path), "%s" SEPARATOR "%s", dir, name);
    remove(path);
}

static void remove_folder(const char *dir) {
    if (!dir[0] || strncmp(dir, root, strlen(root)) || !strstr(dir, FOLDER_PREFIX)) return;
#ifdef _WIN32
    RemoveDirectoryA(dir);
#else
    rmdir(dir);
#endif
}

static void make_folder(const char *dir) {
#ifdef _WIN32
    CreateDirectoryA(dir, NULL);
#else
    mkdir(dir, 0700);
#endif
}

static char *read_log(const char *dir, size_t *size) {
    char path[4400];
    snprintf(path, sizeof(path), "%s" SEPARATOR "dragons_crown_pro_001.log", dir);
    *size = 0;
    return read_file(path, size);
}

static void case_stop(const char *base) {
    char dir[4300];
    snprintf(dir, sizeof(dir), "%s" SEPARATOR "stop", base);
    make_folder(dir);
    const ChildResult child = run_child("stop", dir);
    CHECK(child.finished && child.status == 23);
    size_t size = 0;
    char *log = read_log(dir, &size);
    CHECK(log != NULL);
    CHECK(holds(log, size, kDeviceLost) && holds(log, size, kAssertion));
    CHECK(holds(log, size, "Runtime: GPU library assertion failed; the process ends with status 23\n"));
#ifdef _WIN32
    CHECK(holds(log, size, "FATAL stop 0xe0000023 (GPU library assertion failed) thread "));
    CHECK(holds(log, size, "  minidump: dragons_crown_pro_001.dmp (next to this log)\n"));
    char path[4400];
    snprintf(path, sizeof(path), "%s" SEPARATOR "dragons_crown_pro_001.dmp", dir);
    size_t dump_size = 0;
    char *dump = read_file(path, &dump_size);
    CHECK(dump && dump_size >= 32 && dump_size <= MOST_DUMP_BYTES && !memcmp(dump, "MDMP", 4));
    CHECK(holds(dump, dump_size, "exception 0xe0000023") && holds(dump, dump_size, "log dragons_crown_pro_001.log"));
    free(dump);
    remove_own(dir, "dragons_crown_pro_001.dmp");
#endif
    free(log);
    remove_own(dir, "dragons_crown_pro_001.log");
    remove_folder(dir);
}

static void case_reenter(const char *base) {
    char dir[4300];
    snprintf(dir, sizeof(dir), "%s" SEPARATOR "reenter", base);
    make_folder(dir);
    const ChildResult child = run_child("reenter", dir);
    CHECK(child.finished && child.status == 24 && child.elapsed_ms < 10000);
    size_t size = 0;
    char *log = read_log(dir, &size);
    CHECK(log && holds(log, size, "reporter entered for GPU library assertion failed\n"));
    CHECK(log && !holds(log, size, "the process ends with status"));
    free(log);
    remove_own(dir, "dragons_crown_pro_001.log");
    remove_folder(dir);
}

static void case_concurrent(const char *base) {
    char dir[4300];
    snprintf(dir, sizeof(dir), "%s" SEPARATOR "concurrent", base);
    make_folder(dir);
    const ChildResult child = run_child("concurrent", dir);
    CHECK(child.finished && child.status == 23 && child.elapsed_ms < 10000);
    size_t size = 0;
    char *log = read_log(dir, &size);
    CHECK(log && holds(log, size, "owner reported GPU library assertion failed with status 23\n"));
    CHECK(log && count(log, "the process ends with status") == 1 && !holds(log, size, "status 24"));
    free(log);
    remove_own(dir, "dragons_crown_pro_001.log");
    remove_folder(dir);
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "child")) return child_main(argv[2], argv[3]);
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef _WIN32
    const DWORD length = GetTempPathA(sizeof(root), root);
    if (!length || length >= sizeof(root)) return 2;
    if (root[length - 1] == '\\') root[length - 1] = 0;
    const unsigned long id = GetCurrentProcessId();
#else
    const char *temp = getenv("TMPDIR");
    snprintf(root, sizeof(root), "%s", temp && temp[0] == '/' ? temp : "/tmp");
    const unsigned long id = (unsigned long)getpid();
#endif
    char base[4200];
    snprintf(base, sizeof(base), "%s" SEPARATOR FOLDER_PREFIX "%lu", root, id);
    make_folder(base);
    case_stop(base);
    case_reenter(base);
    case_concurrent(base);
    remove_folder(base);
    if (!failures) printf("fatal stop tests passed\n");
    return failures ? 1 : 0;
}
