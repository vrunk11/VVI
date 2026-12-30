/*
 * test_chroma.c - chroma keeps its place, its level and its fields in another subsampling
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdlib.h>

#include <libavutil/common.h>
#include <libavutil/error.h>

#include "vvi/chain.h"
#include "check.h"
#include "samples.h"

#define SIZE 64
#define EDGE 12     /* samples near the borders, which are repeated beyond */

/* Where chroma samples are, in luma samples: what the function below is taken at */
static double across_start, down_start;
static int across_step, down_step, by_field;
/* NULL: the default conversion of the chain */
static const VviChromaSettings *settings;

static double wave(double x, double y)
{
    /* slow enough for every grid of the test */
    return 128 + 50 * sin(x * 0.12) + 50 * cos(y * 0.09);
}

/* Two fields taken at different times: what moved is elsewhere in the second. `step` is the
   distance between lines of chroma, in the luma lines of a field. */
static double woven(double x, int y, int step)
{
    const int field = y % 2;
    /* in 4:2:0, a quarter and three quarters of the way between two of them */
    const double line = step * (y / 2) + (step == 1 ? 0 : field ? 0.75 : 0.25);

    return wave(x + 25 * field, 2 * line + field);
}

static int woven_sample(int depth, int component, int x, int y)
{
    return component ? (int)lrint(woven(across_start + x * across_step, y, down_step) *
                                  (1 << (depth - 8))) : 0;
}

/* 16 bits, so that rounding does not hide errors */
static int sample(int depth, int component, int x, int y)
{
    const double unit = 1 << (depth - 8);

    if (!component || component == 3)
        return ((x * 37 + y * 101) & 255) << (depth - 8);
    if (by_field)
        return (int)((y % 2 ? 200 : 60) * unit);
    return (int)lrint(wave(across_start + x * across_step, down_start + y * down_step) * unit);
}

static int even(int depth, int component, int x, int y)
{
    (void)x;
    (void)y;
    return (component == 1 ? 77 : 201) << (depth - 8);
}

/* The most saturated colours side by side: the sinc goes beyond them */
static int saturated(int depth, int component, int x, int y)
{
    (void)y;
    return (component ? x < SIZE / 4 ? 16 : 240 : 100) << (depth - 8);
}

/* A step that changes nothing, but works on the samples of the chain */
static int nothing(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    return vvi_next(next, picture);
}

static const VviStepType idle = { "idle", 0, NULL, nothing, NULL, NULL, 0 };
static int with_step;

static int keep(void *context, const VviFormat *format, AVFrame *picture)
{
    (void)format;
    *(AVFrame **)context = av_frame_clone(picture);
    return *(AVFrame **)context ? 0 : AVERROR(ENOMEM);
}

static AVFrame *convert(AVFrame *picture, enum AVPixelFormat pixels, int bits,
                        enum AVChromaLocation from, enum AVChromaLocation to)
{
    const VviFormat format = {
        .width = SIZE, .height = SIZE, .pixels = picture->format, .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG, .chroma_location = from },
    };
    VviFormat target = format;
    AVFrame *made = NULL;
    VviChain *chain = vvi_chain_new(keep, &made);
    int ret;

    target.pixels = pixels;
    target.color.chroma_location = to;
    picture->pts = 0;
    vvi_chain_set_chroma(chain, settings);
    ret = with_step ? vvi_chain_add(chain, &idle, NULL) : 0;
    if (ret >= 0)
        ret = vvi_chain_set_target(chain, &target);
    if (ret >= 0)
        ret = vvi_chain_open(chain, &format, bits);
    if (ret >= 0)
        ret = vvi_chain_push(chain, picture);
    if (ret >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    return ret < 0 ? NULL : made;
}

static double start_of(enum AVChromaLocation place, int step, int down)
{
    if (down)
        return place == AVCHROMA_LOC_TOPLEFT ? 0 : (step - 1) / 2.0;
    return place == AVCHROMA_LOC_CENTER ? (step - 1) / 2.0 : 0;
}

/* A slow wave has the same value at the same place of the picture, before and after */
static int check_place(enum AVPixelFormat from, enum AVPixelFormat to, int bits,
                       enum AVChromaLocation place_from, enum AVChromaLocation place_to)
{
    const AVPixFmtDescriptor *a = av_pix_fmt_desc_get(from), *b = av_pix_fmt_desc_get(to);
    AVFrame *source, *made;
    /* in levels of 8 bits: the usual window moves a wave of 100 levels by up to 3, and 8 bits
       round the source itself by half of one before the filter */
    const double most = (settings ? 0.5 : 3) + (a->comp[0].depth > 8 ? 0 : 0.5);
    double worst = 0;

    across_step = 1 << a->log2_chroma_w;
    down_step = 1 << a->log2_chroma_h;
    across_start = start_of(place_from, across_step, 0);
    down_start = start_of(place_from, down_step, 1);
    CHECK(source = frame_new(from, SIZE, SIZE, sample));
    CHECK(made = convert(source, to, bits, place_from, place_to));
    across_step = 1 << b->log2_chroma_w;
    down_step = 1 << b->log2_chroma_h;
    across_start = start_of(place_to, across_step, 0);
    down_start = start_of(place_to, down_step, 1);
    CHECK(made->format == (int)to);
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            CHECK(sample_get(made, 0, x, y) >> 8 == sample(8, 0, x, y));
    for (int y = EDGE; y < sample_height(made, 1) - EDGE / 2; y++)
        for (int x = EDGE; x < sample_width(made, 1) - EDGE / 2; x++)
            worst = FFMAX(worst, fabs(sample_get(made, 1, x, y) / 256.0 -
                                      wave(across_start + x * across_step,
                                           down_start + y * down_step)));
    av_frame_free(&made);
    if (worst > most)
        fprintf(stderr, "%s to %s: %.3f away\n", a->name, b->name, worst);
    CHECK(worst <= most);
    return 0;
}

