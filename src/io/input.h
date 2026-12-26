/*
 * input.h - reading and decoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_INPUT_H
#define VVI_INPUT_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#include "vvi/format.h"
#include "timeline.h"

typedef struct VviInput {
    AVFormatContext *format;
    AVCodecContext *decoder;
    int video;              /* index of the video stream that is decoded */
    int64_t start;          /* first timestamp of the input, in AV_TIME_BASE units */
    int64_t next_pts;       /* expected timestamp of the next picture */
    int64_t damaged;        /* packets the decoder refused */
    VviTimeline timeline;
} VviInput;

int vvi_input_open(VviInput *input, const char *path);
void vvi_input_close(VviInput *input);

/* Next packet of the file. Timestamps that restart or leap in the middle of a
   DVD or transport stream are made continuous. Returns 0 or an AVERROR. */
int vvi_input_read(VviInput *input, AVPacket *packet);
/* Sends a video packet to the decoder; NULL drains it */
int vvi_input_send(VviInput *input, const AVPacket *packet);
/* Next decoded picture, timestamps in the video stream's time base, starting
   at the input's start. Returns 0, AVERROR(EAGAIN) when the decoder needs a
   packet, AVERROR_EOF when it is drained, or another error. */
int vvi_input_receive(VviInput *input, AVFrame *frame);

/* Format of the decoded pictures, from the first of them */
VviFormat vvi_input_format(const VviInput *input, const AVFrame *frame);

#endif
