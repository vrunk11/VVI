/*
 * test_hdr.c - SDR colours get the light and the primaries asked for in HDR10
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>

#include "../../src/core/overshoot.h"
#include "../../src/filters/hdr/hdr.h"
#include "check.h"

#define WIDTH 32
#define HEIGHT 16

static double got[3];
static int marked;
static int beyond;

/* SMPTE ST 2084, from a signal to cd/m2 */
static double light_of(double signal)
{
    const double power = pow(FFMAX(signal, 0), 4096 / (2523.0 * 128));

    return 10000 * pow(FFMAX(power - 3424.0 / 4096, 0) /
                       (2413.0 / 128 - 2392.0 / 128 * power), 16384 / 2610.0);
}

static double sample(const AVFrame *picture, int plane)
{
    return ((const uint16_t *)(picture->data[plane] + HEIGHT / 2 * picture->linesize[plane]))
           [WIDTH / 2];
}

/* The colour in the middle, in light of BT.2020 */
static int receive(void *context, const VviFormat *format, AVFrame *picture)
{
    const double y = (sample(picture, 0) - 64) / 876, u = (sample(picture, 1) - 512) / 896;
    const double v = (sample(picture, 2) - 512) / 896;
    const double red = y + 1.4746 * v, blue = y + 1.8814 * u;

    (void)context;
    if (picture->format != AV_PIX_FMT_YUV444P10)
        return AVERROR_BUG;
    got[0] = light_of(red);
    got[1] = light_of((y - 0.2627 * red - 0.0593 * blue) / 0.678);
    got[2] = light_of(blue);
    marked = picture->color_trc == AVCOL_TRC_SMPTE2084 && format->color.has_mastering &&
             format->color.primaries == AVCOL_PRI_BT2020 && format->color.range == AVCOL_RANGE_MPEG;
    return 0;
}

/* A picture of one colour, 8-bit samples of BT.709. beyond: what goes beyond black and white is
   brought back before. */
static int run(const VviHdrSettings *settings, enum AVPixelFormat pixels,
               enum AVColorRange range, enum AVColorTransferCharacteristic transfer,
               const int *color, int bits)
{
    static const VviOvershootSettings usual = { 0 };
    VviFormat format = {
        .width = WIDTH, .height = HEIGHT, .pixels = pixels, .frame_rate = { 25, 1 },
        .color = { .range = range, .primaries = AVCOL_PRI_BT709, .transfer = transfer,
                   .matrix = AVCOL_SPC_BT709 },
        .overflow = beyond ? VVI_NEAR : VVI_INSIDE,
    };
    VviFormat target = format;
    AVFrame *picture = av_frame_alloc();
    VviChain *chain = vvi_chain_new(receive, NULL);
    int ret;

    target.pixels = AV_PIX_FMT_YUV444P10;
    target.color = vvi_hdr_color(settings, &format.color, target.pixels);
    picture->format = pixels;
    picture->width = WIDTH;
    picture->height = HEIGHT;
    picture->pts = 0;
    picture->duration = VVI_TICKS / 25;
    ret = av_frame_get_buffer(picture, 0);
    for (int i = 0; ret >= 0 && i < 3; i++)
        for (int y = 0; y < (i && pixels == AV_PIX_FMT_YUV420P ? HEIGHT / 2 : HEIGHT); y++)
            memset(picture->data[i] + y * picture->linesize[i], color[i],
                   i && pixels == AV_PIX_FMT_YUV420P ? WIDTH / 2 : WIDTH);
    if (ret >= 0 && (ret = vvi_chain_add(chain, &vvi_overshoot, &usual)) >= 0 &&
        (ret = vvi_chain_add(chain, &vvi_hdr, settings)) >= 0 &&
        (ret = vvi_chain_set_target(chain, &target)) >= 0 &&
        (ret = vvi_chain_open(chain, &format, bits)) >= 0 &&
        (ret = vvi_chain_push(chain, picture)) >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    return ret;
}

/* Within 3 %, which 10 bits of limited YUV need */
static int near(double red, double green, double blue)
{
    const double wanted[3] = { red, green, blue };

    for (int i = 0; i < 3; i++)
        if (fabs(got[i] - wanted[i]) > 0.5 + 0.03 * wanted[i]) {
            fprintf(stderr, "%g %g %g instead of %g %g %g\n", got[0], got[1], got[2], red, green,
                    blue);
            return 0;
        }
    return 1;
}

int main(void)
{
    static const int white[] = { 235, 128, 128 }, black[] = { 16, 128, 128 };
    static const int grey[] = { 126, 128, 128 }, red[] = { 63, 102, 240 };
    static const int bright[] = { 255, 128, 128 };
    static const int full_white[] = { 255, 128, 128 };
    static const enum AVPixelFormat layouts[] = { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV444P };
    const VviHdrSettings p3 = { 400, AVCOL_PRI_SMPTE432 };
    const VviHdrSettings faithful = { 200, AVCOL_PRI_UNSPECIFIED };
    const VviHdrSettings widest = { 200, AVCOL_PRI_BT2020 };
    const enum AVColorTransferCharacteristic sdr = AVCOL_TRC_BT709;

    for (int bits = 32; bits <= 64; bits += 32)
        for (int i = 0; i < 2; i++) {
            const enum AVPixelFormat pixels = layouts[i];

            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, white, bits) == 0);
            CHECK(marked && near(400, 400, 400));
            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, black, bits) == 0 && near(0, 0, 0));
            /* half of the signal, and nothing of the grey is coloured */
            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, grey, bits) == 0);
            CHECK(near(76.6, 76.6, 76.6));
            /* beyond white there is still something */
            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, bright, bits) == 0);
            CHECK(near(493, 493, 493));
            /* unless the source uses that room: then it is brought back to white */
            beyond = 1;
            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, bright, bits) == 0);
            CHECK(near(400, 400, 400));
            beyond = 0;
            CHECK(run(&p3, pixels, AVCOL_RANGE_JPEG, sdr, full_white, bits) == 0);
            CHECK(near(400, 400, 400));
            /* the red of BT.709, by the matrices of ITU-R BT.2087 and of P3 */
            CHECK(run(&faithful, pixels, AVCOL_RANGE_MPEG, sdr, red, bits) == 0);
            CHECK(near(125.5, 13.8, 3.3));
            CHECK(run(&p3, pixels, AVCOL_RANGE_MPEG, sdr, red, bits) == 0);
            CHECK(near(301.5, 18.3, 0));
            CHECK(run(&widest, pixels, AVCOL_RANGE_MPEG, sdr, red, bits) == 0);
            CHECK(near(200, 0, 0));
        }
    CHECK(run(&p3, AV_PIX_FMT_YUV420P, AVCOL_RANGE_MPEG, AVCOL_TRC_SMPTE2084, white, 32) < 0);
    CHECK(run(&p3, AV_PIX_FMT_YUV420P, AVCOL_RANGE_MPEG, AVCOL_TRC_ARIB_STD_B67, white, 32) < 0);
    return 0;
}
