/*
 * hdr.c - SDR pictures in HDR10, that look as they do on an SDR television
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdio.h>

#include <libavutil/common.h>
#include <libavutil/csp.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>

#include "../../core/light.h"
#include "hdr.h"

/* In limited range, 255 is beyond the white of 235 */
#define BEYOND_WHITE ((255.0 - 16) / 219)

/* What HDR10 says of the screen the picture was made for */
#define USUAL_PEAK 1000
#define DARKEST_10000 1     /* 1/10000 cd/m2 */

typedef struct State {
    VviLight *light;
    float mix[3][3];        /* from the colours of the source to BT.2020 */
    VviTable shown;         /* from a signal to light, as a fraction of VVI_PQ_PEAK */
    VviTable signal;        /* and from light to PQ */
} State;

VviColor vvi_hdr_color(const VviHdrSettings *settings, const VviColor *source,
                       enum AVPixelFormat pixels)
{
    const int rgb = !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB);
    const enum AVColorPrimaries p3 = AVCOL_PRI_SMPTE432;
    const enum AVColorPrimaries shown = vvi_wider_primaries(settings->gamut, source->primaries);
    const enum AVColorPrimaries wide = vvi_wider_primaries(p3, shown) == p3 ? p3 :
                                                                              AVCOL_PRI_BT2020;
    const AVColorPrimariesDesc *screen = av_csp_primaries_desc_from_id(wide);
    const AVCIExy points[3] = { screen->prim.r, screen->prim.g, screen->prim.b };
    const int most = (int)ceil(settings->white * pow(BEYOND_WHITE, VVI_SCREEN_GAMMA));
    VviColor color = {
        .range = rgb ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG,
        .primaries = AVCOL_PRI_BT2020,
        .transfer = AVCOL_TRC_SMPTE2084,
        .matrix = rgb ? AVCOL_SPC_RGB : AVCOL_SPC_BT2020_NCL,
        .chroma_location = source->chroma_location,
        .has_mastering = 1,
        .has_light = 1,
        /* the average, 0, is not known */
        .light = { .MaxCLL = (unsigned)most },
        .mastering = {
            .has_primaries = 1,
            .has_luminance = 1,
            .min_luminance = { DARKEST_10000, 10000 },
            .max_luminance = { FFMAX(most, USUAL_PEAK), 1 },
        },
    };

    for (int i = 0; i < 3; i++) {
        color.mastering.display_primaries[i][0] = points[i].x;
        color.mastering.display_primaries[i][1] = points[i].y;
    }
    color.mastering.white_point[0] = screen->wp.x;
    color.mastering.white_point[1] = screen->wp.y;
    return color;
}

/* What a screen shows of a signal. Beyond what the range can hold it is clipped, as on a
   screen: only a colour that the source could not have goes there. */
static double show(const void *white, double signal)
{
    return pow(FFMIN(signal, BEYOND_WHITE), VVI_SCREEN_GAMMA) * *(const double *)white /
           VVI_PQ_PEAK;
}

static double encode(const void *unused, double light)
{
    (void)unused;
    return vvi_to_pq(light);
}

static int open_hdr(void *opaque, const void *opaque_settings, const VviFormat *in,
                    const VviFormat *target, VviFormat *out)
{
    State *state = opaque;
    const VviHdrSettings *settings = opaque_settings;
    enum AVColorPrimaries shown;
    int ret;

    if (in->color.transfer == AVCOL_TRC_SMPTE2084 || in->color.transfer == AVCOL_TRC_ARIB_STD_B67) {
        fputs("vvi: the source is in HDR already, -hdr is for SDR\n", stderr);
        return AVERROR(EINVAL);
    }
    if (settings->white <= 0)
        return AVERROR(EINVAL);
    out->color = vvi_hdr_color(settings, &in->color, in->pixels);
    out->color.chroma_location = target->color.chroma_location;
    out->pixels = vvi_light_pixels(in->pixels);
    /* what was brighter than white has its own light now */
    out->overflow = VVI_INSIDE;
    if (out->pixels == AV_PIX_FMT_NONE)
        return AVERROR(ENOSYS);
    shown = vvi_wider_primaries(vvi_light_primaries(in), settings->gamut);
    vvi_light_mix(state->mix, &av_csp_primaries_desc_from_id(shown)->prim, AVCOL_PRI_BT2020);
    if ((ret = vvi_table_fill(&state->shown, -16, 1, 7, show, &settings->white)) < 0 ||
        (ret = vvi_table_fill(&state->signal, -30, 1, 7, encode, NULL)) < 0)
        return ret;
    return vvi_light_new(&state->light, in, out);
}

static void work(const void *opaque, float *const *lines, int count, int width)
{
    const State *state = opaque;
    const float (*mix)[3] = state->mix;

    for (int i = 0; i < count; i++)
        for (int x = 0; x < width; x++)
            lines[i][x] = vvi_table_at(&state->shown, lines[i][x]);
    for (int x = 0; count == 3 && x < width; x++) {
        const float red = lines[0][x], green = lines[1][x], blue = lines[2][x];

        for (int i = 0; i < 3; i++)
            lines[i][x] = mix[i][0] * red + mix[i][1] * green + mix[i][2] * blue;
    }
    for (int i = 0; i < count; i++)
        for (int x = 0; x < width; x++)
            lines[i][x] = vvi_table_at(&state->signal, lines[i][x]);
}

static int process_hdr(void *opaque, VviPicture *picture, VviNext *next)
{
    State *state = opaque;

    return vvi_light_process(state->light, picture, work, state, next);
}

static void close_hdr(void *opaque)
{
    State *state = opaque;

    vvi_light_free(state->light);
    vvi_table_free(&state->shown);
    vvi_table_free(&state->signal);
}

const VviStepType vvi_hdr = {
    "hdr", sizeof(State), open_hdr, process_hdr, NULL, close_hdr, 0
};
