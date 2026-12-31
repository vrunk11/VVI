/*
 * output.h - writing the encoded video and the copied streams
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_OUTPUT_H
#define VVI_OUTPUT_H

#include <libavcodec/bsf.h>

#include "encoder.h"
#include "fallback.h"
#include "input.h"
#include "sound.h"

typedef struct VviOutput {
    const VviOptions *options;
    const VviInput *input;
    AVFormatContext *format;
    AVStream *video;
    VviEncoder encoder;
    int *map;           /* output stream of each input stream, -1: not written */
    int map_size;
    VviSound **sounds;  /* of each input stream that is encoded again, or NULL */
    int64_t *last_dts;  /* per output stream */
    AVPacket **held;    /* copied packets waiting for the header */
    int held_count;
    int header_written;
    int64_t copied;     /* pictures written without being encoded */
    int64_t next_dts;   /* of the next one, in the time base of its stream */
    AVBSFContext *layout; /* lays out the copied pictures as the container wants, or NULL */
    AVBSFContext *label;  /* writes in them other colours, or edges to hide, or NULL: the pictures
                             stay as they are */
    char *still;        /* of each input stream: it is copied without following the cadence */
    VviFallback answer; /* about the sound, when asked is set: it goes for every track */
    int asked;
    int created;        /* the file exists on disk */
    AVPacket *packet;
} VviOutput;

/* options and input must outlive the output. Returns VVI_ERROR_USE_MKV when the user
   prefers that to what this container allows, like vvi_output_ask(). */
int vvi_output_open(VviOutput *output, const VviInput *input, const VviOptions *options);
void vvi_output_close(VviOutput *output);

/* Can the video of the source be written as it is? */
int vvi_output_can_copy_video(const VviOutput *output);
/* Writes the header for it. Its packets then go to vvi_output_copy() like the others.
   color: what the file says of its colours, NULL: the same as the source. */
int vvi_output_start_copy(VviOutput *output, const VviColor *color);
/* Opens the encoder for pictures of this format and writes the header. delay:
   seconds by which the pictures will come later than the sound beside them. */
int vvi_output_start(VviOutput *output, const VviFormat *format, double delay);
/* Encodes and writes a picture, which may be modified */
int vvi_output_picture(VviOutput *output, AVFrame *picture);
/* What the encoder is chosen after */
VviSource vvi_output_source(const VviOutput *output);
/* See vvi_encoder_choose() */
VviEncoderChoice vvi_output_choose(const VviOutput *output, enum AVPixelFormat pixels);
/* Writes a packet of a stream that is copied */
int vvi_output_copy(VviOutput *output, AVPacket *packet);
int vvi_output_finish(VviOutput *output);

#endif
