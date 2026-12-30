/*
 * test_pack.c - a step written once processes every pixel format, with one rounding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/error.h>

#include "vvi/chain.h"
#include "check.h"
#include "samples.h"
#include "../../src/core/pack.h"

/* Odd, so that subsampled chroma is rounded */
#define WIDTH 37
#define HEIGHT 21

/* Every sample different from its neighbours, over the whole range */
static int pattern(int depth, int component, int x, int y)
{
    return (int)((x * 7919u + y * 104729u + component * 15485863u) % (1u << depth));
}

/* Mirrors the picture: samples move, none may change */
static int mirror_process(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    for (int i = 0; i < picture->count; i++)
        for (int y = 0; y < picture->planes[i].height; y++) {
            int32_t *narrow = vvi_line32(picture, i, y);
            int64_t *wide = vvi_line64(picture, i, y);

            for (int left = 0, right = picture->planes[i].width - 1; left < right; left++, right--)
                if (picture->bits == 64) {
                    int64_t kept = wide[left];
                    wide[left] = wide[right];
                    wide[right] = kept;
                } else {
                    int32_t kept = narrow[left];
                    narrow[left] = narrow[right];
                    narrow[right] = kept;
                }
        }
    return vvi_next(next, picture);
}

/* Multiplies by a fraction */
static int gain_open(void *state, const void *settings, const VviFormat *in,
                     const VviFormat *target, VviFormat *out)
{
    (void)target;
    const AVRational by = *(const AVRational *)settings;

    (void)in;
    if (by.num != by.den)
        out->overflow = by.num > by.den ? VVI_BEYOND : VVI_INSIDE;
    *(AVRational *)state = by;
    return 0;
}

static int gain_process(void *state, VviPicture *picture, VviNext *next)
{
    const AVRational gain = *(AVRational *)state;

    for (int i = 0; i < picture->count; i++)
        for (int y = 0; y < picture->planes[i].height; y++)
            for (int x = 0; x < picture->planes[i].width; x++)
                if (picture->bits == 64) {
                    int64_t *sample = vvi_line64(picture, i, y) + x;
                    *sample = *sample * gain.num / gain.den;
                } else {
                    int32_t *sample = vvi_line32(picture, i, y) + x;
                    *sample = (int32_t)((int64_t)*sample * gain.num / gain.den);
                }
    return vvi_next(next, picture);
}

static const VviStepType mirror = { "mirror", 0, NULL, mirror_process, NULL, NULL, 0 };
static const VviStepType gain = {
    "gain", sizeof(AVRational), gain_open, gain_process, NULL, NULL, 0
};

static int keep(void *context, const VviFormat *format, AVFrame *picture)
{
    if (picture->format != (int)format->pixels)
        return AVERROR_BUG;
    av_frame_unref(context);
    av_frame_move_ref(context, picture);
    return 0;
}

/* Sends a picture through a chain, which is freed */
static int through(VviChain *chain, AVFrame *picture, enum AVColorRange range,
                   int bits, int depth)
{
    const VviFormat format = {
        .width = picture->width, .height = picture->height, .pixels = picture->format,
        .color.range = range,
    };
    int ret = vvi_chain_open(chain, &format, bits);

    if (ret >= 0 && depth)
        ret = vvi_chain_set_depth(chain, depth);
    if (ret >= 0)
        ret = vvi_chain_push(chain, picture);
    if (ret >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    return ret;
}

static int check_mirror(enum AVPixelFormat pixels, int bits)
{
    AVFrame *picture = frame_new(pixels, WIDTH, HEIGHT, pattern);
    AVFrame *result = av_frame_alloc();
    VviChain *chain = vvi_chain_new(keep, result);
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);

    CHECK(picture && result && chain && vvi_chain_add(chain, &mirror, NULL) == 0);
    CHECK(through(chain, picture, AVCOL_RANGE_JPEG, bits, 0) == 0);
    CHECK(result->format == (int)pixels && result->width == WIDTH && result->height == HEIGHT);
    for (int i = 0; i < format->nb_components; i++)
        for (int y = 0; y < sample_height(result, i); y++)
            for (int x = 0; x < sample_width(result, i); x++)
                CHECK(sample_get(result, i, x, y) ==
                      pattern(format->comp[i].depth, i, sample_width(result, i) - 1 - x, y));
    av_frame_free(&picture);
    av_frame_free(&result);
    return 0;
}

