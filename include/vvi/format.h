/*
 * format.h - what the pictures have in common: size, pixels, rate, colorimetry
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_FORMAT_H
#define VVI_FORMAT_H

#include <libavcodec/defs.h>
#include <libavutil/frame.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/rational.h>

/* How to turn the numbers of a picture into light. "Unspecified" is a value
   like the others: what the source does not say is not made up. */
typedef struct VviColor {
    enum AVColorRange range;
    enum AVColorPrimaries primaries;
    enum AVColorTransferCharacteristic transfer;  /* PQ, HLG, BT.709... */
    enum AVColorSpace matrix;
    enum AVChromaLocation chroma_location;
    /* HDR10: the screen the video was graded on, and its light levels */
    int has_mastering, has_light;
    AVMasteringDisplayMetadata mastering;
    AVContentLightMetadata light;
} VviColor;

/* The unit of every time in the chain, 1/720000 of a second. A picture lasts a whole
   number of them at 23.976, 24, 25, 29.97, 30, 48, 50, 59.94, 60, 90, 100, 119.88,
   120, 144 and 240 per second, and so do milliseconds and the 1/90000 of DVD and
   transport streams: rates mix without rounding, and halves stay exact. */
#define VVI_TICKS 720000
#define VVI_TIME_BASE ((AVRational){ 1, VVI_TICKS })

/* What the pictures given to a step are: whole ones, or one field of interlaced ones */
enum VviField { VVI_WHOLE, VVI_TOP, VVI_BOTTOM };

/* How far samples may go beyond black and white. A step only raises it, or sets it back to
   VVI_INSIDE when it brings them all back. */
enum VviOverflow {
    VVI_INSIDE,
    VVI_NEAR,       /* what limited range can still write, 1 to 254 in 8 bits: the levels that
                       full range has more of are room enough to bring it back */
    VVI_BEYOND,     /* anywhere: this takes one more bit */
};

/* What belongs to a single picture (timestamp, duration, interlacing flags)
   travels in its AVFrame. */
typedef struct VviFormat {
    int width, height;
    /* layout and depth in files; inside the chain, where every sample is wide,
       it says the components and their subsampling */
    enum AVPixelFormat pixels;
    int bits;                  /* size of the samples inside the chain, 32 or 64 */
    enum VviOverflow overflow;
    double delay;           /* seconds of pictures that the steps so far hold back */
    AVRational frame_rate;     /* what is said of the pictures, for the encoder and for
                                  screens; only their timestamps place them. 0/1:
                                  unknown */
    int variable_rate;         /* the pictures do not all follow each other at it */
    AVRational sample_aspect;  /* shape of a pixel, 0/1 when unknown */
    enum AVFieldOrder field_order;
    enum VviField field;
    VviColor color;
} VviFormat;

VviColor vvi_color_of(const AVFrame *picture);
/* Writes the colorimetry on a picture, whose pixels do not change */
void vvi_color_apply(const VviColor *color, AVFrame *picture);
/* Says what the source left unsaid of its primaries, matrix and curve, all three as in SDR */
void vvi_color_complete(VviFormat *format);
/* Reads pictures as made for a screen with these primaries: the same numbers, shown more
   saturated. The matrix and the curve that the source left unsaid are said too.
   Returns 0 when nothing changes: light, pictures without colour, or already as wide. */
int vvi_color_widen(VviFormat *format, enum AVColorPrimaries wide);

/* What a format still has to become another one */
enum {
    VVI_LAYOUT = 1,     /* components and their subsampling, alpha, place of chroma */
    VVI_MATRIX = 2,     /* YUV or RGB, coefficients, range */
    VVI_LIGHT = 4,      /* primaries and transfer: HDR or SDR */
    VVI_RATE = 8,
};
/* Which of these are different, as bits. The depth is not one: inside the chain samples have
   none. A target without a rate, 0/1, wants no change of it. */
unsigned vvi_differences(const VviFormat *format, const VviFormat *target);

/* The matrix pictures of this size and these primaries usually have */
enum AVColorSpace vvi_usual_matrix(const VviFormat *format);

/* Same meaning of the numbers? The HDR10 metadata is not compared. */
int vvi_color_equal(const VviColor *a, const VviColor *b);

#endif
