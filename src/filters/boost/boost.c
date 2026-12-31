/*
 * boost.c - pictures in BT.2020, more saturated, in a colour profile of our own
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/csp.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>

#include "../../core/light.h"
#include "boost.h"

/* The only place that says how saturated the colours get, to be adjusted by eye: how far each
   profile goes, 0 to 1. The number of a profile is its place. */
static const VviBoostProfile profiles[] = {
    { "none",   0 },
    { "low",    0.15 },
    { "medium", 0.35 },
    { "high",   0.80 },
};

/* How much colours are held back, 0 is not: the more, the stronger the profile is and the more
   saturated they are already. It keeps skin from turning red, and what is vivid from getting too
   much. */
#define HOLD 4.0f

typedef struct State {
    VviLight *light;
    float mix[3][3];        /* from the pushed colours to BT.2020 */
    float own[3][3];        /* the same from those of the source, as they are */
    float hold;             /* for the purest colours */
    VviTable shown;         /* from a signal to light */
    VviTable signal;        /* and back */
} State;

const VviBoostProfile *vvi_boost_profile(const char *name)
{
    for (size_t i = 0; i < sizeof(profiles) / sizeof(*profiles); i++)
        if (!strcmp(profiles[i].name, name) || (name[0] == '0' + (int)i && !name[1]))
            return &profiles[i];
    return NULL;
}

VviColor vvi_boost_color(const VviColor *source, enum AVPixelFormat pixels)
{
    const AVColorPrimariesDesc *widest = av_csp_primaries_desc_from_id(AVCOL_PRI_BT2020);
    const AVCIExy points[3] = { widest->prim.r, widest->prim.g, widest->prim.b };
    VviColor color = *source;

    color.primaries = AVCOL_PRI_BT2020;
    color.matrix = av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB ?
                   AVCOL_SPC_RGB : AVCOL_SPC_BT2020_NCL;
    if (color.transfer == AVCOL_TRC_UNSPECIFIED)
        color.transfer = AVCOL_TRC_BT709;
    /* the colours are beyond those of the screen that the source was made on */
    for (int i = 0; color.has_mastering && color.mastering.has_primaries && i < 3; i++) {
        color.mastering.display_primaries[i][0] = points[i].x;
        color.mastering.display_primaries[i][1] = points[i].y;
    }
    return color;
}

/* From a signal to light, by the transfer of the source: any unit does, it comes back by the same
   way. PQ has nothing beyond 1. */
static double show(const void *transfer, double signal)
{
    switch (*(const enum AVColorTransferCharacteristic *)transfer) {
    case AVCOL_TRC_SMPTE2084:
        return vvi_from_pq(FFMIN(signal, 1));
    case AVCOL_TRC_ARIB_STD_B67:
        return vvi_from_hlg(signal);
    default:
        return pow(signal, VVI_SCREEN_GAMMA);
    }
}

static double encode(const void *transfer, double light)
{
    switch (*(const enum AVColorTransferCharacteristic *)transfer) {
    case AVCOL_TRC_SMPTE2084:
        return vvi_to_pq(light);
    case AVCOL_TRC_ARIB_STD_B67:
        return vvi_to_hlg(light);
    default:
        return pow(light, 1 / VVI_SCREEN_GAMMA);
    }
}

static AVCIExy push(AVCIExy from, AVCIExy to, double part)
{
    const double x = av_q2d(from.x), y = av_q2d(from.y);

    return (AVCIExy){ av_d2q(x + (av_q2d(to.x) - x) * part, 1000000),
                      av_d2q(y + (av_q2d(to.y) - y) * part, 1000000) };
}

static int open_boost(void *opaque, const void *settings, const VviFormat *in,
                      const VviFormat *target, VviFormat *out)
{
    State *state = opaque;
    const VviBoostProfile *profile = settings;
    const AVPrimaryCoefficients *own =
        &av_csp_primaries_desc_from_id(vvi_light_primaries(in))->prim;
    const AVPrimaryCoefficients *widest = &av_csp_primaries_desc_from_id(AVCOL_PRI_BT2020)->prim;
    const AVPrimaryCoefficients pushed = {
        .r = push(own->r, widest->r, profile->strength),
        .g = push(own->g, widest->g, profile->strength),
        .b = push(own->b, widest->b, profile->strength),
    };
    int ret;

    out->pixels = vvi_light_pixels(in->pixels);
    if (out->pixels == AV_PIX_FMT_NONE)
        return AVERROR(ENOSYS);
    out->color = vvi_boost_color(&in->color, in->pixels);
    out->color.chroma_location = target->color.chroma_location;
    vvi_light_mix(state->mix, &pushed, AVCOL_PRI_BT2020);
    vvi_light_mix(state->own, own, AVCOL_PRI_BT2020);
    state->hold = HOLD * (float)profile->strength;
    /* PQ is steep: more places */
    if ((ret = vvi_table_fill(&state->shown, -16, 2, 10, show, &in->color.transfer)) < 0 ||
        (ret = vvi_table_fill(&state->signal, -30, 5, 7, encode, &in->color.transfer)) < 0)
        return ret;
    return vvi_light_new(&state->light, in, out);
}

/* Below black the curve goes on the other way: nothing is clipped here */
static float curve(const VviTable *table, float value)
{
    return value < 0 ? -vvi_table_at(table, -value) : vvi_table_at(table, value);
}

/* How much of the push a colour gets: all of it next to grey, a good part in skin, and the least in
   pure colours. It has no threshold, so that a gradient stays one, and it is the same in the light
   and in the shade. */
static float pushed_by(float hold, float red, float green, float blue)
{
    const float most = FFMAX3(red, green, blue), least = FFMIN3(red, green, blue);
    float pure;

    if (most <= 0)
        return 1;
    pure = 1 - FFMAX(least, 0) / most;
    pure *= pure;
    return 1 / (1 + hold * pure * pure);
}

static void work(const void *opaque, float *const *lines, int count, int width)
{
    const State *state = opaque;
    const float (*mix)[3] = state->mix, (*own)[3] = state->own;

    /* grey is the same in all primaries */
    if (count != 3)
        return;
    for (int x = 0; x < width; x++) {
        const float red = curve(&state->shown, lines[0][x]);
        const float green = curve(&state->shown, lines[1][x]);
        const float blue = curve(&state->shown, lines[2][x]);
        const float by = pushed_by(state->hold, red, green, blue);

        for (int i = 0; i < 3; i++) {
            const float pushed = mix[i][0] * red + mix[i][1] * green + mix[i][2] * blue;
            const float kept = own[i][0] * red + own[i][1] * green + own[i][2] * blue;

            lines[i][x] = curve(&state->signal, kept + by * (pushed - kept));
        }
    }
}

static int process_boost(void *opaque, VviPicture *picture, VviNext *next)
{
    State *state = opaque;

    return vvi_light_process(state->light, picture, work, state, next);
}

static void close_boost(void *opaque)
{
    State *state = opaque;

    vvi_light_free(state->light);
    vvi_table_free(&state->shown);
    vvi_table_free(&state->signal);
}

const VviStepType vvi_boost = {
    "boost", sizeof(State), open_boost, process_boost, NULL, close_boost, 0
};
