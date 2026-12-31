/*
 * container.h - the kind of file the output is
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CONTAINER_H
#define VVI_CONTAINER_H

#include <libavformat/avformat.h>

#include "vvi/transcode.h"

/* The one asked for, or else the one the name of the output says, or else
   Matroska, whatever the source. NULL when the one asked for does not exist. */
const AVOutputFormat *vvi_container(const VviOptions *options);

/* Is nothing ever lost in this codec? Those with a lossless mode only do not count. */
int vvi_codec_is_lossless(enum AVCodecID codec);
/* Does it hold this codec, so that it can be read back? */
int vvi_container_fits(const AVOutputFormat *container, enum AVCodecID codec);

int vvi_interlaced(enum AVFieldOrder order);
/* Can the container say that pictures are made of two woven fields? */
int vvi_container_says_fields(const AVOutputFormat *container);
/* Does a video that is copied say it on its own? */
int vvi_codec_says_fields(enum AVCodecID codec);
/* Will players know that this video is in full range? */
int vvi_says_full_range(const AVOutputFormat *container, enum AVCodecID codec);
/* Will they know its primaries? */
int vvi_says_primaries(const AVOutputFormat *container, enum AVCodecID codec);
/* Will they know that the picture has this shape on screen? */
int vvi_says_aspect(const AVOutputFormat *container, enum AVCodecID codec, AVRational aspect);
/* MPEG-2 only has three of them */
int vvi_mpeg2_has_aspect(AVRational aspect);
/* Can it say by itself that some edges are not to be shown? */
int vvi_container_hides(const AVOutputFormat *container);

#endif
