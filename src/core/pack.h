/*
 * pack.h - between the pixel formats of files and the samples of the chain
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PACK_H
#define VVI_PACK_H

#include "vvi/picture.h"
#include "rolloff.h"

/* Can the samples of this format be read and written one by one? Not those of
   palettes, floats and GPU surfaces. */
int vvi_packable(enum AVPixelFormat pixels);

/* The planar format with the same components and subsampling, and this many
   bits; `pixels` itself when it has them; AV_PIX_FMT_NONE if there is none */
enum AVPixelFormat vvi_pixels_with_depth(enum AVPixelFormat pixels, int depth);
int vvi_pixels_depth(enum AVPixelFormat pixels);

/* Shifts the samples of a picture up. NULL when there is no memory. */
VviPicture *vvi_unpack(const AVFrame *frame, const VviFormat *format);

/* Shifts them down to the depth of format->pixels, rounding once. The source
   says the depth they had: full-range white is all ones at every depth, which
   a shift alone does not give. When format->overflow is set, the ends of the
   range are rolled off by `strength` before that, whatever the depth. Otherwise,
   or where it is 0, what is out of range is clipped and the rest is kept. YUV goes to `range`
   in the same rounding, black to black and white to white; unspecified: it keeps its own. */
int vvi_pack(const VviPicture *picture, const VviFormat *format, enum AVPixelFormat source,
             VviStrength strength, enum AVColorRange range, AVFrame *frame);

/* "yuvj420p" is an old name of yuv420p, that also says full range */
enum AVPixelFormat vvi_pixels_plain(enum AVPixelFormat pixels);
/* YUV that leaves room beyond black and white */
int vvi_is_limited(const VviFormat *format);
/* Does this picture use that room? More than what compression spills there. */
int vvi_goes_beyond(const AVFrame *frame, const VviFormat *format);

/* The same rolloff in the picture itself, which keeps its depth and all the precision there is.
   What the format says of its pixels is what the source had. */
void vvi_roll_off(VviPicture *picture, const VviFormat *format, VviStrength strength);

/* What a picture needs, from the values that go the furthest */
VviStrength vvi_strength_needed(const VviPicture *picture, const VviFormat *format,
                                enum AVPixelFormat source);

/* One line of one component, without any rolloff: what is out of range is clipped. Here samples
   may also be of 16 bits, whose UNIT is 1 << 14: 4 bits more than a source of 10, and room for
   as much again beyond white. `source` is as for vvi_pack(). */
void vvi_unpack_line(const AVFrame *frame, int component, int y, void *line, int bits, int width);
void vvi_pack_line(const void *line, int bits, const VviFormat *format, enum AVPixelFormat source,
                   AVFrame *frame, int component, int y, int width);
/* Makes a component of a new picture the one of another, without a copy. Returns 0 when they
   are not written in the same way, and nothing is done. */
int vvi_share_component(AVFrame *to, const AVFrame *from, int component);

#endif
