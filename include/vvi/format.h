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

/* What belongs to a single picture (timestamp, duration, interlacing flags)
   travels in its AVFrame. */
typedef struct VviFormat {
    int width, height;
    /* layout and depth in files; inside the chain, where every sample is wide,
       it says the components and their subsampling */
    enum AVPixelFormat pixels;
    int bits;                  /* size of the samples inside the chain, 32 or 64 */
    int overflow;              /* samples may be darker than black or brighter than white */
    AVRational time_base;      /* unit of the timestamps and durations */
    AVRational frame_rate;     /* 0/1 when unknown */
    AVRational sample_aspect;  /* shape of a pixel, 0/1 when unknown */
    enum AVFieldOrder field_order;
    VviColor color;
} VviFormat;

VviColor vvi_color_of(const AVFrame *picture);
/* Writes the colorimetry on a picture, whose pixels do not change */
void vvi_color_apply(const VviColor *color, AVFrame *picture);
/* Same meaning of the numbers? The HDR10 metadata is not compared. */
int vvi_color_equal(const VviColor *a, const VviColor *b);

#endif
