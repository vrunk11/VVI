/*
 * output.h - writing the encoded video and the copied streams
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_OUTPUT_H
#define VVI_OUTPUT_H

#include "encoder.h"
#include "input.h"

typedef struct VviOutput {
    const VviOptions *options;
    const VviInput *input;
    AVFormatContext *format;
    AVStream *video;
    VviEncoder encoder;
    int *map;           /* output stream of each input stream, -1: not written */
    int map_size;
    int64_t *last_dts;  /* per output stream */
    AVPacket **held;    /* copied packets waiting for the header */
    int held_count;
    int header_written;
    int created;        /* the file exists on disk */
    AVPacket *packet;
} VviOutput;

/* options and input must outlive the output */
int vvi_output_open(VviOutput *output, const VviInput *input, const VviOptions *options);
void vvi_output_close(VviOutput *output);

/* Opens the encoder for pictures of this format and writes the header. delay:
   seconds by which the pictures will come later than the sound beside them. */
int vvi_output_start(VviOutput *output, const VviFormat *format, double delay);
/* Encodes and writes a picture, which may be modified */
int vvi_output_picture(VviOutput *output, AVFrame *picture);
/* See vvi_encoder_depth() */
int vvi_output_depth(const VviOutput *output, enum AVPixelFormat pixels, int least);
/* Writes a packet of a stream that is copied */
int vvi_output_copy(VviOutput *output, AVPacket *packet);
int vvi_output_finish(VviOutput *output);

#endif
