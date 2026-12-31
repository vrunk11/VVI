/*
 * memory.c - the memory of pictures, kept from one to the next
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <string.h>

#include <libavutil/buffer.h>
#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>

#include "memory.h"
#include "thread.h"

/* Before each block, its size. As much as the alignment, which it keeps. */
#define HEAD 64
/* Blocks at rest: a few pictures, the oldest leaves for a new one */
#define MOST_SPARE 16

static VviLock lock = VVI_LOCK_INIT;
static int users;
static uint8_t *spare[MOST_SPARE];      /* the oldest first */
static int spare_count;

static size_t size_of(const uint8_t *whole)
{
    return *(const size_t *)whole;
}

static void remove_spare(int index)
{
    spare_count--;
    memmove(spare + index, spare + index + 1, (spare_count - index) * sizeof(*spare));
}

void vvi_memory_open(void)
{
    vvi_lock(&lock);
    users++;
    vvi_unlock(&lock);
}

void vvi_memory_close(void)
{
    vvi_lock(&lock);
    if (!--users)
        while (spare_count)
            av_free(spare[--spare_count]);
    vvi_unlock(&lock);
}

void *vvi_block_new(size_t size)
{
    uint8_t *whole = NULL;

    vvi_lock(&lock);
    /* the latest may still be in the cache of the processor */
    for (int i = spare_count - 1; i >= 0 && !whole; i--)
        if (size_of(spare[i]) == size) {
            whole = spare[i];
            remove_spare(i);
        }
    vvi_unlock(&lock);
    if (!whole && size <= SIZE_MAX - HEAD && (whole = av_malloc(size + HEAD)))
        *(size_t *)whole = size;
    return whole ? whole + HEAD : NULL;
}

void vvi_block_free(void *block)
{
    uint8_t *leaves = block ? (uint8_t *)block - HEAD : NULL;

    if (!block)
        return;
    vvi_lock(&lock);
    if (users) {
        uint8_t *kept = leaves;

        leaves = NULL;
        if (spare_count == MOST_SPARE) {
            leaves = spare[0];
            remove_spare(0);
        }
        spare[spare_count++] = kept;
    }
    vvi_unlock(&lock);
    av_free(leaves);
}

static void free_buffer(void *unused, uint8_t *data)
{
    (void)unused;
    vvi_block_free(data);
}

int vvi_frame_get_buffer(AVFrame *frame)
{
    /* what codecs may read beyond the picture, as FFmpeg leaves it */
    const int height = FFALIGN(frame->height, 32), beyond = HEAD;
    ptrdiff_t strides[4];
    size_t sizes[4], size = 0;
    uint8_t *data;
    int ret = av_image_fill_linesizes(frame->linesize, frame->format,
                                      FFALIGN(frame->width, HEAD));

    if (ret < 0)
        return ret;
    for (int i = 0; i < 4; i++)
        strides[i] = frame->linesize[i] = FFALIGN(frame->linesize[i], HEAD);
    if ((ret = av_image_fill_plane_sizes(sizes, frame->format, height, strides)) < 0)
        return ret;
    for (int i = 0; i < 4; i++)
        size += sizes[i] ? FFALIGN(sizes[i] + beyond, HEAD) : 0;
    if (!(data = vvi_block_new(size)))
        return AVERROR(ENOMEM);
    if (!(frame->buf[0] = av_buffer_create(data, size, free_buffer, NULL, 0))) {
        vvi_block_free(data);
        return AVERROR(ENOMEM);
    }
    for (int i = 0; i < 4 && sizes[i]; i++) {
        frame->data[i] = data;
        data += FFALIGN(sizes[i] + beyond, HEAD);
    }
    frame->extended_data = frame->data;
    return 0;
}
