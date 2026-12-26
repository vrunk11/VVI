/*
 * encoder.h - video encoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_ENCODER_H
#define VVI_ENCODER_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#include "vvi/format.h"
#include "vvi/transcode.h"

typedef struct VviEncoder {
    AVCodecContext *codec;      /* NULL until opened */
    AVRational time_base;       /* of the pictures received */
    int64_t pictures;
    int64_t last_pts;
    int dynamic_reported;       /* the loss of dynamic HDR metadata was said */
} VviEncoder;

/* The encoder takes the pictures as they are: it is refused when it does not
   have their pixel format. Without a choice in the options, takes one like the
   codec of the source, or else a better one, that fits in the container. */
int vvi_encoder_open(VviEncoder *encoder, const VviOptions *options, const VviFormat *format,
                     enum AVCodecID source, const AVOutputFormat *container);
/* The smallest depth, `least` or above, that the encoder these pixels would
   get takes for a format like theirs; 0 if there is none */
int vvi_encoder_depth(const VviOptions *options, enum AVPixelFormat pixels, int least,
                      enum AVCodecID source, const AVOutputFormat *container);
void vvi_encoder_close(VviEncoder *encoder);

/* Sends a picture, whose timestamps may be modified; NULL drains the encoder */
int vvi_encoder_send(VviEncoder *encoder, AVFrame *picture);
/* Next packet, timestamps in codec->time_base. Returns 0, AVERROR(EAGAIN)
   when a picture is needed, AVERROR_EOF when drained, or another error. */
int vvi_encoder_receive(VviEncoder *encoder, AVPacket *packet);

#endif
