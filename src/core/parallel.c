/*
 * parallel.c - sharing the lines of a picture between the processors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <libavutil/common.h>
#include <libavutil/cpu.h>

#include "parallel.h"

typedef struct Share {
    VviPart work;
    void *context;
    int part, parts;
} Share;

#ifdef _WIN32
typedef HANDLE Thread;

static DWORD WINAPI enter(void *opaque)
{
    const Share *share = opaque;

    share->work(share->context, share->part, share->parts);
    return 0;
}

static int start(Thread *thread, Share *share)
{
    *thread = CreateThread(NULL, 0, enter, share, 0, NULL);
    return *thread != NULL;
}

static void wait_for(Thread thread)
{
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}
#else
typedef pthread_t Thread;

static void *enter(void *opaque)
{
    const Share *share = opaque;

    share->work(share->context, share->part, share->parts);
    return NULL;
}

static int start(Thread *thread, Share *share)
{
    return !pthread_create(thread, NULL, enter, share);
}

static void wait_for(Thread thread)
{
    pthread_join(thread, NULL);
}
#endif

int vvi_parallel_parts(void)
{
    return av_clip(av_cpu_count(), 1, VVI_MOST_THREADS);
}

void vvi_parallel(VviPart work, void *context, int parts)
{
    Share shares[VVI_MOST_THREADS];
    Thread threads[VVI_MOST_THREADS];
    int started[VVI_MOST_THREADS] = { 0 };

    parts = av_clip(parts, 1, VVI_MOST_THREADS);
    for (int i = 1; i < parts; i++) {
        shares[i] = (Share){ work, context, i, parts };
        started[i] = start(&threads[i], &shares[i]);
    }
    work(context, 0, parts);
    for (int i = 1; i < parts; i++) {
        if (started[i])
            wait_for(threads[i]);
        else
            work(context, i, parts);
    }
}
