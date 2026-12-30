/*
 * test_chain.c - steps that change, multiply and hold back pictures work together
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/pixfmt.h>

#include "vvi/chain.h"
#include "check.h"

#define FIELD (VVI_TICKS / 50)

static int closed;

/* A picture that lasts two fields, from this one on */
static int fill(AVFrame *picture, int width, int64_t field)
{
    picture->format = AV_PIX_FMT_GRAY8;
    picture->width = width;
    picture->height = 16;
    picture->pts = field * FIELD;
    picture->duration = 2 * FIELD;
    return av_frame_get_buffer(picture, 0);
}

/* Changes the size: new pictures, same timestamps */
static int widen_open(void *state, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    (void)target;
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
    "widen", sizeof(VviFormat), widen_open, widen_process, NULL, count_close, 0
};

/* Doubles the rate, as a deinterlacer does */
static int twice_open(void *state, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    (void)target;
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
    vvi_picture_part(picture, 0, 2);
    vvi_picture_part(second, 1, 2);
    ret = vvi_next(next, picture);
    if (ret < 0) {
        vvi_picture_free(second);
        return ret;
    }
    return vvi_next(next, second);
}

static const VviStepType twice = { "twice", 0, twice_open, twice_process, NULL, count_close, 0 };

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
    "late", sizeof(VviPicture *), NULL, late_process, late_finish, late_close, 0
};

/* Goes as far beyond white as it is told for each picture, in values of 255 */
static int flash_open(void *state, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    (void)target;
    (void)in;
    *(const int **)state = settings;
    out->overflow = VVI_BEYOND;
    return 0;
}

static int flash_process(void *state, VviPicture *picture, VviNext *next)
{
    const int beyond = (*(const int **)state)[picture->info->pts / (2 * FIELD)];

    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            vvi_line32(picture, 0, y)[x] = x < 8 ? VVI_UNIT32 / 256 * 255 : 0;
    vvi_line32(picture, 0, 0)[0] += beyond * (VVI_UNIT32 / 256);
    return vvi_next(next, picture);
}

static const VviStepType flash = {
    "flash", sizeof(int *), flash_open, flash_process, NULL, NULL, 0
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

    if (format->pixels != AV_PIX_FMT_GRAY9 || picture->pts != 2 * seen->pictures * FIELD)
        seen->ordered = 0;
    seen->white[seen->pictures] = line[0];
    seen->black[seen->pictures++] = line[15];
    return 0;
}

/* Keeps one picture out of two, which lasts for both: the rate is no longer known */
static int merge_open(void *state, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    (void)target;
    (void)state;
    (void)settings;
    (void)in;
    out->variable_rate = 1;
    return 0;
}

static int merge_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture **held = state;
    VviPicture *kept = *held;

    if (!kept) {
        *held = picture;
        return 0;
    }
    vvi_picture_extend(kept, picture);
    vvi_picture_free(picture);
    *held = NULL;
    return vvi_next(next, kept);
}

static const VviStepType merge = {
    "merge", sizeof(VviPicture *), merge_open, merge_process, late_finish, late_close, 0
};

/* Sends every picture twice at the same time */
static int stutter_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture *copy = vvi_picture_copy(picture);
    int ret = vvi_next(next, picture);

    (void)state;
    if (ret < 0 || !copy) {
        vvi_picture_free(copy);
        return ret < 0 ? ret : AVERROR(ENOMEM);
    }
    return vvi_next(next, copy);
}

static const VviStepType stutter = { "stutter", 0, NULL, stutter_process, NULL, NULL, 0 };

/* Announces nothing but sends another size */
static int liar_process(void *state, VviPicture *picture, VviNext *next)
{
    (void)state;
    picture->planes[0].width = 8;
    return vvi_next(next, picture);
}

static const VviStepType liar = { "liar", 0, NULL, liar_process, NULL, NULL, 0 };

