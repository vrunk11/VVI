/*
 * test_chain.c - steps that change, multiply and hold back pictures work together
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include <libavutil/error.h>
#include <libavutil/pixfmt.h>

#include "vvi/chain.h"
#include "check.h"

static int closed;

static int fill(AVFrame *picture, int width, int64_t pts)
{
    picture->format = AV_PIX_FMT_GRAY8;
    picture->width = width;
    picture->height = 16;
    picture->pts = pts;
    picture->duration = 2;
    return av_frame_get_buffer(picture, 0);
}

/* Changes the size: new pictures, same timestamps */
static int widen_open(void *state, const void *settings, const VviFormat *in, VviFormat *out)
{
    out->width = in->width * *(const int *)settings;
    *(VviFormat *)state = *out;
    return 0;
}

static int widen_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture *wide = vvi_picture_new(state, picture->info);

    vvi_picture_free(picture);
    return wide ? vvi_next(next, wide) : AVERROR(ENOMEM);
}

static void count_close(void *state)
{
    (void)state;
    closed++;
}

static const VviStepType widen = {
    "widen", sizeof(VviFormat), widen_open, widen_process, NULL, count_close
};

/* Doubles the rate, as a deinterlacer does */
static int twice_open(void *state, const void *settings, const VviFormat *in, VviFormat *out)
{
    (void)state;
    (void)settings;
    out->frame_rate.num = in->frame_rate.num * 2;
    return 0;
}

static int twice_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture *second = vvi_picture_copy(picture);
    int ret;

    (void)state;
    if (!second) {
        vvi_picture_free(picture);
        return AVERROR(ENOMEM);
    }
    second->info->pts++;
    ret = vvi_next(next, picture);
    if (ret < 0) {
        vvi_picture_free(second);
        return ret;
    }
    return vvi_next(next, second);
}

static const VviStepType twice = { "twice", 0, twice_open, twice_process, NULL, count_close };

/* Keeps a picture until the following one, as a temporal filter does */
static int late_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture **held = state;
    VviPicture *before = *held;

    *held = picture;
    return before ? vvi_next(next, before) : 0;
}

static int late_finish(void *state, VviNext *next)
{
    VviPicture **held = state;
    VviPicture *last = *held;

    *held = NULL;
    return last ? vvi_next(next, last) : 0;
}

static void late_close(void *state)
{
    vvi_picture_free(*(VviPicture **)state);
    closed++;
}

static const VviStepType late = {
    "late", sizeof(VviPicture *), NULL, late_process, late_finish, late_close
};

/* Goes as far beyond white as it is told for each picture, in values of 255 */
static int flash_open(void *state, const void *settings, const VviFormat *in, VviFormat *out)
{
    (void)in;
    *(const int **)state = settings;
    out->overflow = 1;
    return 0;
}

static int flash_process(void *state, VviPicture *picture, VviNext *next)
{
    const int beyond = (*(const int **)state)[picture->info->pts / 2];

    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            vvi_line32(picture, 0, y)[x] = x < 8 ? VVI_UNIT32 / 256 * 255 : 0;
    vvi_line32(picture, 0, 0)[0] += beyond * (VVI_UNIT32 / 256);
    return vvi_next(next, picture);
}

static const VviStepType flash = {
    "flash", sizeof(int *), flash_open, flash_process, NULL, NULL
};

#define FLASHES 500             /* 20 seconds */

typedef struct Whites {
    int pictures, ordered;
    int white[FLASHES], black[FLASHES];
} Whites;

static int see_white(void *context, const VviFormat *format, AVFrame *picture)
{
    Whites *seen = context;
    const uint16_t *line = (const uint16_t *)(picture->data[0] + picture->linesize[0]);

    if (format->pixels != AV_PIX_FMT_GRAY9 || picture->pts != 2 * seen->pictures)
        seen->ordered = 0;
    seen->white[seen->pictures] = line[0];
    seen->black[seen->pictures++] = line[15];
    return 0;
}

/* Announces nothing but sends another size */
static int liar_process(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    picture->planes[0].width = 8;
    return vvi_next(next, picture);
}

static const VviStepType liar = { "liar", 0, NULL, liar_process, NULL, NULL };

/* HDR in, SDR out: announces it, and forgets to describe its pictures */
static int dim_open(void *state, const void *settings, const VviFormat *in, VviFormat *out)
{
    (void)state;
    (void)settings;
    if (in->color.transfer != AVCOL_TRC_SMPTE2084)
        return AVERROR(EINVAL);
    out->color = (VviColor){ .range = AVCOL_RANGE_MPEG, .transfer = AVCOL_TRC_BT709 };
    return 0;
}

static int dim_process(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    if (picture->info->color_trc != AVCOL_TRC_SMPTE2084) {
        vvi_picture_free(picture);
        return AVERROR(EINVAL);
    }
    return vvi_next(next, picture);
}

static const VviStepType dim = { "dim", 0, dim_open, dim_process, NULL, NULL };

typedef struct Seen {
    int pictures;
    int ordered;
    VviFormat format;
    VviColor color;     /* written on the last picture */
} Seen;

static int see(void *context, const VviFormat *format, AVFrame *picture)
{
    Seen *seen = context;

    if (picture->pts != seen->pictures)
        seen->ordered = 0;
    seen->pictures++;
    seen->format = *format;
    seen->color = vvi_color_of(picture);
    return 0;
}

