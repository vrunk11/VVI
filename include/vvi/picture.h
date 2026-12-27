/*
 * picture.h - a picture inside the chain: wide integer samples, whatever the source
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PICTURE_H
#define VVI_PICTURE_H

#include <stddef.h>
#include <stdint.h>

#include "vvi/format.h"

/* Samples enter the chain shifted up, are processed in 32 or 64-bit signed
   integers, and are rounded once, when they leave it.

   UNIT is one more than the largest value of the source: the 8-bit sample v is
   v * UNIT / 256, the 10-bit one v * UNIT / 1024. It is not the highest bit:
   filters with negative lobes go below 0 and above UNIT, and may do so between
   two steps. At the end the output brings it back, see VviStepType.

   In 32 bits, a product goes through int64_t. In 64 bits, UNIT leaves 15 bits
   for coefficients, so that no compiler needs 128-bit integers. */
#define VVI_UNIT32 (INT32_C(1) << 30)
#define VVI_UNIT64 (INT64_C(1) << 48)

/* One component, always apart from the others: Y, U, V or R, G, B, then alpha */
typedef struct VviPlane {
    void *data;
    ptrdiff_t stride;       /* samples from a line to the next */
    int width, height;      /* in samples: smaller for subsampled chroma */
} VviPlane;

typedef struct VviPicture {
    /* timestamp, duration, interlacing flags, colorimetry and metadata; it
       holds no samples */
    AVFrame *info;
    int bits;               /* 32 or 64, size of the samples */
    int count;
    VviPlane planes[4];
} VviPicture;

/* A picture of this format, content undefined, dated and described like
   `from`. NULL when there is no memory. */
VviPicture *vvi_picture_new(const VviFormat *format, const AVFrame *from);
VviPicture *vvi_picture_copy(const VviPicture *picture);
void vvi_picture_free(VviPicture *picture);

/* The time of a picture, info->pts and info->duration, is in VVI_TIME_BASE. A
   step that adds or removes pictures uses these; the others have nothing to do. */

/* Gives the picture one of `parts` equal parts of its time, from 0 on: a step that
   makes two pictures of one gives part 0 to the first and part 1 to the other */
void vvi_picture_part(VviPicture *picture, int part, int parts);
/* Makes it last until the end of another, which it replaces */
void vvi_picture_extend(VviPicture *picture, const VviPicture *replaced);

/* A line of samples; the first for 32-bit pictures, the second for 64-bit */
static inline int32_t *vvi_line32(const VviPicture *picture, int plane, int y)
{
    return (int32_t *)picture->planes[plane].data + y * picture->planes[plane].stride;
}

static inline int64_t *vvi_line64(const VviPicture *picture, int plane, int y)
{
    return (int64_t *)picture->planes[plane].data + y * picture->planes[plane].stride;
}

#endif