/* HDR in, SDR out: announces it, and forgets to describe its pictures */
static int dim_open(void *state, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    (void)target;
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

static const VviStepType dim = { "dim", 0, dim_open, dim_process, NULL, NULL, 0 };

typedef struct Seen {
    int pictures;
    int ordered;        /* one picture for each field */
    int64_t end;        /* where the last picture ends */
    int touching;       /* each picture starts where the last one ends */
    VviFormat format;
    VviColor color;     /* written on the last picture */
} Seen;

static int see(void *context, const VviFormat *format, AVFrame *picture)
{
    Seen *seen = context;

    if (picture->pts != (int64_t)seen->pictures * FIELD)
        seen->ordered = 0;
    if (picture->pts != seen->end)
        seen->touching = 0;
    seen->end = picture->pts + picture->duration;
    seen->pictures++;
    seen->format = *format;
    seen->color = vvi_color_of(picture);
    return 0;
}

static int push(VviChain *chain, int64_t field)
{
    AVFrame *picture = av_frame_alloc();
    int ret = picture ? fill(picture, 16, field) : AVERROR(ENOMEM);

    if (ret >= 0 && !av_frame_new_side_data(picture, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
                                            sizeof(AVContentLightMetadata)))
        ret = AVERROR(ENOMEM);
    if (ret >= 0)
        ret = vvi_chain_push(chain, picture);
    av_frame_free(&picture);
    return ret;
}

/* Makes 4:4:4 of 4:2:2 when it is told to: each chroma sample twice */
static int open_up(void *state, const void *settings, const VviFormat *in,
                   const VviFormat *target, VviFormat *out)
{
    (void)settings;
    if (vvi_differences(in, target) & VVI_LAYOUT)
        out->pixels = target->pixels;
    *(VviFormat *)state = *out;
    return 0;
}

static int open_up_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture *wide = vvi_picture_new(state, picture->info);

    for (int i = 0; wide && i < 3; i++)
        for (int y = 0; y < wide->planes[i].height; y++)
            for (int x = 0; x < wide->planes[i].width; x++)
                vvi_line32(wide, i, y)[x] =
                    vvi_line32(picture, i, y)[x * picture->planes[i].width /
                                              wide->planes[i].width];
    vvi_picture_free(picture);
    return wide ? vvi_next(next, wide) : AVERROR(ENOMEM);
}

static const VviStepType opener = {
    "opener", sizeof(VviFormat), open_up, open_up_process, NULL, count_close, 0
};

static int suits(const VviFormat *from, const VviFormat *target, unsigned missing)
{
    return missing == VVI_LAYOUT && from->pixels == AV_PIX_FMT_YUV422P &&
           target->pixels == AV_PIX_FMT_YUV444P;
}

static int see_chroma(void *context, const VviFormat *format, AVFrame *picture)
{
    int *seen = context;

    if (picture->format != (int)format->pixels)
        return AVERROR_BUG;
    seen[0] = picture->format;
    for (int x = 0; x < 3; x++)
        seen[1 + x] = picture->data[1][x];
    return 0;
}

/* Sends a 4:2:2 picture whose chroma goes up by 40 from a sample to the next through a
   chain that wants other pixels. seen: the pixels, and the first samples of chroma. */
static int run_target(const VviStepType *step, const VviConverter *converter,
                      enum AVPixelFormat pixels, AVRational rate, int *seen)
{
    const VviFormat format = {
        .width = 16, .height = 16, .pixels = AV_PIX_FMT_YUV422P, .frame_rate = { 25, 1 },
        .color = { .range = AVCOL_RANGE_MPEG, .matrix = AVCOL_SPC_BT709 },
    };
    VviFormat target = format;
    VviChain *chain = vvi_chain_new(see_chroma, seen);
    AVFrame *picture = av_frame_alloc();
    int ret;

    target.pixels = pixels;
    target.frame_rate = rate;
    picture->format = format.pixels;
    picture->width = picture->height = 16;
    picture->pts = 0;
    ret = av_frame_get_buffer(picture, 0);
    for (int i = 0; i < 3; i++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < (i ? 8 : 16); x++)
                picture->data[i][y * picture->linesize[i] + x] = i ? FFMIN(40 * x, 240) : 100;
    vvi_color_apply(&format.color, picture);
    if (ret >= 0 && step)
        ret = vvi_chain_add(chain, step, NULL);
    if (ret >= 0 && converter)
        ret = vvi_chain_add_converter(chain, converter);
    if (ret >= 0)
        ret = vvi_chain_set_target(chain, &target);
    if (ret >= 0)
        ret = vvi_chain_open(chain, &format, 0);
    if (ret >= 0)
        ret = vvi_chain_push(chain, picture);
    if (ret >= 0)
        ret = vvi_chain_finish(chain);
    av_frame_free(&picture);
    vvi_chain_free(chain);
    return ret;
}

