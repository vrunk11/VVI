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
#include "pixels.h"

typedef struct VviEncoder {
    AVCodecContext *codec;      /* NULL until opened */
    int64_t pictures;
    int64_t last_pts;
    int dynamic_reported;       /* the loss of dynamic HDR metadata was said */
} VviEncoder;

/* The encoder takes the pictures as they are: it is refused when it does not
   have their pixel format. Without a choice in the options, takes one like the
   codec of the source, or else a better one, that fits in the container. */
int vvi_encoder_open(VviEncoder *encoder, const VviOptions *options, const VviFormat *format,
                     enum AVCodecID source, const AVOutputFormat *container);
/* The encoder that loses nothing of these pixels in this container, that of the source if
   it is one, to be opened with options->lossless; NULL if there is none */
const char *vvi_encoder_lossless(enum AVPixelFormat pixels, enum AVCodecID source,
                                 const AVOutputFormat *container);
/* The one that loses the least when some loss is accepted, with this for options->crf */
#define VVI_CRF_HIGHEST "1"
const char *vvi_encoder_lossy(enum AVPixelFormat pixels, enum AVCodecID source,
                              const AVOutputFormat *container);
/* What the encoder would get for these pixels: the same, or else a better format, or
   else the least bad */
VviMatch vvi_encoder_match(const AVCodec *codec, enum AVPixelFormat pixels);

typedef struct VviEncoderChoice {
    const AVCodec *codec;       /* NULL: no encoder does this */
    VviMatch match;
} VviEncoderChoice;

/* The encoder of the options, or else the first that keeps these pixels, or else the one
   that has the closest better format, or else the least bad */
VviEncoderChoice vvi_encoder_choose(const VviOptions *options, enum AVPixelFormat pixels,
                                    enum AVCodecID source, const AVOutputFormat *container);
void vvi_encoder_close(VviEncoder *encoder);

/* Sends a picture, whose timestamps may be modified; NULL drains the encoder */
int vvi_encoder_send(VviEncoder *encoder, AVFrame *picture);
/* Next packet, timestamps in codec->time_base. Returns 0, AVERROR(EAGAIN)
   when a picture is needed, AVERROR_EOF when drained, or another error. */
int vvi_encoder_receive(VviEncoder *encoder, AVPacket *packet);

/* Does what it makes say that its pictures are made of two woven fields? Otherwise only the
   container can. Those that nobody has checked count as no. */
int vvi_encoder_says_fields(const AVCodec *encoder);

#endif
