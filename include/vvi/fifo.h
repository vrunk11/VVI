/*
 * fifo.h - bounded first-in first-out queue of decoded pictures
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_FIFO_H
#define VVI_FIFO_H

#include <libavutil/frame.h>

typedef struct VviFifo VviFifo;

VviFifo *vvi_fifo_new(int capacity);
/* Frees the queue and the pictures still in it */
void vvi_fifo_free(VviFifo *fifo);

int vvi_fifo_size(const VviFifo *fifo);
int vvi_fifo_full(const VviFifo *fifo);

/* Takes over the picture held by frame (frame is left empty).
   Returns 0, or a negative AVERROR (the queue is full, or no memory). */
int vvi_fifo_push(VviFifo *fifo, AVFrame *frame);

/* Oldest picture, now owned by the caller, or NULL when the queue is empty */
AVFrame *vvi_fifo_pop(VviFifo *fifo);

#endif
