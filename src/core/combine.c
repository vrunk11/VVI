/*
 * combine.c - weighted sums of lines of samples, the inner loop of the filters
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stddef.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/cpu.h>

#include "combine.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define HAVE_AVX2 1
/* MSVC takes these instructions anywhere, the others where they are announced */
#if defined(__GNUC__) || defined(__clang__)
#define AVX2 __attribute__((target("avx2")))
#else
#define AVX2
#endif
#else
#define HAVE_AVX2 0
#endif

/* 64-bit samples are weighted in two parts, so that no product needs 128 bits */
#define LOW_BITS 24
/* Samples summed together, few enough to stay in the nearest cache */
#define BLOCK 256

/* What does not fit stops at the ends */
static void combine16(int16_t *to, const void *const *from, const int32_t *weights, int taps,
                      int count, int stride)
{
    int32_t sums[BLOCK];

    for (int start = 0; start < count; start += BLOCK) {
        const int size = FFMIN(BLOCK, count - start);

        for (int x = 0; x < size; x++)
            sums[x] = 1 << (VVI_WEIGHT_BITS(16) - 1);
        for (int i = 0; i < taps; i++) {
            const int16_t *line = (const int16_t *)from[i] + (ptrdiff_t)start * stride;
            const int16_t weight = (int16_t)weights[i];

            for (int x = 0; x < size; x++)
                sums[x] += line[x * (ptrdiff_t)stride] * weight;
        }
        for (int x = 0; x < size; x++)
            to[start + x] = av_clip_int16(sums[x] >> VVI_WEIGHT_BITS(16));
    }
}

static void combine32(int32_t *to, const void *const *from, const int32_t *weights, int taps,
                      int count, int stride)
{
    int64_t sums[BLOCK];

    for (int start = 0; start < count; start += BLOCK) {
        const int size = FFMIN(BLOCK, count - start);

        for (int x = 0; x < size; x++)
            sums[x] = 1 << (VVI_WEIGHT_BITS(32) - 1);
        for (int i = 0; i < taps; i++) {
            const int32_t *line = (const int32_t *)from[i] + (ptrdiff_t)start * stride;
            const int64_t weight = weights[i];

            for (int x = 0; x < size; x++)
                sums[x] += line[x * (ptrdiff_t)stride] * weight;
        }
        for (int x = 0; x < size; x++)
            to[start + x] = (int32_t)(sums[x] >> VVI_WEIGHT_BITS(32));
    }
}

static void combine64(int64_t *to, const void *const *from, const int32_t *weights, int taps,
                      int count, int stride)
{
    const int down = VVI_WEIGHT_BITS(32) - LOW_BITS;
    int64_t high[BLOCK], low[BLOCK];

    for (int start = 0; start < count; start += BLOCK) {
        const int size = FFMIN(BLOCK, count - start);

        memset(high, 0, sizeof(high));
        memset(low, 0, sizeof(low));
        for (int i = 0; i < taps; i++) {
            const int64_t *line = (const int64_t *)from[i] + (ptrdiff_t)start * stride;
            const int64_t weight = weights[i];

            for (int x = 0; x < size; x++) {
                const int64_t value = line[x * (ptrdiff_t)stride];

                high[x] += (value >> LOW_BITS) * weight;
                low[x] += (value & ((1 << LOW_BITS) - 1)) * weight;
            }
        }
        for (int x = 0; x < size; x++)
            to[start + x] = (high[x] + (low[x] >> LOW_BITS) + (1 << (down - 1))) >> down;
    }
}

#if HAVE_AVX2
/* These return how many samples they made: the last few are left */
AVX2 static int combine16_avx2(int16_t *to, const void *const *from, const int32_t *weights,
                               int taps, int count, int stride)
{
    const __m256i half = _mm256_set1_epi32(1 << (VVI_WEIGHT_BITS(16) - 1));
    const __m256i zero = _mm256_setzero_si256();
    const __m256i keep = _mm256_set1_epi32(0xFFFF);
    int x = 0;

    for (; stride <= 2 && x + 16 <= count; x += 16) {
        __m256i low = half, high = half;

        /* two weights at once */
        for (int i = 0; i < taps; i += 2) {
            const int two = i + 1 < taps;
            const __m256i pair = _mm256_set1_epi32((int32_t)(
                (uint32_t)(two ? weights[i + 1] : 0) << 16 | (uint16_t)weights[i]));
            const __m256i *a = (const __m256i *)((const int16_t *)from[i] + x * stride);
            const __m256i *b = two ? (const __m256i *)((const int16_t *)from[i + 1] + x * stride) :
                                     NULL;
            const __m256i a0 = _mm256_loadu_si256(a), b0 = b ? _mm256_loadu_si256(b) : zero;
            __m256i first, second;

            if (stride == 1) {
                first = _mm256_unpacklo_epi16(a0, b0);
                second = _mm256_unpackhi_epi16(a0, b0);
            } else {
                const __m256i a1 = _mm256_loadu_si256(a + 1);
                const __m256i b1 = b ? _mm256_loadu_si256(b + 1) : zero;

                first = _mm256_or_si256(_mm256_and_si256(a0, keep), _mm256_slli_epi32(b0, 16));
                second = _mm256_or_si256(_mm256_and_si256(a1, keep), _mm256_slli_epi32(b1, 16));
            }
            low = _mm256_add_epi32(low, _mm256_madd_epi16(first, pair));
            high = _mm256_add_epi32(high, _mm256_madd_epi16(second, pair));
        }
        low = _mm256_packs_epi32(_mm256_srai_epi32(low, VVI_WEIGHT_BITS(16)),
                                 _mm256_srai_epi32(high, VVI_WEIGHT_BITS(16)));
        if (stride == 2)
            low = _mm256_permute4x64_epi64(low, _MM_SHUFFLE(3, 1, 2, 0));
        _mm256_storeu_si256((__m256i *)(to + x), low);
    }
    return x;
}

