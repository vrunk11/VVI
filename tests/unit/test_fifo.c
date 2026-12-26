/*
 * test_fifo.c - the picture queue keeps the order and its limit
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>

#include "vvi/fifo.h"

#define CHECK(condition) \
    do { if (!(condition)) { fprintf(stderr, "failed: %s\n", #condition); return 1; } } while (0)

static int push(VviFifo *queue, int64_t pts)
{
    AVFrame *frame = av_frame_alloc();
    int ret;

    frame->format = 0;
    frame->width = frame->height = 16;
    if (av_frame_get_buffer(frame, 0) < 0)
        return -1;
    frame->pts = pts;
    ret = vvi_fifo_push(queue, frame);
    av_frame_free(&frame);
    return ret;
}

int main(void)
{
    VviFifo *queue = vvi_fifo_new(3);
    int64_t next = 0, expected = 0;

    CHECK(queue);
    CHECK(!vvi_fifo_pop(queue));
    /* go round the ring several times */
    for (int turn = 0; turn < 5; turn++) {
        while (!vvi_fifo_full(queue))
            CHECK(push(queue, next++) == 0);
        CHECK(push(queue, -1) < 0);
        for (int i = 0; i < 2; i++) {
            AVFrame *frame = vvi_fifo_pop(queue);
            CHECK(frame && frame->pts == expected++);
            av_frame_free(&frame);
        }
    }
    CHECK(vvi_fifo_size(queue) == 1);
    vvi_fifo_free(queue);
    return 0;
}
