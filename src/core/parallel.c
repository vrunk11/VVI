/*
 * parallel.c - sharing the lines of a picture between the processors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/common.h>
#include <libavutil/cpu.h>

#include "parallel.h"
#include "thread.h"

/* One work at a time. Whoever is free takes the next part, the caller too: a thread that is slow
   to wake up delays nobody. */
static struct Pool {
    VviLock lock;
    VviSignal ready;        /* there are parts to take, or the threads have to end */
    VviSignal done;         /* the last part is */
    VviPart work;
    void *context;
    int parts, taken, finished;
    int busy;
    int closing;
    VviThread threads[VVI_MOST_THREADS];
    int count;
} pool = { .lock = VVI_LOCK_INIT, .ready = VVI_SIGNAL_INIT, .done = VVI_SIGNAL_INIT };

/* Those who opened the pool; `door` is held while the threads start or end */
static VviLock door = VVI_LOCK_INIT;
static int users;

/* Does parts until none is left to take. The pool is locked before and after. */
static void take_parts(void)
{
    while (pool.taken < pool.parts) {
        const int part = pool.taken++;

        vvi_unlock(&pool.lock);
        pool.work(pool.context, part, pool.parts);
        vvi_lock(&pool.lock);
        if (++pool.finished == pool.parts)
            vvi_wake(&pool.done);
    }
}

static void serve(void *unused)
{
    (void)unused;
    vvi_lock(&pool.lock);
    while (!pool.closing) {
        take_parts();
        if (!pool.closing)
            vvi_wait(&pool.ready, &pool.lock);
    }
    vvi_unlock(&pool.lock);
}

void vvi_parallel_open(void)
{
    vvi_lock(&door);
    if (!users++)
        while (pool.count < vvi_parallel_parts() - 1 &&
               vvi_thread_start(&pool.threads[pool.count], serve, NULL))
            pool.count++;
    vvi_unlock(&door);
}

void vvi_parallel_close(void)
{
    vvi_lock(&door);
    if (!--users) {
        vvi_lock(&pool.lock);
        pool.closing = 1;
        vvi_wake(&pool.ready);
        vvi_unlock(&pool.lock);
        while (pool.count)
            vvi_thread_join(pool.threads[--pool.count]);
        pool.closing = 0;
    }
    vvi_unlock(&door);
}

int vvi_parallel_parts(void)
{
    return av_clip(av_cpu_count(), 1, VVI_MOST_THREADS);
}

void vvi_parallel(VviPart work, void *context, int parts)
{
    int busy;

    vvi_lock(&pool.lock);
    /* another chain is at work, or this is a part of one */
    busy = pool.busy;
    if (!busy) {
        pool.busy = 1;
        pool.work = work;
        pool.context = context;
        pool.parts = parts;
        pool.taken = pool.finished = 0;
        vvi_wake(&pool.ready);
        take_parts();
        while (pool.finished < parts)
            vvi_wait(&pool.done, &pool.lock);
        pool.parts = pool.taken = pool.busy = 0;
    }
    vvi_unlock(&pool.lock);
    for (int part = 0; busy && part < parts; part++)
        work(context, part, parts);
}

typedef struct Lines {
    const VviPicture *shape;
    VviLineWork work;
    void *context;
} Lines;

static void do_lines(void *opaque, int part, int parts)
{
    const Lines *lines = opaque;

    for (int i = 0; i < lines->shape->count; i++) {
        const int height = lines->shape->planes[i].height;

        for (int y = vvi_part_start(height, part, parts);
             y < vvi_part_start(height, part + 1, parts); y++)
            lines->work(lines->context, part, i, y);
    }
}

void vvi_parallel_lines(const VviPicture *shape, VviLineWork work, void *context)
{
    Lines lines = { shape, work, context };

    vvi_parallel(do_lines, &lines, vvi_parallel_parts());
}
