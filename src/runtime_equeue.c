/* SPDX-License-Identifier: GPL-2.0-or-later
 * Portable libkernel / libScePosix event queues (equeue) matching shadPS4's OrbisKernelEvent ABI
 * (gpu/shadps4/core/libraries/kernel/equeue.cpp) without Boost.Asio. Used on builds without the desktop
 * GPU video core (Android ARM64 and headless tests); desktop builds keep shadPS4's equeue via dcpgpu_resolve. */
#define _GNU_SOURCE
#include "runtime.h"
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ERR(n) ((int32_t)(UINT32_C(0x80020000) | (n)))
#define EQ_ENOENT ERR(2)
#define EQ_EBADF ERR(9)
#define EQ_ENOMEM ERR(12)
#define EQ_EFAULT ERR(14)
#define EQ_EINVAL ERR(22)
#define EQ_ETIMEDOUT ERR(60)
#define EQ_ENAMETOOLONG ERR(63)
#define EQ_ECANCELED ERR(85)

enum {
    EQ_FILTER_TIMER = -7,
    EQ_FILTER_USER = -11,
    EQ_FILTER_VIDEO_OUT = -13,
    EQ_FILTER_GRAPHICS_CORE = -14,
    EQ_FILTER_HRTIMER = -15,
};

enum {
    EQ_FLAG_ADD = 1u,
    EQ_FLAG_DELETE = 2u,
    EQ_FLAG_ONESHOT = 0x10u,
    EQ_FLAG_CLEAR = 0x20u,
};

typedef struct {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    uint64_t data;
    void *udata;
} GuestKernelEvent;
_Static_assert(sizeof(GuestKernelEvent) == 32, "OrbisKernelEvent layout");

typedef struct {
    int64_t sec;
    int64_t nsec;
} GuestTimespec;

typedef struct {
    int64_t sec;
    int64_t frac;
} GuestBintime;

typedef struct {
    GuestKernelEvent event;
    int triggered;
    int has_timer;
    uint64_t interval_ns;
    uint64_t next_fire_ns;
} EqEntry;

#define MAX_EQUEUES 64
#define MAX_EVENTS 128

/* A deleted queue leaves the table (used = 0) and is closed, but its slot is reused only after every call that
 * acquired it (refs) has returned, so a waiter never sees its mutex reinitialized or another queue's events. */
typedef struct {
    int used;
    int initialized;
    int closed;
    int refs;
    int64_t handle;
    char name[33];
    pthread_mutex_t lock;
    pthread_cond_t cond;
    EqEntry events[MAX_EVENTS];
    size_t count;
} Equeue;

#ifdef _WIN32
#define EQ_WAIT_CLOCK CLOCK_REALTIME
#else
#define EQ_WAIT_CLOCK CLOCK_MONOTONIC
#endif

static pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
static Equeue table[MAX_EQUEUES];
static int32_t next_handle = 0x40000;
static size_t equeues_created, equeue_waits, equeue_triggers;

