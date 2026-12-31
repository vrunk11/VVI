/*
 * test_boost.c - colours are written in BT.2020 as each profile shows them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>

#include "../../src/core/light.h"
#include "../../src/core/overshoot.h"
#include "../../src/filters/boost/boost.h"
#include "check.h"

#define WIDTH 32
#define HEIGHT 16

static double got[3];
static int marked;
static enum AVColorTransferCharacteristic curve;    /* of the source */

static double sample(const AVFrame *picture, int plane)
{
    return ((const uint16_t *)(picture->data[plane] + HEIGHT / 2 * picture->linesize[plane]))
           [WIDTH / 2];
}

/* The colour in the middle, as signals of BT.2020 */
static int receive(void *context, const VviFormat *format, AVFrame *picture)
{
    const double y = (sample(picture, 0) - 256) / 3504, u = (sample(picture, 1) - 2048) / 3584;
    const double v = (sample(picture, 2) - 2048) / 3584;

    (void)context;
    if (picture->format != AV_PIX_FMT_YUV444P12)
        return AVERROR_BUG;
    got[0] = y + 1.4746 * v;
    got[2] = y + 1.8814 * u;
    got[1] = (y - 0.2627 * got[0] - 0.0593 * got[2]) / 0.678;
    marked = picture->color_trc == curve && picture->colorspace == AVCOL_SPC_BT2020_NCL &&
             format->color.primaries == AVCOL_PRI_BT2020 && format->color.range == AVCOL_RANGE_MPEG;
    return 0;
}

/* A picture of one colour, 8-bit samples with the matrix of BT.709 */
static int run(const char *profile, enum AVColorPrimaries primaries,
               enum AVColorTransferCharacteristic transfer, const int *color, int bits)
{
    VviFormat format = {
        .width = WIDTH, .height = HEIGHT, .pixels = AV_PIX_FMT_YUV420P, .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG, .primaries = primaries, .transfer = transfer,
                   .matrix = AVCOL_SPC_BT709 },
    };
    VviFormat target = format;
    AVFrame *picture = av_frame_alloc();
    VviChain *chain = vvi_chain_new(receive, NULL);
    int ret;

    curve = transfer;
    target.pixels = AV_PIX_FMT_YUV444P12;
    target.color = vvi_boost_color(&format.color, target.pixels);
    picture->format = format.pixels;
    picture->width = WIDTH;
    picture->height = HEIGHT;
    picture->pts = 0;
    picture->duration = VVI_TICKS / 25;
    ret = av_frame_get_buffer(picture, 0);
    for (int i = 0; ret >= 0 && i < 3; i++)
        for (int y = 0; y < (i ? HEIGHT / 2 : HEIGHT); y++)
            memset(picture->data[i] + y * picture->linesize[i], color[i], i ? WIDTH / 2 : WIDTH);
    if (ret >= 0 &&
        (ret = vvi_chain_add(chain, &vvi_boost, vvi_boost_profile(profile))) >= 0 &&
        (ret = vvi_chain_set_target(chain, &target)) >= 0 &&
        (ret = vvi_chain_open(chain, &format, bits)) >= 0 &&
        (ret = vvi_chain_push(chain, picture)) >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    return ret;
}

static int near(double red, double green, double blue)
{
    const double wanted[3] = { red, green, blue };

    for (int i = 0; i < 3; i++)
        if (fabs(got[i] - wanted[i]) > 0.004) {
            fprintf(stderr, "%g %g %g instead of %g %g %g\n", got[0], got[1], got[2], red, green,
                    blue);
            return 0;
        }
    return 1;
}

static double shown(double signal)
{
    return curve == AVCOL_TRC_SMPTE2084 ? vvi_from_pq(signal) :
           curve == AVCOL_TRC_ARIB_STD_B67 ? vvi_from_hlg(signal) : pow(signal, 2.4);
}

static double encoded(double light)
{
    return curve == AVCOL_TRC_SMPTE2084 ? vvi_to_pq(light) :
           curve == AVCOL_TRC_ARIB_STD_B67 ? vvi_to_hlg(light) : pow(light, 1 / 2.4);
}

/* What light in these shares of red, green and blue is in BT.2020, held back towards the colour as
   it was, in the other ones */
