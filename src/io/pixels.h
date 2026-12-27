/*
 * pixels.h - which pixel format of an encoder is the closest to that of the source
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PIXELS_H
#define VVI_PIXELS_H

#include <stddef.h>

#include "vvi/format.h"

/* A format and what becomes of the pictures in it. Both 0: they are the same, at most laid
   out in another way. */
typedef struct VviMatch {
    enum AVPixelFormat pixels;  /* AV_PIX_FMT_NONE: no format does */
    int loss;                   /* the more, the worse: subsampling, depth, YUV or RGB, alpha */
    int gain;                   /* room it has for nothing */
} VviMatch;

/* Less than 0 if a is closer to the source than b */
int vvi_match_compare(const VviMatch *a, const VviMatch *b);

/* The closest of a list that ends with AV_PIX_FMT_NONE: 4:1:1 and 4:2:0 are part of 4:2:2,
   which is part of 4:4:4. YUV is never part of RGB, nor RGB of YUV: both round. */
VviMatch vvi_closest_pixels(enum AVPixelFormat pixels, const enum AVPixelFormat *list);

/* "4:2:2, 10 bits" */
void vvi_pixels_describe(enum AVPixelFormat pixels, char *text, size_t size);

/* The colorimetry of the source, already in `target`, in the pixels of the target: another
   matrix and range between YUV and RGB, another place for chroma that is less subsampled */
void vvi_pixels_adapt_color(enum AVPixelFormat source, VviFormat *target);

#endif