static int push(VviChain *chain, int64_t pts)
{
    AVFrame *picture = av_frame_alloc();
    int ret = picture ? fill(picture, 16, pts) : AVERROR(ENOMEM);

    if (ret >= 0 && !av_frame_new_side_data(picture, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
                                            sizeof(AVContentLightMetadata)))
        ret = AVERROR(ENOMEM);
    if (ret >= 0)
        ret = vvi_chain_push(chain, picture);
    av_frame_free(&picture);
    return ret;
}

int main(void)
{
    const VviFormat format = {
        .width = 16, .height = 16, .pixels = AV_PIX_FMT_GRAY8,
        .time_base = { 1, 50 }, .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG, .primaries = AVCOL_PRI_BT2020,
                   .transfer = AVCOL_TRC_SMPTE2084, .matrix = AVCOL_SPC_BT2020_NCL,
                   .has_light = 1, .light = { .MaxCLL = 1000 } },
    };
    const int factor = 2, other = 3;
    Seen seen = { .ordered = 1 };
    VviChain *chain;

    /* no step: the pictures go straight through */
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(push(chain, 0) == 0 && push(chain, 1) == 0);
    CHECK(vvi_chain_finish(chain) == 0);
    CHECK(seen.pictures == 2 && seen.ordered && seen.format.width == 16);
    vvi_chain_free(chain);

    /* pictures held by two steps come out at the end, in order; the same step
       is used twice, each with its own state */
    seen = (Seen){ .ordered = 1 };
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &late, NULL) == 0);
    CHECK(vvi_chain_add(chain, &widen, &factor) == 0);
    CHECK(vvi_chain_add(chain, &twice, NULL) == 0);
    CHECK(vvi_chain_add(chain, &late, NULL) == 0);
    CHECK(vvi_chain_add(chain, &widen, &other) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    for (int i = 0; i < 5; i++)
        CHECK(push(chain, 2 * i) == 0);
    CHECK(seen.pictures == 7);
    CHECK(vvi_chain_finish(chain) == 0);
    CHECK(seen.pictures == 10 && seen.ordered);
    CHECK(seen.format.width == 96 && seen.format.frame_rate.num == 50);
    /* `widen` makes blank pictures: the chain describes them again */
    CHECK(vvi_color_equal(&seen.color, &format.color));
    CHECK(seen.format.color.has_light && seen.format.color.light.MaxCLL == 1000);
    vvi_chain_free(chain);
    CHECK(closed == 5);

    /* a step that changes the colorimetry changes it for all that follows */
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &widen, &factor) == 0);
    CHECK(vvi_chain_add(chain, &dim, NULL) == 0);
    CHECK(vvi_chain_add(chain, &widen, &factor) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(push(chain, 0) == 0);
    CHECK(seen.color.transfer == AVCOL_TRC_BT709 && !seen.format.color.has_light &&
          !seen.color.has_light);
    vvi_chain_free(chain);

    /* one flash: white goes down evenly for 5 seconds and comes back likewise */
    {
        static int beyond[FLASHES];
        static Whites whites = { .ordered = 1 };
        VviFormat full = format;

        beyond[250] = 200;
        full.color.range = AVCOL_RANGE_JPEG;
        CHECK(chain = vvi_chain_new(see_white, &whites));
        CHECK(vvi_chain_add(chain, &flash, beyond) == 0);
        CHECK(vvi_chain_open(chain, &full, 0) == 0);
        vvi_chain_set_window(chain, 10);
        CHECK(vvi_chain_delay(chain) == 5);
        for (int i = 0; i < FLASHES; i++)
            CHECK(push(chain, 2 * i) == 0);
        CHECK(whites.pictures == FLASHES - 125);
        CHECK(vvi_chain_finish(chain) == 0);
        CHECK(whites.pictures == FLASHES && whites.ordered);
        /* 6 % of 511 */
        CHECK(whites.white[250] == 480 && whites.white[125] == 511 && whites.white[375] == 511);
        CHECK(whites.white[0] == 511 && whites.white[FLASHES - 1] == 511);
        for (int i = 1; i < FLASHES; i++) {
            const int change = whites.white[i] - whites.white[i - 1];

            CHECK(i <= 250 ? change == 0 || change == -1 : change == 0 || change == 1);
            CHECK(whites.black[i] == 0);
            CHECK(whites.white[250 - i / 2] == whites.white[250 + i / 2] || i / 2 >= 250);
        }
        vvi_chain_free(chain);
    }

    /* the window follows the size, through three points and beyond them */
    {
        static const double sizes[][3] = {
            { 1920, 1080, 10 }, { 3840, 2160, 8 }, { 7680, 4320, 6 }, { 15360, 8640, 4 },
            { 960, 540, 10 }, { 16, 16, 10 }, { 400000, 400000, 1 },
        };

        for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); i++) {
            VviFormat sized = format;

            sized.width = (int)sizes[i][0];
            sized.height = (int)sizes[i][1];
            CHECK(chain = vvi_chain_new(see, &seen));
            CHECK(vvi_chain_open(chain, &sized, 0) == 0);
            CHECK(fabs(vvi_chain_window(chain) - sizes[i][2]) < 1e-9);
            CHECK(vvi_chain_delay(chain) == 0);
            vvi_chain_free(chain);
        }
    }

    /* a step that does not send what it announced is stopped */
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &liar, NULL) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(push(chain, 0) == AVERROR_BUG);
    vvi_chain_free(chain);
    return 0;
}
