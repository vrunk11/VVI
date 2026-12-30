/*
 * test_combine.c - weighted sums are right, and the same with and without vector instructions
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdint.h>
#include <string.h>

#include "../../src/core/combine.h"
#include "check.h"

#define TAPS 9
#define SIZE 300
/* the longest line, one sample out of 4, and what may be read beyond it */
#define LENGTH (4 * SIZE + 64)

static int64_t samples[TAPS][LENGTH];
static int64_t made[SIZE], plain[SIZE];

static uint32_t next(void)
{
    static uint32_t state = 1;

    return state = state * 1664525 + 1013904223;
}

static int check(int bits, int taps, int count, int stride)
{
    const int32_t one = 1 << VVI_WEIGHT_BITS(bits);
    /* negative lobes, 1 in all */
    int32_t weights[TAPS] = { one / 32, -one / 16, one / 8, -one / 7 };
    const void *from[TAPS];

    weights[taps - 1] = one;
    for (int i = 0; i < taps - 1; i++)
        weights[taps - 1] -= weights[i];
    for (int i = 0; i < taps; i++) {
        from[i] = samples[i];
        for (int x = 0; x < LENGTH; x++) {
            /* half beyond black and white on both sides */
            const int64_t unit = INT64_C(1) << (bits == 64 ? 48 : bits - 2);
            const int64_t value = (int64_t)(next() >> 12) * (2 * unit >> 20) - unit / 2;

            if (bits == 16)
                ((int16_t *)samples[i])[x] = (int16_t)value;
            else if (bits == 32)
                ((int32_t *)samples[i])[x] = (int32_t)value;
            else
                samples[i][x] = value;
        }
    }
    memset(made, 0x55, sizeof(made));
    memset(plain, 0x55, sizeof(plain));
    vvi_combine(bits, made, from, weights, taps, count, stride);
    vvi_combine_plain(bits, plain, from, weights, taps, count, stride);
    /* nothing is written beyond the last either */
    CHECK(!memcmp(made, plain, sizeof(made)));

    for (int x = 0; x < count && bits < 64; x++) {
        int64_t sum = one / 2, value;

        for (int i = 0; i < taps; i++)
            sum += weights[i] * (bits == 16 ? ((const int16_t *)samples[i])[x * stride] :
                                 (int64_t)((const int32_t *)samples[i])[x * stride]);
        sum >>= VVI_WEIGHT_BITS(bits);
        if (bits == 16)
            sum = sum > INT16_MAX ? INT16_MAX : sum < INT16_MIN ? INT16_MIN : sum;
        value = bits == 16 ? ((const int16_t *)made)[x] : ((const int32_t *)made)[x];
        CHECK(value == sum);
    }
    return 0;
}

int main(void)
{
    for (int bits = 16; bits <= 64; bits *= 2)
        for (int taps = 1; taps <= TAPS; taps++)
            for (int stride = 1; stride <= 4; stride *= 2)
                for (int count = 1; count <= SIZE; count += count < 40 ? 1 : 87)
                    if (check(bits, taps, count, stride)) {
                        fprintf(stderr, "%d bits, %d taps, %d samples, 1 out of %d\n", bits, taps,
                                count, stride);
                        return 1;
                    }
    return 0;
}