/* Goes far beyond black and white in the last line, which asks for the whole
   curve, and changes nothing else */
static int bold_open(void *state, const void *settings, const VviFormat *in,
                     const VviFormat *target, VviFormat *out)
{
    (void)target;
    (void)state;
    (void)settings;
    (void)in;
    out->overflow = VVI_BEYOND;
    return 0;
}

static int bold_process(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    for (int i = 0; i < picture->count; i++)
        for (int x = 0; x < 2; x++)
            if (picture->bits == 64)
                vvi_line64(picture, i, picture->planes[i].height - 1)[x] = VVI_UNIT64 * (3 * x - 1);
            else
                vvi_line32(picture, i, picture->planes[i].height - 1)[x] =
                    x ? INT32_MAX : -VVI_UNIT32;
    return vvi_next(next, picture);
}

static const VviStepType bold = { "bold", 0, bold_open, bold_process, NULL, NULL, 0 };

#define SIDE 128                /* SIDE * SIDE levels: 14 bits */

static int ramp(int depth, int component, int x, int y)
{
    (void)component;
    return (y * SIDE + x) & ((1 << depth) - 1);
}

/* With the fewest more bits, no two levels of the source become one */
static int check_levels(enum AVPixelFormat pixels, enum AVColorRange range, int bits)
{
    const int depth = av_pix_fmt_desc_get(pixels)->comp[0].depth;
    AVFrame *picture = frame_new(pixels, SIDE, SIDE + 1, ramp);
    AVFrame *result = av_frame_alloc();
    VviChain *chain = vvi_chain_new(keep, result);

    CHECK(picture && result && chain && vvi_chain_add(chain, &bold, NULL) == 0);
    CHECK(through(chain, picture, range, bits, 0) == 0);
    CHECK(av_pix_fmt_desc_get(result->format)->comp[0].depth > depth);
    /* the whole curve is there: white, all ones, went down */
    CHECK(sample_get(result, 0, ((1 << depth) - 1) % SIDE, ((1 << depth) - 1) / SIDE) <
          (1 << av_pix_fmt_desc_get(result->format)->comp[0].depth) * 0.97);
    for (int i = 0; i < 3; i++)
        for (int level = 1; level < 1 << depth; level++)
            CHECK(sample_get(result, i, level % SIDE, level / SIDE) >
                  sample_get(result, i, (level - 1) % SIDE, (level - 1) / SIDE));
    av_frame_free(&picture);
    av_frame_free(&result);
    return 0;
}

static int constant;

static int same_everywhere(int depth, int component, int x, int y)
{
    (void)depth;
    (void)component;
    (void)x;
    (void)y;
    return constant;
}

typedef struct Case {
    enum AVPixelFormat pixels;
    enum AVColorRange range;
    int depth;                  /* asked for; 0: the chain chooses */
    AVRational gains[2];        /* 0/0: none */
    int component, in, out;
} Case;

#define TV AVCOL_RANGE_MPEG
#define PC AVCOL_RANGE_JPEG