static int near_mix(const double mix[3][3], const double own[3][3], double hold, const double *rgb)
{
    double wanted[3], light[3], pure, by;

    for (int i = 0; i < 3; i++)
        light[i] = shown(rgb[i]);
    pure = 1 - FFMIN3(light[0], light[1], light[2]) / FFMAX3(light[0], light[1], light[2]);
    by = 1 / (1 + hold * pow(pure, 4));
    for (int i = 0; i < 3; i++) {
        double sum = 0;

        for (int j = 0; j < 3; j++)
            sum += (mix[i][j] * by + own[i][j] * (1 - by)) * light[j];
        wanted[i] = encoded(FFMAX(sum, 0));
    }
    return near(wanted[0], wanted[1], wanted[2]);
}

static int levels[WIDTH * HEIGHT];

static int read_levels(void *context, const VviFormat *format, AVFrame *picture)
{
    (void)context;
    if (picture->format != AV_PIX_FMT_YUV420P10 || format->overflow)
        return AVERROR_BUG;
    for (int i = 0; i < WIDTH * HEIGHT; i++)
        levels[i] = ((const uint16_t *)(picture->data[0] + i / WIDTH * picture->linesize[0]))
                    [i % WIDTH];
    return 0;
}

/* Every level of grey that limited range can hold, two samples each: what goes beyond black and
   white is back before the boost, but for a trace of the deepest blacks, which the curve treats
   more gently, and with the two more bits of the boost each stays apart.
   overflow: what the source says; without one, nothing is touched. */
static int check_overshoot(enum VviOverflow overflow, int bits)
{
    static const VviOvershootSettings settings = { 0 };
    VviFormat format = {
        .width = WIDTH, .height = HEIGHT, .pixels = AV_PIX_FMT_YUV420P, .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG, .primaries = AVCOL_PRI_BT709,
                   .transfer = AVCOL_TRC_BT709, .matrix = AVCOL_SPC_BT709 },
        .overflow = overflow,
    };
    VviFormat target = format;
    AVFrame *picture = av_frame_alloc();
    VviChain *chain = vvi_chain_new(read_levels, NULL);

    CHECK(picture && chain);
    target.pixels = AV_PIX_FMT_YUV420P10;
    target.color = vvi_boost_color(&format.color, target.pixels);
    picture->format = format.pixels;
    picture->width = WIDTH;
    picture->height = HEIGHT;
    picture->pts = 0;
    picture->duration = VVI_TICKS / 25;
    CHECK(av_frame_get_buffer(picture, 0) == 0);
    for (int i = 0; i < WIDTH * HEIGHT; i++)
        picture->data[0][i / WIDTH * picture->linesize[0] + i % WIDTH] =
            (uint8_t)FFMIN(1 + i / 2, 254);
    for (int i = 1; i < 3; i++)
        memset(picture->data[i], 128, (size_t)HEIGHT / 2 * picture->linesize[i]);
    CHECK(vvi_chain_add(chain, &vvi_overshoot, &settings) == 0 &&
          vvi_chain_add(chain, &vvi_boost, vvi_boost_profile("high")) == 0 &&
          vvi_chain_set_target(chain, &target) == 0 && vvi_chain_open(chain, &format, bits) == 0);
    CHECK((vvi_chain_delay(chain) > 0) == (overflow != VVI_INSIDE));
    CHECK(vvi_chain_push(chain, picture) == 0 && vvi_chain_finish(chain) == 0);
    for (int i = 2; i < 2 * 254; i += 2)
        CHECK(levels[i] > levels[i - 2]);
    if (overflow)
        CHECK(levels[0] >= 48 && levels[2 * 253] <= 941);
    else
        CHECK(levels[0] == 4 && levels[2 * 253] == 254 * 4);
    CHECK(abs(levels[2 * 127] - 128 * 4) <= 1);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    return 0;
}