static uint64_t mono_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static struct timespec cond_deadline_after_ns(uint64_t wait_ns) {
    struct timespec ts;
    clock_gettime(EQ_WAIT_CLOCK, &ts);
    uint64_t sec = wait_ns / UINT64_C(1000000000);
    uint64_t nsec = wait_ns % UINT64_C(1000000000);
    ts.tv_sec += (time_t)sec;
    ts.tv_nsec += (long)nsec;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

static Equeue *find_equeue_locked(int64_t handle) {
    for (size_t i = 0; i < MAX_EQUEUES; ++i)
        if (table[i].used && table[i].handle == handle) return &table[i];
    return NULL;
}

static Equeue *acquire_equeue(int64_t handle) {
    pthread_mutex_lock(&table_lock);
    Equeue *eq = find_equeue_locked(handle);
    if (eq) ++eq->refs;
    pthread_mutex_unlock(&table_lock);
    return eq;
}

static void release_equeue(Equeue *eq) {
    pthread_mutex_lock(&table_lock);
    --eq->refs;
    pthread_mutex_unlock(&table_lock);
}

/* Locks an acquired queue; returns 0 (unlocked) when it was deleted meanwhile. */
static int lock_open_equeue(Equeue *eq) {
    pthread_mutex_lock(&eq->lock);
    if (!eq->closed) return 1;
    pthread_mutex_unlock(&eq->lock);
    return 0;
}

static int supported_filter(int16_t filter) {
    return filter == EQ_FILTER_TIMER || filter == EQ_FILTER_USER || filter == EQ_FILTER_HRTIMER ||
           filter == EQ_FILTER_VIDEO_OUT || filter == EQ_FILTER_GRAPHICS_CORE;
}

static int64_t alloc_equeue(const char *name) {
    pthread_mutex_lock(&table_lock);
    Equeue *slot = NULL;
    for (size_t i = 0; i < MAX_EQUEUES; ++i)
        if (!table[i].used && table[i].refs == 0) { slot = &table[i]; break; }
    if (!slot) {
        pthread_mutex_unlock(&table_lock);
        return -1;
    }
    if (!slot->initialized) {
        pthread_mutex_init(&slot->lock, NULL);
        pthread_condattr_t cattr;
        pthread_condattr_init(&cattr);
        pthread_condattr_setclock(&cattr, EQ_WAIT_CLOCK);
        pthread_cond_init(&slot->cond, &cattr);
        pthread_condattr_destroy(&cattr);
        slot->initialized = 1;
    }
    pthread_mutex_lock(&slot->lock);
    slot->closed = 0;
    slot->count = 0;
    pthread_mutex_unlock(&slot->lock);
    slot->used = 1;
    slot->handle = next_handle++;
    if (name) snprintf(slot->name, sizeof(slot->name), "%s", name);
    else snprintf(slot->name, sizeof(slot->name), "kqueue%d", (int)slot->handle);
    ++equeues_created;
    const int64_t h = slot->handle;
    pthread_mutex_unlock(&table_lock);
    return h;
}

static int add_event_locked(Equeue *eq, const GuestKernelEvent *in, int has_timer, uint64_t interval_ns) {
    const uint64_t now = mono_ns();
    for (size_t i = 0; i < eq->count; ++i) {
        if (eq->events[i].event.ident == in->ident && eq->events[i].event.filter == in->filter) {
            eq->events[i].event.udata = in->udata;
            eq->events[i].has_timer = has_timer;
            eq->events[i].interval_ns = interval_ns;
            if (has_timer) eq->events[i].next_fire_ns = now + interval_ns;
            return 1;
        }
    }
    if (eq->count >= MAX_EVENTS) return 0;
    EqEntry *dst = &eq->events[eq->count++];
    memset(dst, 0, sizeof(*dst));
    dst->event = *in;
    dst->event.data = 0;
    dst->event.flags &= (uint16_t)~EQ_FLAG_ADD;
    if (dst->event.filter != EQ_FILTER_USER) dst->event.flags |= EQ_FLAG_CLEAR;
    dst->has_timer = has_timer;
    dst->interval_ns = interval_ns;
    if (has_timer) dst->next_fire_ns = now + interval_ns;
    return 1;
}

static int remove_event_locked(Equeue *eq, uint64_t ident, int16_t filter) {
    for (size_t i = 0; i < eq->count; ++i) {
        if (eq->events[i].event.ident == ident && eq->events[i].event.filter == filter) {
            memmove(&eq->events[i], &eq->events[i + 1], (eq->count - i - 1) * sizeof(*eq->events));
            --eq->count;
            return 1;
        }
    }
    return 0;
}

static int trigger_event_locked(Equeue *eq, uint64_t ident, int16_t filter, void *udata) {
    int found = 0;
    for (size_t i = 0; i < eq->count; ++i) {
        EqEntry *e = &eq->events[i];
        if (e->event.ident == ident && e->event.filter == filter) {
            e->triggered = 1;
            if (filter == EQ_FILTER_USER) e->event.udata = udata;
            else if (filter == EQ_FILTER_TIMER || filter == EQ_FILTER_HRTIMER) e->event.data++;
            else e->event.data = (uint64_t)(uintptr_t)udata;
            found = 1;
        }
    }
    if (found) {
        __atomic_add_fetch(&equeue_triggers, 1, __ATOMIC_RELAXED);
        pthread_cond_broadcast(&eq->cond);
    }
    return found;
}

static void advance_timers_locked(Equeue *eq, uint64_t now, uint64_t *earliest_next_out) {
    uint64_t earliest = UINT64_MAX;
    for (size_t i = 0; i < eq->count; ++i) {
        EqEntry *e = &eq->events[i];
        if (!e->has_timer) continue;
        if (now >= e->next_fire_ns) {
            e->triggered = 1;
            e->event.data++;
            if (e->event.flags & EQ_FLAG_ONESHOT) {
                e->has_timer = 0;
            } else {
                uint64_t step = e->interval_ns ? e->interval_ns : UINT64_C(1000000);
                e->next_fire_ns += step;
                if (e->next_fire_ns <= now) e->next_fire_ns = now + step;
                if (e->next_fire_ns < earliest) earliest = e->next_fire_ns;
            }
        } else if (e->next_fire_ns < earliest) {
            earliest = e->next_fire_ns;
        }
    }
    if (earliest_next_out) *earliest_next_out = earliest;
}

static int collect_triggered_locked(Equeue *eq, GuestKernelEvent *out, int max_out) {
    int count = 0;
    for (size_t i = 0; i < eq->count && count < max_out;) {
        EqEntry *e = &eq->events[i];
        if (!e->triggered) {
            ++i;
            continue;
        }
        out[count++] = e->event;
        if (e->event.flags & EQ_FLAG_CLEAR) {
            e->triggered = 0;
            e->event.fflags = 0;
            e->event.data = 0;
        }
        if (e->event.flags & EQ_FLAG_ONESHOT) {
            memmove(&eq->events[i], &eq->events[i + 1], (eq->count - i - 1) * sizeof(*eq->events));
            --eq->count;
        } else {
            ++i;
        }
    }
    return count;
}

static int wait_events(Equeue *eq, GuestKernelEvent *ev, int num, const uint32_t *timo_us, int *cancelled_out) {
    __atomic_add_fetch(&equeue_waits, 1, __ATOMIC_RELAXED);
    const uint64_t start = mono_ns();
    const int has_timeout = timo_us != NULL;
    const uint64_t deadline = (has_timeout && *timo_us > 0) ? start + (uint64_t)(*timo_us) * 1000u : UINT64_MAX;
    if (cancelled_out) *cancelled_out = 0;

    pthread_mutex_lock(&eq->lock);
    int count = 0;
    for (;;) {
        if (eq->closed) {
            count = -1;
            break;
        }
        const uint64_t now = mono_ns();
        uint64_t next_timer = UINT64_MAX;
        advance_timers_locked(eq, now, &next_timer);
        count = collect_triggered_locked(eq, ev, num);
        if (count > 0) break;
        if (runtime_is_cancelled()) {
            if (cancelled_out) *cancelled_out = 1;
            break;
        }
        if (has_timeout && *timo_us == 0) break;
        if (has_timeout && now >= deadline) break;

        uint64_t target = deadline < next_timer ? deadline : next_timer;
        const uint64_t cancel_slice = now + UINT64_C(50000000); /* 50 ms cooperative stop check */
        if (target > cancel_slice) target = cancel_slice;
        const uint64_t wait_ns = target > now ? target - now : 1000u;
        const struct timespec ts = cond_deadline_after_ns(wait_ns);
        pthread_cond_timedwait(&eq->cond, &eq->lock, &ts);
    }
    pthread_mutex_unlock(&eq->lock);
    return count;
}

static ABI int32_t eq_create(int64_t *eq_out, const char *name) {
    if (!eq_out || !name) return EQ_EINVAL;
    if (strlen(name) > 32) return EQ_ENAMETOOLONG;
    const int64_t h = alloc_equeue(name);
    if (h < 0) return EQ_ENOMEM;
    *eq_out = h;
    return 0;
}

static ABI int32_t eq_delete(int64_t handle) {
    pthread_mutex_lock(&table_lock);
    Equeue *eq = find_equeue_locked(handle);
    if (!eq) {
        pthread_mutex_unlock(&table_lock);
        return EQ_EBADF;
    }
    eq->used = 0;
    pthread_mutex_lock(&eq->lock);
    eq->closed = 1;
    eq->count = 0;
    pthread_cond_broadcast(&eq->cond);
    pthread_mutex_unlock(&eq->lock);
    pthread_mutex_unlock(&table_lock);
    return 0;
}

static ABI int32_t eq_wait(int64_t handle, GuestKernelEvent *ev, int num, int *out, uint32_t *timo) {
    Equeue *eq = acquire_equeue(handle);
    if (!eq) return EQ_EBADF;
    if (!ev || num < 1) {
        release_equeue(eq);
        if (!ev) return EQ_EFAULT;
        if (out) *out = 0;
        return EQ_EINVAL;
    }
    int cancelled = 0;
    runtime_thread_wait_begin("event queue", (uint64_t)handle, __builtin_return_address(0));
    const int count = wait_events(eq, ev, num, timo, &cancelled);
    runtime_thread_wait_end();
    release_equeue(eq);
    if (count < 0) {
        if (out) *out = 0;
        return EQ_EBADF;
    }
    if (out) *out = count;
    if (cancelled && count == 0) return EQ_ECANCELED;
    return count == 0 ? EQ_ETIMEDOUT : 0;
}

/* Runs `op` on the open queue under its lock: EBADF when the handle is unknown or the queue was deleted meanwhile. */
#define EQ_LOCKED_OP(handle, ok_result, fail_result, op)                                                             \
    do {                                                                                                         \
        Equeue *eq_ = acquire_equeue(handle);                                                                    \
        if (!eq_) return EQ_EBADF;                                                                               \
        if (!lock_open_equeue(eq_)) {                                                                            \
            release_equeue(eq_);                                                                                 \
            return EQ_EBADF;                                                                                     \
        }                                                                                                        \
        Equeue *const eq = eq_;                                                                                  \
        const int ok_ = (op);                                                                                    \
        pthread_mutex_unlock(&eq->lock);                                                                         \
        release_equeue(eq);                                                                                      \
        return ok_ ? (ok_result) : (fail_result);                                                                \
    } while (0)

static ABI int32_t eq_add_user(int64_t handle, int id) {
    GuestKernelEvent ev = {.ident = (uint64_t)(int64_t)id, .filter = EQ_FILTER_USER, .flags = EQ_FLAG_ADD};
    EQ_LOCKED_OP(handle, 0, EQ_ENOMEM, add_event_locked(eq, &ev, 0, 0));
}

static ABI int32_t eq_add_user_edge(int64_t handle, int id) {
    GuestKernelEvent ev = {
        .ident = (uint64_t)(int64_t)id, .filter = EQ_FILTER_USER, .flags = EQ_FLAG_ADD | EQ_FLAG_CLEAR};
    EQ_LOCKED_OP(handle, 0, EQ_ENOMEM, add_event_locked(eq, &ev, 0, 0));
}

static ABI int32_t eq_trigger_user(int64_t handle, int id, void *udata) {
    EQ_LOCKED_OP(handle, 0, EQ_ENOENT, trigger_event_locked(eq, (uint64_t)(int64_t)id, EQ_FILTER_USER, udata));
}

static ABI int32_t eq_delete_user(int64_t handle, int id) {
    EQ_LOCKED_OP(handle, 0, EQ_ENOENT, remove_event_locked(eq, (uint64_t)(int64_t)id, EQ_FILTER_USER));
}

static int add_timer_locked(Equeue *eq, const GuestKernelEvent *ev, uint64_t interval_ns) {
    const int ok = add_event_locked(eq, ev, 1, interval_ns);
    pthread_cond_broadcast(&eq->cond);
    return ok;
}

static ABI int32_t eq_add_timer(int64_t handle, int id, uint32_t usec, void *udata) {
    GuestKernelEvent ev = {
        .ident = (uint64_t)(uint32_t)id, .filter = EQ_FILTER_TIMER, .flags = EQ_FLAG_ADD, .udata = udata};
    EQ_LOCKED_OP(handle, 0, EQ_ENOMEM, add_timer_locked(eq, &ev, (uint64_t)usec * 1000u));
}

static ABI int32_t eq_delete_timer(int64_t handle, int id) {
    EQ_LOCKED_OP(handle, 0, EQ_ENOENT, remove_event_locked(eq, (uint64_t)(uint32_t)id, EQ_FILTER_TIMER));
}

static ABI int32_t eq_add_hrtimer(int64_t handle, int id, const GuestTimespec *ts, void *udata) {
    pthread_mutex_lock(&table_lock);
    const int known = find_equeue_locked(handle) != NULL;
    pthread_mutex_unlock(&table_lock);
    if (!known) return EQ_EBADF;
    if (!ts || ts->sec < 0 || ts->nsec < 0) return EQ_EINVAL;
    const uint64_t ns = (uint64_t)ts->sec * UINT64_C(1000000000) + (uint64_t)ts->nsec;
    GuestKernelEvent ev = {.ident = (uint64_t)(int64_t)id,
                           .filter = EQ_FILTER_HRTIMER,
                           .flags = EQ_FLAG_ADD | EQ_FLAG_ONESHOT,
                           .udata = udata};
    EQ_LOCKED_OP(handle, 0, EQ_ENOMEM, add_timer_locked(eq, &ev, ns));
}

static ABI int32_t eq_delete_hrtimer(int64_t handle, int id) {
    EQ_LOCKED_OP(handle, 0, EQ_ENOENT, remove_event_locked(eq, (uint64_t)(int64_t)id, EQ_FILTER_HRTIMER));
}

static ABI void *eq_get_udata(const GuestKernelEvent *ev) { return ev ? ev->udata : NULL; }
static ABI uint64_t eq_get_id(const GuestKernelEvent *ev) { return ev ? ev->ident : 0; }
static ABI int32_t eq_get_filter(const GuestKernelEvent *ev) { return ev ? (int32_t)ev->filter : 0; }
static ABI uint64_t eq_get_data(const GuestKernelEvent *ev) { return ev ? ev->data : 0; }

static ABI int32_t posix_kqueue(void) {
    const int64_t h = alloc_equeue(NULL);
    if (h < 0) {
        *runtime_errno() = 12; /* ENOMEM */
        return -1;
    }
    return (int32_t)h;
}

/* Called with eq->lock held; releases it before waiting. */
static int32_t kevent_on_queue(Equeue *eq, const GuestKernelEvent *changelist, uint64_t nchanges,
                               GuestKernelEvent *eventlist, uint64_t nevents, const GuestTimespec *timeout) {
    for (uint64_t i = 0; i < nchanges; ++i) {
        const GuestKernelEvent ev = changelist[i];
        if (!supported_filter(ev.filter)) continue;
        if (ev.flags & EQ_FLAG_ADD) {
            int has_timer = 0;
            uint64_t interval_ns = 0;
            if (ev.filter == EQ_FILTER_TIMER) {
                has_timer = 1;
                interval_ns = ev.data * UINT64_C(1000000);
            } else if (ev.filter == EQ_FILTER_HRTIMER && ev.data) {
                const GuestBintime *bt = (const GuestBintime *)(uintptr_t)ev.data;
                const uint64_t nsec = (UINT64_C(1000000000) * ((uint64_t)bt->frac >> 32)) >> 32;
                has_timer = 1;
                interval_ns = (uint64_t)bt->sec * UINT64_C(1000000000) + nsec;
            }
            if (!add_event_locked(eq, &ev, has_timer, interval_ns)) {
                pthread_mutex_unlock(&eq->lock);
                *runtime_errno() = 12;
                return -1;
            }
        }
        if (ev.flags & EQ_FLAG_DELETE) {
            if (!remove_event_locked(eq, ev.ident, ev.filter)) {
                pthread_mutex_unlock(&eq->lock);
                *runtime_errno() = 2;
                return -1;
            }
        }
        if (ev.filter == EQ_FILTER_USER && ev.fflags == 0x1000000u) {
            if (!trigger_event_locked(eq, ev.ident, EQ_FILTER_USER, ev.udata)) {
                pthread_mutex_unlock(&eq->lock);
                *runtime_errno() = 2;
                return -1;
            }
        }
    }
    pthread_mutex_unlock(&eq->lock);

    if (!nevents || !eventlist) return 0;
    uint32_t micros = 0;
    const uint32_t *timo_ptr = NULL;
    if (timeout) {
        const uint64_t total_us = (uint64_t)timeout->sec * 1000000u + (uint64_t)timeout->nsec / 1000u;
        micros = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
        timo_ptr = &micros;
    }
    const int count = wait_events(eq, eventlist, (int)nevents, timo_ptr, NULL);
    if (count < 0) {
        *runtime_errno() = 9; /* EBADF: deleted while waiting */
        return -1;
    }
    return count;
}

static ABI int32_t posix_kevent(int32_t handle, const GuestKernelEvent *changelist, uint64_t nchanges,
                                GuestKernelEvent *eventlist, uint64_t nevents, const GuestTimespec *timeout) {
    Equeue *eq = acquire_equeue((int64_t)handle);
    if (eq && !lock_open_equeue(eq)) {
        release_equeue(eq);
        eq = NULL;
    }
    if (!eq) {
        *runtime_errno() = 9; /* EBADF */
        return -1;
    }
    const int32_t result = kevent_on_queue(eq, changelist, nchanges, eventlist, nevents, timeout);
    release_equeue(eq);
    return result;
}

void runtime_equeue_cancel_all(void) {
    pthread_mutex_lock(&table_lock);
    for (size_t i = 0; i < MAX_EQUEUES; ++i) {
        if (!table[i].used) continue;
        pthread_mutex_lock(&table[i].lock);
        pthread_cond_broadcast(&table[i].cond);
        pthread_mutex_unlock(&table[i].lock);
    }
    pthread_mutex_unlock(&table_lock);
}

void runtime_equeue_report(void) {
    printf("Runtime: equeues created=%zu, waits=%zu, triggers=%zu\n", equeues_created,
           __atomic_load_n(&equeue_waits, __ATOMIC_RELAXED), __atomic_load_n(&equeue_triggers, __ATOMIC_RELAXED));
}

uintptr_t runtime_equeue_resolve(const char *name) {
    static const struct { const char *nid; void *fn; } exports[] = {
        {"nh2IFMgKTv8#libkernel", posix_kqueue},
        {"RW-GEfpnsqg#libkernel", posix_kevent},
        {"D0OdFMjp46I#libkernel", eq_create},
        {"jpFjmgAC5AE#libkernel", eq_delete},
        {"fzyMKs9kim0#libkernel", eq_wait},
        {"vz+pg2zdopI#libkernel", eq_get_udata},
        {"4R6-OvI2cEA#libkernel", eq_add_user},
        {"WDszmSbWuDk#libkernel", eq_add_user_edge},
        {"R74tt43xP6k#libkernel", eq_add_hrtimer},
        {"J+LF6LwObXU#libkernel", eq_delete_hrtimer},
        {"57ZK+ODEXWY#libkernel", eq_add_timer},
        {"YWQFUyXIVdU#libkernel", eq_delete_timer},
        {"F6e0kwo4cnk#libkernel", eq_trigger_user},
        {"LJDwdSNTnDg#libkernel", eq_delete_user},
        {"mJ7aghmgvfc#libkernel", eq_get_id},
        {"23CPPI1tyBY#libkernel", eq_get_filter},
        {"kwGyyjohI50#libkernel", eq_get_data},
    };
    for (size_t i = 0; i < sizeof(exports) / sizeof(*exports); ++i)
        if (!strcmp(name, exports[i].nid)) return (uintptr_t)exports[i].fn;
    return 0;
}
