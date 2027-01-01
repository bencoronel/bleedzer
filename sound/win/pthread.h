// The little of POSIX threads that the engine uses, on Windows, so that it is written once.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <stdlib.h>
#include <time.h>

typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef HANDLE pthread_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *how) { (void)how; InitializeSRWLock(m); return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive(m); return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive(m); return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *how) { (void)how; InitializeConditionVariable(c); return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { WakeAllConditionVariable(c); return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { SleepConditionVariableSRW(c, m, INFINITE, 0); return 0; }

#define CLOCK_REALTIME TIME_UTC
static inline int clock_gettime(int clock, struct timespec *t) { return timespec_get(t, clock) ? 0 : -1; }
// Not 0 when the time has come, as there.
static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    long long ms = (until->tv_sec - now.tv_sec) * 1000LL + (until->tv_nsec - now.tv_nsec) / 1000000;
    return SleepConditionVariableSRW(c, m, ms > 0 ? (DWORD)ms : 0, 0) ? 0 : 1;
}

typedef struct { void *(*run)(void *); void *with; } pthread_begin;
static inline unsigned __stdcall pthread_first(void *p) {
    pthread_begin b = *(pthread_begin *)p;
    free(p);
    b.run(b.with);
    return 0;
}
static inline int pthread_create(pthread_t *t, const void *how, void *(*run)(void *), void *with) {
    (void)how;
    pthread_begin *b = malloc(sizeof *b);
    if (!b) return 1;
    *b = (pthread_begin){ run, with };
    *t = (HANDLE)_beginthreadex(NULL, 0, pthread_first, b, 0, NULL);
    if (!*t) free(b);
    return *t ? 0 : 1;
}
static inline int pthread_join(pthread_t t, void **out) { (void)out; WaitForSingleObject(t, INFINITE); CloseHandle(t); return 0; }
