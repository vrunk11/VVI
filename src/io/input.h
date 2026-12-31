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
    AVRational stretch;     /* every time is multiplied by it, see cadence.h; 1/1 at first */
    int64_t next_pts;       /* expected timestamp of the next picture */
    int64_t last_pts;       /* of the last one, once there is one */
    int64_t damaged;        /* packets the decoder refused */
    int fields_reported;    /* said once */
    int rows;               /* that cropping keeps together: 2 with fields; 0: not known yet */
    uint32_t hidden[4];     /* edges of the last picture that are not to be shown: top, bottom,
                               left, right */
    int keeps_hidden;       /* they stay in the pictures */
    AVRational aspect;      /* shape of the picture on screen, whatever the source says; 0: that */
    VviTimeline timeline;
} VviInput;

int vvi_input_open(VviInput *input, const char *path);
void vvi_input_close(VviInput *input);

/* Next packet of the file. Timestamps that restart or leap in the middle of a
   DVD or transport stream are made continuous. Returns 0 or an AVERROR. */
int vvi_input_read(VviInput *input, AVPacket *packet);
/* The packets of the video will be written as they are: gives a timestamp to those that
   have none, as on DVD. To be called before the first one is read. */
void vvi_input_keep_packets(VviInput *input);
/* Sends a video packet to the decoder; NULL drains it */
int vvi_input_send(VviInput *input, const AVPacket *packet);
/* Next decoded picture, timestamps in VVI_TIME_BASE, always increasing,
   starting at the input's start. Returns 0, AVERROR(EAGAIN) when the decoder needs a
   packet, AVERROR_EOF when it is drained, or another error. */
int vvi_input_receive(VviInput *input, AVFrame *frame);

/* Does the last picture have edges that are not to be shown? */
int vvi_input_hides(const VviInput *input);
/* Does the container hide some, whatever the video says? */
int vvi_input_container_hides(const VviInput *input);
/* Finds the edges of the first picture without moving in the input: it is opened once more.
   Returns 0 or an AVERROR. */
int vvi_input_find_hidden(const VviInput *input, uint32_t edges[4]);

/* Pictures per second the source says it has; 0/1 when it does not */
AVRational vvi_input_rate(const VviInput *input);
/* The rate the timestamps are made of: the one above, or, when the rate changes on
   the way, the one that all the pictures fit in */
AVRational vvi_input_base_rate(const VviInput *input);
/* Does the source say that its rate changes on the way? */
int vvi_input_is_variable(const VviInput *input);
/* Format of the decoded pictures, from the first of them */
VviFormat vvi_input_format(const VviInput *input, const AVFrame *frame);

/* The shape of a pixel of the source, 0/1 when unknown, as far as is known before the first
   picture */
AVRational vvi_input_pixel_shape(const VviInput *input);

/* How the fields are woven, as far as is known before the first picture */
enum AVFieldOrder vvi_input_field_order(const VviInput *input);

#endif