/* A step converts, else a converter that suits, else the end of the chain */
static int check_target(void)
{
    const AVRational any = { 0, 1 }, film = { 24, 1 };
    const VviConverter converter = { &opener, NULL, suits };
    int seen[4];

    closed = 0;
    CHECK(run_target(&opener, &converter, AV_PIX_FMT_YUV444P, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV444P && seen[2] == 0 && seen[3] == 40 && closed == 1);
    CHECK(run_target(&late, &converter, AV_PIX_FMT_YUV444P, any, seen) == 0);
    CHECK(run_target(NULL, &converter, AV_PIX_FMT_YUV444P, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV444P && seen[2] == 0 && seen[3] == 40 && closed == 4);
/* the default conversion blends the samples it adds */
    CHECK(run_target(NULL, NULL, AV_PIX_FMT_YUV444P, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV444P && seen[2] > 5 && seen[2] < 35);
    /* not a case for the converter */
    CHECK(run_target(NULL, &converter, AV_PIX_FMT_YUV420P, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV420P && closed == 4);
    /* nothing to do, then more bits, which the chain gives by itself */
    CHECK(run_target(NULL, &converter, AV_PIX_FMT_YUV422P, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV422P && seen[2] == 40 && closed == 4);
    CHECK(run_target(NULL, NULL, AV_PIX_FMT_YUV422P10, any, seen) == 0);
    CHECK(seen[0] == AV_PIX_FMT_YUV422P10);
    /* nobody makes another rate */
    CHECK(run_target(NULL, NULL, AV_PIX_FMT_YUV422P, film, seen) < 0);
    return 0;
}

/* What the steps below saw: which field, one digit for each picture */
static char seen_fields[64];
static int delivered, delivered_woven, spread;

/* Spreads each line on the next one: it would mix two fields woven together */
static int blur_process(void *state, VviPicture *picture, VviNext *next)
{
    const VviFormat *format = state;
    char *seen = seen_fields + strlen(seen_fields);

    if (picture->info->flags & AV_FRAME_FLAG_INTERLACED ||
        picture->planes[0].height != format->height)
        return AVERROR_BUG;
    *seen = (char)('0' + format->field);
    for (int i = 0; i < picture->count; i++)
        for (int y = 0; y + 1 < picture->planes[i].height; y++)
            for (int x = 0; x < picture->planes[i].width; x++)
                vvi_line32(picture, i, y)[x] = vvi_line32(picture, i, y)[x] / 2 +
                                               vvi_line32(picture, i, y + 1)[x] / 2;
    return vvi_next(next, picture);
}

static int keep_format(void *state, const void *settings, const VviFormat *in,
                       const VviFormat *target, VviFormat *out)
{
    (void)settings;
    (void)target;
    (void)out;
    *(VviFormat *)state = *in;
    return 0;
}

static const VviStepType blur = {
    "blur", sizeof(VviFormat), keep_format, blur_process, NULL, count_close, 0
};

/* Holds one picture back, as a filter that looks at the next one does */
static int hold_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture **held = state, *before = *held;

    *held = picture;
    return before ? vvi_next(next, before) : 0;
}

static int hold_finish(void *state, VviNext *next)
{
    return hold_process(state, NULL, next);
}

static const VviStepType hold = {
    "hold", sizeof(VviPicture *), NULL, hold_process, hold_finish, count_close, 0
};

/* Loses the bottom fields */
static int lose_process(void *state, VviPicture *picture, VviNext *next)
{
    if (((const VviFormat *)state)->field != VVI_BOTTOM)
        return vvi_next(next, picture);
    vvi_picture_free(picture);
    return 0;
}

static const VviStepType lose = {
    "lose", sizeof(VviFormat), keep_format, lose_process, NULL, NULL, 0
};

/* Gets the fields woven, and sends pictures that are not interlaced any more */
static int bob_open(void *state, const void *settings, const VviFormat *in,
                    const VviFormat *target, VviFormat *out)
{
    out->field_order = AV_FIELD_PROGRESSIVE;
    return keep_format(state, settings, in, target, out);
}

static int bob_process(void *state, VviPicture *picture, VviNext *next)
{
    VviPicture *second;
    int ret;

    (void)state;
    if (!(picture->info->flags & AV_FRAME_FLAG_INTERLACED) || picture->planes[0].height != 18)
        return AVERROR_BUG;
    picture->info->flags &= ~AV_FRAME_FLAG_INTERLACED;
    if (!(second = vvi_picture_copy(picture)))
        return AVERROR(ENOMEM);
    vvi_picture_part(picture, 0, 2);
    vvi_picture_part(second, 1, 2);
    ret = vvi_next(next, picture);
    if (ret >= 0)
        return vvi_next(next, second);
    vvi_picture_free(second);
    return ret;
}

static const VviStepType bob = {
    "bob", sizeof(VviFormat), bob_open, bob_process, NULL, NULL, 1
};

/* Even lines are at 60 and odd ones at 200, when nothing mixed them */
static int see_fields(void *context, const VviFormat *format, AVFrame *picture)
{
    int64_t *last = context;

    if (picture->height != 18 || format->height != 18 || picture->pts <= *last)
        return AVERROR_BUG;
    *last = picture->pts;
    delivered++;
    delivered_woven += !!(picture->flags & AV_FRAME_FLAG_INTERLACED);
    for (int i = 0; i < 3; i++)
        for (int y = 0; y < (i ? 9 : 18); y++)
            spread += picture->data[i][y * picture->linesize[i] + 3] != (y % 2 ? 200 : 60);
    return 0;
}

/* pictures: i for an interlaced one, p for another */
static int run_fields(const char *pictures, const VviStepType *a, const VviStepType *b,
                      const VviStepType *c)
{
    const VviStepType *const steps[] = { a, b, c };
    const VviFormat format = {
        .width = 16, .height = 18, .pixels = AV_PIX_FMT_YUV420P, .frame_rate = { 25, 1 },
        .field_order = AV_FIELD_TT,
    };
    int64_t last = -1;
    VviChain *chain = vvi_chain_new(see_fields, &last);
    int ret = 0;

    memset(seen_fields, 0, sizeof(seen_fields));
    delivered = delivered_woven = spread = 0;
    for (int i = 0; ret >= 0 && i < 3; i++)
        ret = steps[i] ? vvi_chain_add(chain, steps[i], NULL) : 0;
    if (ret >= 0)
        ret = vvi_chain_open(chain, &format, 0);
    for (int n = 0; ret >= 0 && pictures[n]; n++) {
        AVFrame *picture = av_frame_alloc();

        picture->format = format.pixels;
        picture->width = 16;
        picture->height = 18;
        picture->pts = n * 2 * FIELD;
        picture->duration = 2 * FIELD;
        if (pictures[n] == 'i')
            picture->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
        ret = av_frame_get_buffer(picture, 0);
        for (int i = 0; ret >= 0 && i < 3; i++)
            for (int y = 0; y < (i ? 9 : 18); y++)
                memset(picture->data[i] + y * picture->linesize[i], y % 2 ? 200 : 60, i ? 8 : 16);
        if (ret >= 0)
            ret = vvi_chain_push(chain, picture);
        av_frame_free(&picture);
    }
    if (ret >= 0)
        ret = vvi_chain_finish(chain);
    vvi_chain_free(chain);
    return ret;
}

/* Steps get the fields apart until a deinterlacer, and the output gets them woven */
static int check_fields(void)
{
    CHECK(run_fields("iii", &blur, &blur, NULL) == 0);
    CHECK(!strcmp(seen_fields, "112211221122") && !spread);
    CHECK(delivered == 3 && delivered_woven == 3);
    /* pictures that are not interlaced stay whole */
    CHECK(run_fields("pp", &blur, NULL, NULL) == 0);
    CHECK(!strcmp(seen_fields, "00") && spread && !delivered_woven);
    /* apart before the deinterlacer, whole after it */
    CHECK(run_fields("ii", &blur, &bob, &blur) == 0);
    CHECK(!strcmp(seen_fields, "12001200") && delivered == 4 && !delivered_woven);
    /* what a step holds leaves in order when the source goes from one kind to the other */
    closed = 0;
    CHECK(run_fields("iippipii", &hold, &hold, NULL) == 0);
    CHECK(delivered == 8 && delivered_woven == 5 && !spread && closed > 2);
    CHECK(run_fields("i", &lose, NULL, NULL) < 0);
    return 0;
}

int main(void)
{
    const VviFormat format = {
        .width = 16, .height = 16, .pixels = AV_PIX_FMT_GRAY8,
        .frame_rate = { 25, 1 },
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

    /* halves of a picture and pictures that last longer leave no hole */
    seen = (Seen){ .touching = 1 };
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &twice, NULL) == 0);
    CHECK(vvi_chain_add(chain, &twice, NULL) == 0);
    CHECK(vvi_chain_add(chain, &merge, NULL) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(vvi_chain_format(chain)->frame_rate.num == 100 &&
          vvi_chain_format(chain)->variable_rate);
    for (int i = 0; i < 5; i++)
        CHECK(push(chain, 2 * i) == 0);
    CHECK(vvi_chain_finish(chain) == 0);
    CHECK(seen.pictures == 10 && seen.touching && seen.end == 10 * FIELD);
    vvi_chain_free(chain);

    /* two pictures at the same time: the step is named and stopped */
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &stutter, NULL) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(push(chain, 0) == AVERROR_BUG);
    vvi_chain_free(chain);

    /* a step that does not send what it announced is stopped */
    CHECK(chain = vvi_chain_new(see, &seen));
    CHECK(vvi_chain_add(chain, &liar, NULL) == 0);
    CHECK(vvi_chain_open(chain, &format, 0) == 0);
    CHECK(push(chain, 0) == AVERROR_BUG);
    vvi_chain_free(chain);
    CHECK(check_target() == 0);
    CHECK(check_fields() == 0);
    return 0;
}