static const Case cases[] = {
    /* more bits, limited range: black and white keep their meaning */
    { AV_PIX_FMT_YUV420P, TV, 10, { { 0 } }, 0, 16, 64 },
    { AV_PIX_FMT_YUV420P, TV, 10, { { 0 } }, 0, 235, 940 },
    { AV_PIX_FMT_YUV420P, TV, 16, { { 0 } }, 1, 240, 61440 },
    /* full range: white is the largest value, grey stays grey */
    { AV_PIX_FMT_YUV420P, PC, 10, { { 0 } }, 0, 255, 1023 },
    { AV_PIX_FMT_YUV420P, PC, 10, { { 0 } }, 0, 0, 0 },
    { AV_PIX_FMT_YUV420P, PC, 10, { { 0 } }, 1, 128, 512 },
    { AV_PIX_FMT_GBRP, AVCOL_RANGE_UNSPECIFIED, 12, { { 0 } }, 1, 255, 4095 },
    { AV_PIX_FMT_YUVA420P, TV, 10, { { 0 } }, 3, 255, 1023 },
    /* fewer bits: to the nearest */
    { AV_PIX_FMT_YUV420P10, TV, 8, { { 0 } }, 0, 65, 16 },
    { AV_PIX_FMT_YUV420P10, TV, 8, { { 0 } }, 0, 66, 17 },
    { AV_PIX_FMT_YUV420P16, PC, 8, { { 0 } }, 0, 65535, 255 },
    /* brighter than white between two steps, and nothing is lost */
    { AV_PIX_FMT_YUV420P, TV, 0, { { 2, 1 }, { 1, 2 } }, 0, 201, 201 },
    { AV_PIX_FMT_YUV420P16, TV, 0, { { 2, 1 }, { 1, 2 } }, 0, 65535, 65535 },
    { AV_PIX_FMT_YUV420P, TV, 8, { { 1, 3 }, { 3, 1 } }, 0, 200, 200 },
    { AV_PIX_FMT_YUV420P, TV, 0, { { -1, 2 }, { -2, 1 } }, 0, 200, 200 },
    /* more bits than the source: black, white and beyond are rolled off */
    { AV_PIX_FMT_YUV420P, TV, 0, { { 3, 2 }, { 1, 1 } }, 0, 200, 487 },
    { AV_PIX_FMT_YUV420P, TV, 10, { { 3, 2 }, { 1, 1 } }, 0, 200, 974 },
    { AV_PIX_FMT_YUV420P, TV, 0, { { 3, 2 }, { 1, 1 } }, 0, 80, 240 },
    { AV_PIX_FMT_YUV420P, PC, 0, { { -1, 10 }, { 3, 2 } }, 0, 200, 1 },
    /* nothing beyond in the picture: black and white stay what they are */
    { AV_PIX_FMT_YUV420P, PC, 0, { { 3, 2 }, { 1, 1 } }, 0, 0, 0 },
    { AV_PIX_FMT_YUV420P, PC, 0, { { 3, 2 }, { 1, 1 } }, 0, 170, 511 },
    { AV_PIX_FMT_YUV420P, TV, 0, { { 3, 2 }, { 1, 1 } }, 0, 156, 468 },
    /* the same with as many bits as the source, or fewer: nothing is clipped */
    { AV_PIX_FMT_YUV420P, TV, 8, { { 3, 2 }, { 1, 1 } }, 0, 200, 244 },
    { AV_PIX_FMT_YUV420P10, TV, 8, { { 3, 2 }, { 1, 1 } }, 0, 800, 244 },
    { AV_PIX_FMT_YUV420P, TV, 8, { { 3, 2 }, { 1, 1 } }, 0, 156, 234 },
    { AV_PIX_FMT_YUV420P16, TV, 0, { { 3, 2 }, { 1, 1 } }, 0, 60000, 63588 },
    { AV_PIX_FMT_YUV420P10, TV, 8, { { 3, 2 }, { 1, 1 } }, 0, 624, 234 },
    /* a step that said it would not go beyond is clipped */
    { AV_PIX_FMT_YUV420P, TV, 0, { { -1, 1 }, { 1, 1 } }, 0, 200, 0 },
};

static int check_case(const Case *test, int bits)
{
    AVFrame *picture, *result = av_frame_alloc();
    VviChain *chain = vvi_chain_new(keep, result);
    int got;

    constant = test->in;
    picture = frame_new(test->pixels, 32, 16, same_everywhere);
    CHECK(picture && result && chain);
    for (int i = 0; i < 2 && test->gains[i].den; i++)
        CHECK(vvi_chain_add(chain, &gain, &test->gains[i]) == 0);
    CHECK(through(chain, picture, test->range, bits, test->depth) == 0);
    got = sample_get(result, test->component, 3, 3);
    if (got != test->out) {
        fprintf(stderr, "%d becomes %d instead of %d\n", test->in, got, test->out);
        return 1;
    }
    av_frame_free(&picture);
    av_frame_free(&result);
    return 0;
}

/* Every value that limited range can write, from 1 to 254: this source goes beyond white */
static int from_1_to_254(int depth, int component, int x, int y)
{
    (void)depth;
    (void)y;
    return component ? 128 : FFMIN(x + 1, 254);
}