/* Each field is a picture of half the height, whose lines are put back in their place */
static int check_fields(enum AVPixelFormat from, enum AVPixelFormat to)
{
    const AVPixFmtDescriptor *a = av_pix_fmt_desc_get(from), *b = av_pix_fmt_desc_get(to);
    AVFrame *source, *made;
    double worst = 0;

    across_start = 0;
    across_step = 1 << a->log2_chroma_w;
    down_step = 1 << a->log2_chroma_h;
    CHECK(source = frame_new(from, SIZE, SIZE, woven_sample));
    source->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
    CHECK(made = convert(source, to, 0, AVCHROMA_LOC_LEFT, AVCHROMA_LOC_LEFT));
    CHECK(made->flags & AV_FRAME_FLAG_INTERLACED);
    across_step = 1 << b->log2_chroma_w;
    down_step = 1 << b->log2_chroma_h;
    for (int y = 2 * EDGE / down_step; y < sample_height(made, 1) - 2 * EDGE / down_step; y++)
        for (int x = EDGE; x < sample_width(made, 1) - EDGE / 2; x++)
            worst = FFMAX(worst, fabs(sample_get(made, 1, x, y) / 256.0 -
                                      woven(x * across_step, y, down_step)));
    av_frame_free(&made);
    if (worst > 0.5)
        fprintf(stderr, "%s to %s, interlaced: %.3f away\n", a->name, b->name, worst);
    CHECK(worst <= 0.5);
    return 0;
}

static int check_places(void)
{
    const enum AVChromaLocation left = AVCHROMA_LOC_LEFT, middle = AVCHROMA_LOC_CENTER;
    const enum AVChromaLocation top = AVCHROMA_LOC_TOPLEFT;

    CHECK(check_place(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV422P16, 32, left, left) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV444P16, 32, left, left) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV444P16, 64, middle, left) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV422P16, 32, top, left) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV422P16, AV_PIX_FMT_YUV420P16, 32, left, left) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV422P16, AV_PIX_FMT_YUV420P16, 64, left, middle) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV444P16, AV_PIX_FMT_YUV420P16, 32, left, top) == 0);
    CHECK(check_place(AV_PIX_FMT_YUV411P, AV_PIX_FMT_YUV422P16, 32, left, left) == 0);
    return 0;
}

int main(void)
{
    /* flat for slow waves: it shows any chroma out of place */
    const VviChromaSettings flat = { 4, 6.0 };
    const enum AVChromaLocation left = AVCHROMA_LOC_LEFT;
    AVFrame *picture, *made;

    settings = &flat;
    CHECK(check_places() == 0);
    CHECK(check_fields(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV422P16) == 0);
    CHECK(check_fields(AV_PIX_FMT_YUV420P16, AV_PIX_FMT_YUV444P16) == 0);
    CHECK(check_fields(AV_PIX_FMT_YUV422P16, AV_PIX_FMT_YUV420P16) == 0);
    CHECK(check_fields(AV_PIX_FMT_YUV444P16, AV_PIX_FMT_YUV420P16) == 0);
    settings = NULL;
    CHECK(check_places() == 0);
    /* the same after a step, which gives pictures of the depth of the output */
    with_step = 1;
    CHECK(check_places() == 0);
    with_step = 0;

    /* what goes beyond is clipped: pure colours stay pure, and black does not become white */
    CHECK(picture = frame_new(AV_PIX_FMT_YUV420P, SIZE, SIZE, saturated));
    CHECK(made = convert(picture, AV_PIX_FMT_YUV444P, 0, left, left));
    for (int y = 0; y < SIZE; y++) {
        CHECK(sample_get(made, 1, 4, y) == 16 && sample_get(made, 1, SIZE - 4, y) == 240);
        for (int x = 0; x < SIZE; x++)
            CHECK(x < SIZE / 2 - 1 ? sample_get(made, 1, x, y) < 128 :
                  x > SIZE / 2 + 1 ? sample_get(made, 1, x, y) > 128 : 1);
    }
    av_frame_free(&made);

    /* one color stays that color, to the last bit */
    CHECK(picture = frame_new(AV_PIX_FMT_YUV420P, SIZE, SIZE, even));
    CHECK(made = convert(picture, AV_PIX_FMT_YUV444P10, 32, left, left));
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            CHECK(sample_get(made, 1, x, y) == 77 * 4 && sample_get(made, 2, x, y) == 201 * 4);
    av_frame_free(&made);

    /* each field keeps its own */
    by_field = 1;
    for (int bits = 32; bits <= 64; bits += 32) {
        CHECK(picture = frame_new(AV_PIX_FMT_YUV420P, SIZE, SIZE, sample));
        picture->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
        CHECK(made = convert(picture, AV_PIX_FMT_YUV422P10, bits, left, left));
        for (int y = 0; y < SIZE; y++)
            CHECK(sample_get(made, 1, 9, y) == (y % 2 ? 200 : 60) * 4);
        av_frame_free(&made);
    }
    return 0;
}
