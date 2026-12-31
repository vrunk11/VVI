/*
 * thread.h - threads, locks and signals, the same on every system
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_THREAD_H
#define VVI_THREAD_H

#ifdef _WIN32
#include <windows.h>

typedef HANDLE VviThread;
typedef SRWLOCK VviLock;
typedef CONDITION_VARIABLE VviSignal;
#define VVI_LOCK_INIT SRWLOCK_INIT
#define VVI_SIGNAL_INIT CONDITION_VARIABLE_INIT
#else
#include <pthread.h>

typedef pthread_t VviThread;
typedef pthread_mutex_t VviLock;
typedef pthread_cond_t VviSignal;
#define VVI_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define VVI_SIGNAL_INIT PTHREAD_COND_INITIALIZER
#endif

/* Locks and signals start with these values, and need nothing at the end */
void vvi_lock(VviLock *lock);
void vvi_unlock(VviLock *lock);
/* Leaves the lock while it waits, and may return for no reason */
void vvi_wait(VviSignal *signal, VviLock *lock);
/* Wakes all those that wait */
void vvi_wake(VviSignal *signal);

/* Returns whether it started. `context` has to last as long as the thread. */
int vvi_thread_start(VviThread *thread, void (*work)(void *context), void *context);
void vvi_thread_join(VviThread thread);

#endif
