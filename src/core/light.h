/*
 * light.h - from the numbers of a picture to its colours and back, for steps that change them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_LIGHT_H
#define VVI_LIGHT_H

#include <stdint.h>
#include <string.h>

#include <libavutil/csp.h>

#include "vvi/chain.h"

/* The light of a screen for an SDR signal, ITU-R BT.1886 */
#define VVI_SCREEN_GAMMA 2.4
/* The light a PQ signal of 1 stands for, in cd/m2 */
#define VVI_PQ_PEAK 10000.0

/* SMPTE ST 2084, light as a fraction of VVI_PQ_PEAK */
double vvi_to_pq(double light);
double vvi_from_pq(double signal);

/* ITU-R BT.2100, HLG: the light of the scene, where a signal of 1 is 1 */
double vvi_to_hlg(double light);
double vvi_from_hlg(double signal);

/* A function of numbers above 0, known at places that divide the way from each power of 2 to
   the next, and straight between them. Below the first place it goes straight to 0. */
typedef struct VviTable {
    float *values;
    int least, bits;        /* first power of 2, and 1 << bits places for each */
    uint32_t size;
    float start, slope;
} VviTable;

/* From 1 << least up to 1 << most. Returns 0 or a negative AVERROR. */
int vvi_table_fill(VviTable *table, int least, int most, int bits,
                   double (*function)(const void *context, double value), const void *context);
void vvi_table_free(VviTable *table);

/* The bits of a float are its power of 2, then its place on the way to the next */
static inline float vvi_table_at(const VviTable *table, float value)
{
    const int shift = 23 - table->bits;
    uint32_t bits, index;

    if (!(value >= table->start))
        return value > 0 ? value * table->slope : 0;
    memcpy(&bits, &value, sizeof(bits));
    bits -= (uint32_t)(127 + table->least) << 23;
    index = bits >> shift;
    if (index >= table->size)
        return table->values[table->size];
    return table->values[index] + (table->values[index + 1] - table->values[index]) *
           ((float)(bits & ((1u << shift) - 1)) / (float)(1u << shift));
}

/* From light in some primaries to light in others. White is D65 for all: it stays white. */
void vvi_light_mix(float mix[3][3], const AVPrimaryCoefficients *from, enum AVColorPrimaries to);
/* The primaries of such pictures, the usual ones when they do not say */
enum AVColorPrimaries vvi_light_primaries(const VviFormat *format);
/* Those of the two that hold more colours, the first when both hold as many. Unknown ones
   hold none. */
enum AVColorPrimaries vvi_wider_primaries(enum AVColorPrimaries a, enum AVColorPrimaries b);

/* Works on a line: red, green and blue, `count` 3, or grey, `count` 1. Black is 0 and white
   is 1, as signals and not as light. Several lines are made at the same time. */
typedef void (*VviLightWork)(const void *context, float *const *lines, int count, int width);

typedef struct VviLight VviLight;

/* Reads a line of colours, as above, for its own part of what is learnt. There are
   VVI_MOST_THREADS parts at most. */
typedef void (*VviLightLook)(void *context, int part, const float *const *lines, int count,
                             int width);

/* What pictures in these pixels become: the same, with chroma at the size of luma.
   AV_PIX_FMT_NONE when nothing suits. */
enum AVPixelFormat vvi_light_pixels(enum AVPixelFormat pixels);
/* out: pixels as above, and the matrix and range to write. Returns 0 or a negative AVERROR. */
int vvi_light_new(VviLight **light, const VviFormat *in, const VviFormat *out);
void vvi_light_free(VviLight *light);
/* Takes the picture and sends the new one. Alpha does not change. */
int vvi_light_process(VviLight *light, VviPicture *picture, VviLightWork work,
                      const void *context, VviNext *next);
/* Only looks at it, at the size of its chroma, with the mean of the luma there */
void vvi_light_look(VviLight *light, const VviPicture *picture, VviLightLook look,
                    void *context);

#endif
