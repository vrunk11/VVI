/*
 * io.h - reading and writing through libav
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_IO_H
#define VVI_IO_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>

#include "vvi/transcode.h"

typedef struct VviInput {
    AVFormatContext *format;
    AVCodecContext *decoder;
    int video;          /* index of the video stream that is decoded */
    int64_t start;      /* first timestamp of the input, in AV_TIME_BASE units */
    int64_t next_pts;   /* expected timestamp of the next picture */
    int64_t damaged;    /* packets the decoder refused */
    struct VviTrack *tracks; /* timestamps of each stream, see vvi_input_read */
    int track_count;
    int64_t offset;     /* correction since the last jump, in AV_TIME_BASE units */
    int64_t jumps;      /* timestamp jumps repaired */
} VviInput;

typedef struct VviOutput {
    AVFormatContext *format;
    AVCodecContext *encoder;
    AVStream *video;
    int *map;           /* output stream of each input stream, -1: not written */
    int map_size;
    int64_t *last_dts;  /* per output stream */
    AVPacket **held;    /* copied packets waiting for the header */
    int held_count;
    int header_written;
    int created;        /* the file exists on disk */
    struct SwsContext *scaler;
    AVFrame *converted;
    AVPacket *packet;
    int64_t pictures;
    int64_t last_picture_pts;
} VviOutput;

int vvi_input_open(VviInput *input, const char *path);
/* Next packet of the file. Timestamps that restart or leap in the middle of a
   DVD or transport stream are made continuous. Returns 0 or an AVERROR. */
int vvi_input_read(VviInput *input, AVPacket *packet);
/* Next decoded picture, timestamps in the video stream's time base, starting
   at the input's start. Returns 0, AVERROR(EAGAIN) when the decoder needs a
   packet, AVERROR_EOF when it is drained, or another error. */
int vvi_input_receive(VviInput *input, AVFrame *frame);
/* Sends a video packet to the decoder; NULL drains it */
int vvi_input_send(VviInput *input, const AVPacket *packet);
void vvi_input_close(VviInput *input);

int vvi_output_open(VviOutput *output, const VviInput *input, const VviOptions *options);
/* The first picture decides the encoder's format and writes the header */
int vvi_output_picture(VviOutput *output, const VviInput *input,
                       const VviOptions *options, AVFrame *frame);
/* Writes a packet of a stream that is copied */
int vvi_output_copy(VviOutput *output, const VviInput *input, AVPacket *packet);
int vvi_output_finish(VviOutput *output);
void vvi_output_close(VviOutput *output);

#endif
