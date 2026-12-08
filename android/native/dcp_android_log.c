/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "dcp_android_log.h"

#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LOG_TAG "DCP"

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_fd = -1;
static char g_path[512];
static int g_pipe[2] = {-1, -1};
static char g_pending[2048];
static size_t g_pending_used;

int dcp_log_attach(const char *path) {
    if (!path || !*path || strlen(path) >= sizeof(g_path)) return -1;
    /* O_APPEND: the launcher process writes to the same session file. */
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    pthread_mutex_lock(&g_mutex);
    const int old = g_fd;
    snprintf(g_path, sizeof(g_path), "%s", path);
    g_fd = fd;
    pthread_mutex_unlock(&g_mutex);
    if (old >= 0) close(old);
    return 0;
}

const char *dcp_log_path(void) { return g_fd >= 0 ? g_path : ""; }

static void write_line_locked(const char *line, size_t length) {
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "%.*s", (int)length, line);
    if (g_fd < 0) return;
    char text[1200];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    size_t n = strftime(text, sizeof(text), "%H:%M:%S", &tm);
    const int head = snprintf(text + n, sizeof(text) - n, ".%03ld [native] ", ts.tv_nsec / 1000000);
    if (head > 0) n += (size_t)head;
    if (length > sizeof(text) - n - 1) length = sizeof(text) - n - 1;
    memcpy(text + n, line, length);
    n += length;
    text[n++] = '\n';
    /* One write per line, so lines of the two processes never interleave inside each other. */
    if (write(g_fd, text, n) < 0) {
        /* A full disk must not stop logcat output. */
    }
}

/* The captured stdio pipe is drained before any direct line, so both channels keep their real order.
 * Returns 0 once the pipe has no writer left. */
static int drain_stdio_locked(void) {
    if (g_pipe[0] < 0) return 0;
    for (;;) {
        const ssize_t n = read(g_pipe[0], g_pending + g_pending_used, sizeof(g_pending) - g_pending_used);
        if (n == 0) return 0;
        if (n < 0) return errno == EAGAIN || errno == EINTR;
        g_pending_used += (size_t)n;
        size_t start = 0;
        for (size_t i = 0; i < g_pending_used; ++i) {
            if (g_pending[i] == '\n') {
                write_line_locked(g_pending + start, i - start);
                start = i + 1;
            }
        }
        if (start == 0 && g_pending_used == sizeof(g_pending)) {
            write_line_locked(g_pending, g_pending_used);
            g_pending_used = 0;
        } else {
            memmove(g_pending, g_pending + start, g_pending_used - start);
            g_pending_used -= start;
        }
    }
}

void dcp_log_block(const char *text) {
    if (g_pipe[0] >= 0) fflush(stdout); /* outside the lock: a full pipe needs the reader to take it */
    pthread_mutex_lock(&g_mutex);
    drain_stdio_locked();
    while (text && *text) {
        const char *end = strchr(text, '\n');
        const size_t length = end ? (size_t)(end - text) : strlen(text);
        write_line_locked(text, length);
        text += length + (end ? 1 : 0);
    }
    pthread_mutex_unlock(&g_mutex);
}

void dcp_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    dcp_log_block(line);
}

void dcp_log_signal_safe(const char *text, size_t length) {
    if (g_fd >= 0 && write(g_fd, text, length) < 0) {
        /* Nothing else is safe here. */
    }
}

static void *stdio_reader(void *arg) {
    (void)arg;
    struct pollfd ready = {.fd = g_pipe[0], .events = POLLIN};
    for (int open = 1; open;) {
        if (poll(&ready, 1, -1) < 0 && errno != EINTR) break;
        pthread_mutex_lock(&g_mutex);
        open = drain_stdio_locked();
        pthread_mutex_unlock(&g_mutex);
    }
    return NULL;
}

void dcp_log_capture_stdio(void) {
    static int started;
    if (started || pipe2(g_pipe, O_CLOEXEC) != 0) return;
    fcntl(g_pipe[0], F_SETFL, O_NONBLOCK);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(g_pipe[1], STDOUT_FILENO);
    dup2(g_pipe[1], STDERR_FILENO);
    pthread_t thread;
    if (pthread_create(&thread, NULL, stdio_reader, NULL) == 0) {
        pthread_detach(thread);
        started = 1;
    }
}
