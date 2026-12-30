/*
 * test_sdr.c - HDR colours get their light and their saturation back in SDR
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdlib.h>

#include <libavutil/error.h>

#include "../../src/filters/hdr/hdr.h"
#include "../../src/filters/sdr/sdr.h"
#include "check.h"

#define WIDTH 32
#define HEIGHT 16

static int got[3];          /* on the left */
static int right[3];
static int pictures;
static int marked;
static enum AVColorPrimaries written;       /* those the output should say */

static int receive(void *context, const VviFormat *format, AVFrame *picture)
{
    (void)context;
    if (picture->format != AV_PIX_FMT_YUV444P12)
        return AVERROR_BUG;
    for (int i = 0; i < 3; i++) {
        const uint16_t *line = (const uint16_t *)(picture->data[i] +
                                                  HEIGHT / 2 * picture->linesize[i]);

        got[i] = line[WIDTH / 4];
        right[i] = line[WIDTH * 3 / 4];
    }
    pictures++;
    marked = picture->color_trc == AVCOL_TRC_BT709 && picture->colorspace == AVCOL_SPC_BT709 &&
             format->color.primaries == written && !format->color.has_mastering &&
             !format->color.has_light;
    return 0;
}

/* A picture of two colours, in 10 bits. SDR ones go through HDR first. */
static int run_two(const VviHdrSettings *there, const VviSdrSettings *back,
                   enum AVColorTransferCharacteristic transfer, const int *color,
                   const int *other, int bits)
{
    VviFormat format = {
        .width = WIDTH, .height = HEIGHT, .pixels = AV_PIX_FMT_YUV444P10,
        .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG,
                   .primaries = there ? AVCOL_PRI_BT709 : AVCOL_PRI_BT2020, .transfer = transfer,
                   .matrix = there ? AVCOL_SPC_BT709 : AVCOL_SPC_BT2020_NCL },
    };
    VviFormat target = format;
    AVFrame *picture = av_frame_alloc();
    VviChain *chain = vvi_chain_new(receive, NULL);
    int ret;

    target.pixels = AV_PIX_FMT_YUV444P12;
    target.color = vvi_sdr_color(back, &format.color, target.pixels);
    written = back->gamut;
    picture->format = format.pixels;
    picture->width = WIDTH;
    picture->height = HEIGHT;
    picture->pts = 0;
    picture->duration = VVI_TICKS / 25;
    ret = av_frame_get_buffer(picture, 0);
    for (int i = 0; ret >= 0 && i < 3; i++)
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++)
                ((uint16_t *)(picture->data[i] + y * picture->linesize[i]))[x] =
                    (uint16_t)(x < WIDTH / 2 ? color : other)[i];
    if (ret >= 0 && there)
        ret = vvi_chain_add(chain, &vvi_hdr, there);
    if (ret >= 0 && (ret = vvi_chain_add(chain, &vvi_sdr, back)) >= 0 &&
        (ret = vvi_chain_set_target(chain, &target)) >= 0 &&
        (ret = vvi_chain_open(chain, &format, bits)) >= 0 &&
        (ret = vvi_chain_push(chain, picture)) >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    av_frame_free(&picture);
    return ret;
}

static int run(const VviHdrSettings *there, const VviSdrSettings *back,
               enum AVColorTransferCharacteristic transfer, const int *color, int bits)
{
    return run_two(there, back, transfer, color, color, bits);
}

/* In 12 bits, to 2 steps of 8 bits */
static int near(int y, int u, int v)
{
    if (abs(got[0] - y) <= 32 && abs(got[1] - u) <= 32 && abs(got[2] - v) <= 32)
        return 1;
    fprintf(stderr, "%d %d %d instead of %d %d %d\n", got[0], got[1], got[2], y, u, v);
    return 0;
}

/* As a fraction of white, BT.709 */
static double green_of(const int *color)
{
    return (color[0] - 256) / 3504.0 - 0.1873 * (color[1] - 2048) / 3584 -
           0.4681 * (color[2] - 2048) / 3584;
}

int main(void)
{
    static const int black[] = { 64, 512, 512 }, grey[] = { 449, 512, 512 };
    static const int middle[] = { 502, 512, 512 }, brightest[] = { 723, 512, 512 };
    static const int beyond[] = { 940, 512, 512 };
    /* half of the signal, then a red of BT.709 as pure as can be, at 3/4 of the signal */
    static const int half[] = { 502, 512, 512 }, red[] = { 204, 435, 848 };
    static const int full_red[] = { 250, 409, 960 };
    /* green and blue at 35 % of the signal: BT.709 has no such little green either */
    static const int less_red[] = { 492, 445, 803 };
    const VviSdrSettings usual = { 203, AVCOL_PRI_BT709, 0 };
    const VviSdrSettings in_p3 = { 203, AVCOL_PRI_SMPTE432, 0 };
    const VviHdrSettings faithful = { 203, AVCOL_PRI_UNSPECIFIED };
    const VviHdrSettings p3 = { 203, AVCOL_PRI_SMPTE432 };
    const VviHdrSettings widest = { 203, AVCOL_PRI_BT2020 };

    for (int bits = 32; bits <= 64; bits += 32) {
        CHECK(run(NULL, &usual, AVCOL_TRC_SMPTE2084, black, bits) == 0);
        CHECK(marked && near(256, 2048, 2048));
        /* 50 cd/m2 of 203 */
        CHECK(run(NULL, &usual, AVCOL_TRC_SMPTE2084, grey, bits) == 0 && near(2206, 2048, 2048));
        CHECK(run(NULL, &usual, AVCOL_TRC_ARIB_STD_B67, middle, bits) == 0);
        CHECK(near(2221, 2048, 2048));
        /* 1000 cd/m2 are white, and so is what a source should not have */
        CHECK(run(NULL, &usual, AVCOL_TRC_SMPTE2084, brightest, bits) == 0);
        CHECK(near(3760, 2048, 2048));
        CHECK(run(NULL, &usual, AVCOL_TRC_SMPTE2084, beyond, bits) == 0);
        CHECK(near(3760, 2048, 2048));
        /* there and back */
        CHECK(run(&faithful, &usual, AVCOL_TRC_BT709, half, bits) == 0);
        CHECK(near(502 * 4, 2048, 2048));
        CHECK(run(&faithful, &usual, AVCOL_TRC_BT709, red, bits) == 0);
        CHECK(near(204 * 4, 435 * 4, 848 * 4));
        /* the same numbers, said to be P3: what an SDR source becomes on its own */
        CHECK(run(&p3, &in_p3, AVCOL_TRC_BT709, red, bits) == 0 && marked);
        /* the red of P3 is a hair out of BT.2020, which puts a little blue in it */
        CHECK(near(827, 1822, 3385));
        /* a red that BT.709 does not have becomes the most it has */
        CHECK(run(&widest, &usual, AVCOL_TRC_BT709, full_red, bits) == 0);
        CHECK(near(1001, 1637, 3840));
        /* next to one a little less pure, it stays the most there is, and they stay different */
        pictures = 0;
        CHECK(run_two(&widest, &usual, AVCOL_TRC_BT709, full_red, less_red, bits) == 0);
        CHECK(pictures == 1 && near(1001, 1637, 3840) && green_of(right) > 0.02);
    }
    CHECK(run(NULL, &usual, AVCOL_TRC_BT709, half, 32) < 0);
    return 0;
}
