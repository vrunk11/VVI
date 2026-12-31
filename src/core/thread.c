/*
 * thread.c - threads, locks and signals, the same on every system
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/mem.h>

#include "thread.h"

typedef struct Start {
    void (*work)(void *context);
    void *context;
} Start;

static void begin(void *opaque)
{
    const Start start = *(Start *)opaque;

    av_free(opaque);
    start.work(start.context);
}

#ifdef _WIN32
void vvi_lock(VviLock *lock) { AcquireSRWLockExclusive(lock); }
void vvi_unlock(VviLock *lock) { ReleaseSRWLockExclusive(lock); }
void vvi_wake(VviSignal *signal) { WakeAllConditionVariable(signal); }

void vvi_wait(VviSignal *signal, VviLock *lock)
{
    SleepConditionVariableSRW(signal, lock, INFINITE, 0);
}

static DWORD WINAPI enter(void *start)
{
    begin(start);
    return 0;
}

static int create(VviThread *thread, Start *start)
{
    *thread = CreateThread(NULL, 0, enter, start, 0, NULL);
    return *thread != NULL;
}

void vvi_thread_join(VviThread thread)
{
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}
#else
void vvi_lock(VviLock *lock) { pthread_mutex_lock(lock); }
void vvi_unlock(VviLock *lock) { pthread_mutex_unlock(lock); }
void vvi_wake(VviSignal *signal) { pthread_cond_broadcast(signal); }
void vvi_wait(VviSignal *signal, VviLock *lock) { pthread_cond_wait(signal, lock); }

static void *enter(void *start)
{
    begin(start);
    return NULL;
}

static int create(VviThread *thread, Start *start)
{
    return !pthread_create(thread, NULL, enter, start);
}

void vvi_thread_join(VviThread thread) { pthread_join(thread, NULL); }
#endif

int vvi_thread_start(VviThread *thread, void (*work)(void *context), void *context)
{
    Start *start = av_malloc(sizeof(*start));

    if (!start)
        return 0;
    *start = (Start){ work, context };
    if (create(thread, start))
        return 1;
    av_free(start);
    return 0;
}