/* It comes back within full range, and is told so. A few values out are left to compression. */
static int check_beyond(int bits)
{
    VviFormat format = {
        .width = 254, .height = 100, .pixels = AV_PIX_FMT_YUV444P, .color.range = TV,
    };
    AVFrame *picture = frame_new(format.pixels, 254, 100, from_1_to_254);
    AVFrame *result = av_frame_alloc();
    VviChain *chain = vvi_chain_new(keep, result);
    VviFormat target;
    int levels = 1;

    CHECK(picture && result && chain && vvi_goes_beyond(picture, &format));
    format.color.range = PC;
    CHECK(!vvi_goes_beyond(picture, &format));
    format.color.range = TV;

    format.overflow = VVI_NEAR;
    target = format;
    target.color.range = PC;
    CHECK(vvi_chain_set_target(chain, &target) == 0 && vvi_chain_open(chain, &format, bits) == 0);
    CHECK(vvi_chain_format(chain)->pixels == format.pixels);
    CHECK(vvi_chain_push(chain, picture) == 0 && vvi_chain_finish(chain) == 0);
    CHECK(result->format == (int)format.pixels && result->color_range == PC);
    for (int x = 1; x < 254; x++) {
        const int step = sample_get(result, 0, x, 50) - sample_get(result, 0, x - 1, 50);

        CHECK(step >= 0);
        levels += step > 0;
    }
    /* clipping would keep 220 */
    CHECK(levels >= 230 && sample_get(result, 0, 253, 50) == 255);
    CHECK(sample_get(result, 0, 234, 50) < 245 && sample_get(result, 1, 9, 9) == 128);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    av_frame_free(&result);

    constant = 128;
    picture = frame_new(format.pixels, 254, 100, same_everywhere);
    CHECK(picture);
    for (int x = 0; x < 254; x++)
        picture->data[0][x] = x < 200 ? 254 : 128;
    CHECK(!vvi_goes_beyond(picture, &format));
    for (int x = 0; x < 254; x++)
        picture->data[0][picture->linesize[0] + x] = 1;
    CHECK(vvi_goes_beyond(picture, &format));
    av_frame_free(&picture);
    return 0;
}

/* To the other range: one level of the source, and what it becomes */
static int check_range(int bits)
{
    static const struct {
        enum AVPixelFormat from, to;
        enum AVColorRange in_range, out_range;
        int component, in, out;
    } changes[] = {
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, TV, PC, 0, 16, 0 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, TV, PC, 0, 235, 255 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P10, TV, PC, 0, 235, 1023 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, TV, PC, 1, 128, 128 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, TV, PC, 1, 240, 255 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, PC, TV, 0, 0, 16 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, PC, TV, 0, 255, 235 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P9, PC, TV, 0, 255, 470 },
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P9, PC, TV, 2, 128, 256 },
        { AV_PIX_FMT_YUV444P10, AV_PIX_FMT_YUV444P10, PC, TV, 0, 1023, 940 },
        { AV_PIX_FMT_YUVJ444P, AV_PIX_FMT_YUV444P, PC, TV, 0, 255, 235 },
        { AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUVA444P, PC, TV, 3, 255, 255 },
        /* a label that says what was already meant */
        { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P, AVCOL_RANGE_UNSPECIFIED, TV, 0, 235, 235 },
    };

    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); i++) {
        const VviFormat format = {
            .width = 32, .height = 16, .pixels = changes[i].from,
            .color.range = changes[i].in_range,
        };
        AVFrame *picture, *result = av_frame_alloc();
        VviChain *chain = vvi_chain_new(keep, result);
        VviFormat target = format;
        int got;

        constant = changes[i].in;
        picture = frame_new(format.pixels, 32, 16, same_everywhere);
        CHECK(picture && result && chain);
        target.pixels = changes[i].to;
        target.color.range = changes[i].out_range;
        CHECK(vvi_chain_set_target(chain, &target) == 0);
        CHECK(vvi_chain_open(chain, &format, bits) == 0);
        CHECK(vvi_chain_push(chain, picture) == 0 && vvi_chain_finish(chain) == 0);
        CHECK(result->format == (int)target.pixels && result->color_range == target.color.range);
        got = sample_get(result, changes[i].component, 3, 3);
        if (got != changes[i].out) {
            fprintf(stderr, "range change %d: %d becomes %d\n", (int)i, changes[i].in, got);
            return 1;
        }
        vvi_chain_free(chain);
        av_frame_free(&picture);
        av_frame_free(&result);
    }
    return 0;
}

