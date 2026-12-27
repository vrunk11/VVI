/*
 * combine.h - weighted sums of lines of samples, the inner loop of the filters
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_COMBINE_H
#define VVI_COMBINE_H

#include <stdint.h>

/* Weights are fractions of 1 << VVI_WEIGHT_BITS(bits), which is 1 */
#define VVI_WEIGHT_BITS(bits) ((bits) == 16 ? 14 : 30)

/* to[x] = sum of from[i][x * stride] * weights[i], rounded once. Samples are of 16, 32 or
   64 bits, `count` of them are written. With a stride of 2, up to 32 samples beyond the last
   one needed may be read. Every processor gives the same result. */
void vvi_combine(int bits, void *to, const void *const *from, const int32_t *weights, int taps,
                 int count, int stride);

/* The same without vector instructions chosen at run time, to compare them */
void vvi_combine_plain(int bits, void *to, const void *const *from, const int32_t *weights,
                       int taps, int count, int stride);

#endif
