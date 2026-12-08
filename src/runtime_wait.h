/* Host waits that give up once a cooperative stop is requested, so a stopped Android boot can drain its guest threads.
 * With no predicate (desktop) each one is the plain pthread call. */
#ifndef DCP_RUNTIME_WAIT_H
#define DCP_RUNTIME_WAIT_H

#include <errno.h>
#include <pthread.h>
#include <time.h>

typedef int (*DcpCancelled)(void);
#ifdef __ANDROID__
#define DCP_CANCELLED runtime_is_cancelled
#else
#define DCP_CANCELLED ((DcpCancelled)0)
#endif
#define DCP_WAIT_SLICE_NS 50000000L

static inline int dcp_stopped(DcpCancelled cancelled) { return cancelled && cancelled(); }

static inline struct timespec dcp_wait_slice(clockid_t clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    t.tv_nsec += DCP_WAIT_SLICE_NS;
    if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; ++t.tv_sec; }
    return t;
}

/* Only for a condition kept as state under `mutex`: a slice may expire while a signal is sent, so 0 means "look
 * again". Returns ETIMEDOUT at `deadline` (NULL for none) and ECANCELED once stopped. */
static inline int dcp_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *deadline,
                                clockid_t clock, DcpCancelled cancelled) {
    if (!cancelled) return deadline ? pthread_cond_timedwait(cond, mutex, deadline) : pthread_cond_wait(cond, mutex);
    if (cancelled()) return ECANCELED;
    const struct timespec slice = dcp_wait_slice(clock);
    if (deadline && (deadline->tv_sec < slice.tv_sec ||
                     (deadline->tv_sec == slice.tv_sec && deadline->tv_nsec <= slice.tv_nsec)))
        return pthread_cond_timedwait(cond, mutex, deadline);
    const int e = pthread_cond_timedwait(cond, mutex, &slice);
    return e == ETIMEDOUT ? 0 : e;
}

static inline int dcp_mutex_lock(pthread_mutex_t *mutex, DcpCancelled cancelled) {
    if (!cancelled) return pthread_mutex_lock(mutex);
    int e = pthread_mutex_trylock(mutex);
    while (e == EBUSY || e == ETIMEDOUT) {
        if (cancelled()) return ECANCELED;
        const struct timespec slice = dcp_wait_slice(CLOCK_REALTIME);
        e = pthread_mutex_timedlock(mutex, &slice);
    }
    return e;
}

static inline int dcp_rwlock_lock(pthread_rwlock_t *lock, int writer, DcpCancelled cancelled) {
    if (!cancelled) return writer ? pthread_rwlock_wrlock(lock) : pthread_rwlock_rdlock(lock);
    int e = writer ? pthread_rwlock_trywrlock(lock) : pthread_rwlock_tryrdlock(lock);
    while (e == EBUSY || e == ETIMEDOUT) {
        if (cancelled()) return ECANCELED;
        const struct timespec slice = dcp_wait_slice(CLOCK_REALTIME);
        e = writer ? pthread_rwlock_timedwrlock(lock, &slice) : pthread_rwlock_timedrdlock(lock, &slice);
    }
    return e;
}
#endif
