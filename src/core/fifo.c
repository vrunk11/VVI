/*
 * fifo.c - bounded first-in first-out queue of decoded pictures
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/error.h>
#include <libavutil/mem.h>

#include "vvi/fifo.h"

struct VviFifo {
    AVFrame **slot;
    int capacity;
    int first;
    int size;
};

VviFifo *vvi_fifo_new(int capacity)
{
    VviFifo *fifo = capacity > 0 ? av_mallocz(sizeof(*fifo)) : NULL;

    if (!fifo)
        return NULL;
    fifo->slot = av_calloc(capacity, sizeof(*fifo->slot));
    if (!fifo->slot) {
        av_free(fifo);
        return NULL;
    }
    fifo->capacity = capacity;
    return fifo;
}

void vvi_fifo_free(VviFifo *fifo)
{
    AVFrame *frame;

    if (!fifo)
        return;
    while ((frame = vvi_fifo_pop(fifo)))
        av_frame_free(&frame);
    av_free(fifo->slot);
    av_free(fifo);
}

int vvi_fifo_size(const VviFifo *fifo)
{
    return fifo->size;
}

int vvi_fifo_full(const VviFifo *fifo)
{
    return fifo->size == fifo->capacity;
}

int vvi_fifo_push(VviFifo *fifo, AVFrame *frame)
{
    AVFrame *held;

    if (vvi_fifo_full(fifo))
        return AVERROR(ENOSPC);
    held = av_frame_alloc();
    if (!held)
        return AVERROR(ENOMEM);
    av_frame_move_ref(held, frame);
    fifo->slot[(fifo->first + fifo->size++) % fifo->capacity] = held;
    return 0;
}

AVFrame *vvi_fifo_pop(VviFifo *fifo)
{
    AVFrame *frame;

    if (!fifo->size)
        return NULL;
    frame = fifo->slot[fifo->first];
    fifo->first = (fifo->first + 1) % fifo->capacity;
    fifo->size--;
    return frame;
}