AVX2 static int combine32_avx2(int32_t *to, const void *const *from, const int32_t *weights,
                               int taps, int count, int stride)
{
    const __m256i half = _mm256_set1_epi64x(1 << (VVI_WEIGHT_BITS(32) - 1));
    const __m256i pick = _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6);
    int x = 0;

    if (stride == 1) {
        for (; x + 8 <= count; x += 8) {
            __m256i even = half, odd = half;

            for (int i = 0; i < taps; i++) {
                const __m256i weight = _mm256_set1_epi32(weights[i]);
                const __m256i values =
                    _mm256_loadu_si256((const __m256i *)((const int32_t *)from[i] + x));

                even = _mm256_add_epi64(even, _mm256_mul_epi32(values, weight));
                odd = _mm256_add_epi64(odd, _mm256_mul_epi32(_mm256_srli_epi64(values, 32),
                                                             weight));
            }
            /* the 32 bits above the weight, each half in its place */
            even = _mm256_srli_epi64(even, VVI_WEIGHT_BITS(32));
            odd = _mm256_slli_epi64(odd, 32 - VVI_WEIGHT_BITS(32));
            _mm256_storeu_si256((__m256i *)(to + x), _mm256_blend_epi32(even, odd, 0xAA));
        }
    } else if (stride == 2) {
        for (; x + 4 <= count; x += 4) {
            __m256i sum = half;

            /* the product takes one value out of two by itself */
            for (int i = 0; i < taps; i++)
                sum = _mm256_add_epi64(sum, _mm256_mul_epi32(
                    _mm256_loadu_si256((const __m256i *)((const int32_t *)from[i] + 2 * x)),
                    _mm256_set1_epi32(weights[i])));
            sum = _mm256_permutevar8x32_epi32(_mm256_srli_epi64(sum, VVI_WEIGHT_BITS(32)), pick);
            _mm_storeu_si128((__m128i *)(to + x), _mm256_castsi256_si128(sum));
        }
    }
    return x;
}
#endif

/* The samples from `done` on */
static void combine_rest(int bits, void *to, const void *const *from, const int32_t *weights,
                         int taps, int done, int count, int stride)
{
    for (int x = done; x < count; x++) {
        int64_t sum = 1 << (VVI_WEIGHT_BITS(bits) - 1);

        for (int i = 0; i < taps; i++)
            sum += (bits == 16 ? ((const int16_t *)from[i])[x * (ptrdiff_t)stride] :
                                 (int64_t)((const int32_t *)from[i])[x * (ptrdiff_t)stride]) *
                   weights[i];
        sum >>= VVI_WEIGHT_BITS(bits);
        if (bits == 16)
            ((int16_t *)to)[x] = av_clip_int16((int)sum);
        else
            ((int32_t *)to)[x] = (int32_t)sum;
    }
}

static void combine(int bits, void *to, const void *const *from, const int32_t *weights, int taps,
                    int count, int stride, int vectors)
{
    int done = 0;

#if HAVE_AVX2
    if (vectors && bits == 16)
        done = combine16_avx2(to, from, weights, taps, count, stride);
    else if (vectors && bits == 32)
        done = combine32_avx2(to, from, weights, taps, count, stride);
#else
    (void)vectors;
#endif
    if (done)
        combine_rest(bits, to, from, weights, taps, done, count, stride);
    else if (bits == 16)
        combine16(to, from, weights, taps, count, stride);
    else if (bits == 32)
        combine32(to, from, weights, taps, count, stride);
    else
        combine64(to, from, weights, taps, count, stride);
}

void vvi_combine(int bits, void *to, const void *const *from, const int32_t *weights, int taps,
                 int count, int stride)
{
    combine(bits, to, from, weights, taps, count, stride,
            (av_get_cpu_flags() & AV_CPU_FLAG_AVX2) != 0);
}

void vvi_combine_plain(int bits, void *to, const void *const *from, const int32_t *weights,
                       int taps, int count, int stride)
{
    combine(bits, to, from, weights, taps, count, stride, 0);
}