int main(void)
{
    static const int white[] = { 235, 128, 128 }, black[] = { 16, 128, 128 };
    static const int beyond[] = { 250, 128, 128 }, under[] = { 5, 128, 128 };
    static const int skin[] = { 110, 116, 152 }, cool[] = { 110, 140, 104 };
    static const enum AVColorTransferCharacteristic hdr[] = {
        AVCOL_TRC_SMPTE2084, AVCOL_TRC_ARIB_STD_B67,
    };
    static const char *const names[] = { "low", "medium", "high" };
    /* from 35 % of the way from BT.709 to BT.2020, to BT.2020 */
    static const double medium[3][3] = {
        { 0.786290, 0.184655, 0.029056 },
        { 0.053630, 0.938748, 0.007622 },
        { 0.012722, 0.049356, 0.937922 },
    };
    /* ITU-R BT.2087, from BT.709 to BT.2020 */
    static const double own[3][3] = {
        { 0.627404, 0.329283, 0.043313 },
        { 0.069097, 0.919540, 0.011362 },
        { 0.016391, 0.088013, 0.895595 },
    };
    const double y = (110 - 16) / 219.0, u = (140 - 128) / 224.0, v = (104 - 128) / 224.0;
    const double rgb[3] = { y + 1.5748 * v, y - 0.187324 * u - 0.468124 * v, y + 1.8556 * u };

    CHECK(!vvi_boost_profile("strong") && !vvi_boost_profile("4") && !vvi_boost_profile(""));
    CHECK(vvi_boost_profile("none")->strength == 0 &&
          vvi_boost_profile("0") == vvi_boost_profile("none"));
    CHECK(vvi_boost_profile("1") == vvi_boost_profile("low") &&
          vvi_boost_profile("2") == vvi_boost_profile("medium") &&
          vvi_boost_profile("3") == vvi_boost_profile("high"));
    for (int bits = 32; bits <= 64; bits += 32)
        CHECK(check_overshoot(VVI_NEAR, bits) == 0 && check_overshoot(VVI_INSIDE, bits) == 0);
    for (int bits = 32; bits <= 64; bits += 32) {
        double red_over_green = 0;

        for (int i = 0; i < 3; i++) {
            CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, white, bits) == 0 && marked);
            CHECK(near(1, 1, 1));
            CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, black, bits) == 0);
            CHECK(near(0, 0, 0));
            /* what limited range holds beyond black and white is still there */
            CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, beyond, bits) == 0);
            CHECK(near(234 / 219.0, 234 / 219.0, 234 / 219.0));
            CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, under, bits) == 0);
            CHECK(near(-11 / 219.0, -11 / 219.0, -11 / 219.0));
            /* each profile is more saturated than the one before */
            CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, skin, bits) == 0);
            CHECK(got[0] / got[1] > red_over_green + 0.01);
            red_over_green = got[0] / got[1];
        }
        CHECK(run("medium", AVCOL_PRI_BT709, AVCOL_TRC_BT709, cool, bits) == 0);
        CHECK(near_mix(medium, own, 4 * 0.35, rgb));
        /* BT.2020 has nowhere to go */
        CHECK(run("high", AVCOL_PRI_BT2020, AVCOL_TRC_BT709, cool, bits) == 0);
        CHECK(near(rgb[0], rgb[1], rgb[2]));
        /* the light of HDR stays, only its colours change */
        for (int i = 0; i < 2; i++) {
            CHECK(run("high", AVCOL_PRI_BT709, hdr[i], white, bits) == 0 && marked);
            CHECK(near(1, 1, 1));
            CHECK(run("high", AVCOL_PRI_BT709, hdr[i], black, bits) == 0);
            CHECK(near(0, 0, 0));
            CHECK(run("medium", AVCOL_PRI_BT709, hdr[i], cool, bits) == 0 && marked);
            CHECK(near_mix(medium, own, 4 * 0.35, rgb));
        }
    }
    /* from grey to each pure colour, each step is more saturated than the one before */
    for (int i = 0; i < 3; i++)
        for (int hue = 1; hue < 7; hue++) {
            double last = -1;

            for (int step = 0; step <= 8; step++) {
                const double other = 0.9 * pow((8 - step) / 8.0, 1 / 2.4);
                const double red = hue & 1 ? 0.9 : other, green = hue & 2 ? 0.9 : other;
                const double blue = hue & 4 ? 0.9 : other;
                const double luma = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
                const int color[] = {
                    (int)lrint(16 + 219 * luma),
                    (int)lrint(128 + 224 * (blue - luma) / 1.8556),
                    (int)lrint(128 + 224 * (red - luma) / 1.5748),
                };
                double pure;

                CHECK(run(names[i], AVCOL_PRI_BT709, AVCOL_TRC_BT709, color, 32) == 0);
                pure = 1 - pow(FFMAX(FFMIN3(got[0], got[1], got[2]), 0) /
                               FFMAX3(got[0], got[1], got[2]), 2.4);
                CHECK(pure > last);
                last = pure;
            }
        }
    for (double signal = 0; signal <= 1; signal += 0.125)
        CHECK(fabs(vvi_to_hlg(vvi_from_hlg(signal)) - signal) < 1e-6);
    return 0;
}
