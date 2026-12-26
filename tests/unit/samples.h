/*
 * samples.h - samples of a test picture, read and written by FFmpeg rather than by vvi
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_SAMPLES_H
#define VVI_SAMPLES_H

#include <string.h>

#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>

static inline int sample_width(const AVFrame *frame, int component)
{
    int shift = component == 1 || component == 2 ?
                av_pix_fmt_desc_get(frame->format)->log2_chroma_w : 0;

    return -(-frame->width >> shift);
}

static inline int sample_height(const AVFrame *frame, int component)
{
    int shift = component == 1 || component == 2 ?
                av_pix_fmt_desc_get(frame->format)->log2_chroma_h : 0;

    return -(-frame->height >> shift);
}

static inline int sample_get(const AVFrame *frame, int component, int x, int y)
{
    uint16_t value;

    av_read_image_line2(&value, (const uint8_t **)frame->data, frame->linesize,
                        av_pix_fmt_desc_get(frame->format), x, y, component, 1, 0, 2);
    return value;
}

/* A picture whose samples are given by a function */
static inline AVFrame *frame_new(enum AVPixelFormat pixels, int width, int height,
                                 int (*sample)(int depth, int component, int x, int y))
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);
    AVFrame *frame = av_frame_alloc();

    if (!frame)
        return NULL;
    frame->format = pixels;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame, 0) < 0) {
        av_frame_free(&frame);
        return NULL;
    }
    /* the function of FFmpeg adds bits to those already there */
    for (int i = 0; i < AV_NUM_DATA_POINTERS && frame->buf[i]; i++)
        memset(frame->buf[i]->data, 0, frame->buf[i]->size);
    for (int i = 0; i < format->nb_components; i++)
        for (int y = 0; y < sample_height(frame, i); y++)
            for (int x = 0; x < sample_width(frame, i); x++) {
                uint16_t value = (uint16_t)sample(format->comp[i].depth, i, x, y);

                av_write_image_line2(&value, frame->data, frame->linesize, format, x, y, i, 1, 2);
            }
    return frame;
}

#endif