int main(void)
{
    static const enum AVPixelFormat formats[] = {
        AV_PIX_FMT_GRAY8, AV_PIX_FMT_GRAY10, AV_PIX_FMT_GRAY16, AV_PIX_FMT_YA8,
        AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P9, AV_PIX_FMT_YUV420P10,
        AV_PIX_FMT_YUV420P12, AV_PIX_FMT_YUV420P14, AV_PIX_FMT_YUV420P16,
        AV_PIX_FMT_YUV411P, AV_PIX_FMT_YUV440P, AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV422P10,
        AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P12, AV_PIX_FMT_YUV444P16, AV_PIX_FMT_YUVA444P10,
        AV_PIX_FMT_NV12, AV_PIX_FMT_P010, AV_PIX_FMT_P016, AV_PIX_FMT_X2RGB10,
        AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10, AV_PIX_FMT_GBRP12, AV_PIX_FMT_GBRP16,
        AV_PIX_FMT_RGB24, AV_PIX_FMT_BGR0, AV_PIX_FMT_RGB565, AV_PIX_FMT_RGB48, AV_PIX_FMT_RGBA64,
    };
    const VviFormat palette = { .width = 32, .height = 16, .pixels = AV_PIX_FMT_PAL8 };
    VviChain *chain;

    for (int bits = 32; bits <= 64; bits += 32) {
        if (check_beyond(bits) || check_range(bits))
            return 1;
        for (size_t i = 0; i < sizeof(formats) / sizeof(*formats); i++)
            if (check_mirror(formats[i], bits)) {
                fprintf(stderr, "with %s in %d bits\n", av_get_pix_fmt_name(formats[i]), bits);
                return 1;
            }
        for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
            if (check_case(&cases[i], bits)) {
                fprintf(stderr, "case %d in %d bits\n", (int)i, bits);
                return 1;
            }
    }

    {
        static const enum AVPixelFormat sources[] = {
            AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P9, AV_PIX_FMT_YUV444P10, AV_PIX_FMT_YUV444P12,
            AV_PIX_FMT_YUV444P14, AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10, AV_PIX_FMT_GBRP12,
        };

        for (size_t i = 0; i < sizeof(sources) / sizeof(*sources); i++)
            for (int range = TV; range <= PC; range++)
                if (check_levels(sources[i], range, i % 2 ? 64 : 32)) {
                    fprintf(stderr, "levels of %s, range %d\n",
                            av_get_pix_fmt_name(sources[i]), range);
                    return 1;
                }
    }

    /* a step that can go above white says so at the end of the chain */
    {
        const VviFormat format = { .width = 32, .height = 16, .pixels = AV_PIX_FMT_YUV420P };
        const AVRational darker = { 1, 2 }, brighter = { 3, 2 };

        CHECK(chain = vvi_chain_new(keep, NULL));
        CHECK(vvi_chain_add(chain, &gain, &darker) == 0);
        CHECK(vvi_chain_open(chain, &format, 0) == 0 && !vvi_chain_format(chain)->overflow);
        vvi_chain_free(chain);
        CHECK(chain = vvi_chain_new(keep, NULL));
        CHECK(vvi_chain_add(chain, &gain, &brighter) == 0);
        CHECK(vvi_chain_add(chain, &mirror, NULL) == 0);
        CHECK(vvi_chain_open(chain, &format, 0) == 0 && vvi_chain_format(chain)->overflow);
        CHECK(vvi_chain_format(chain)->pixels == AV_PIX_FMT_YUV420P9);
        vvi_chain_free(chain);
    }

    /* no samples to reach: refused rather than damaged */
    CHECK(chain = vvi_chain_new(keep, NULL));
    CHECK(vvi_chain_add(chain, &mirror, NULL) == 0);
    CHECK(vvi_chain_open(chain, &palette, 0) == AVERROR(ENOSYS));
    vvi_chain_free(chain);
    return 0;
}
