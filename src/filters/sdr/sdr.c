/*
 * sdr.c - HDR pictures in SDR, as saturated as what is made in SDR
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdio.h>

#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "../../core/light.h"
#include "../../core/parallel.h"
#include "../../core/window.h"
#include "sdr.h"

/* The brightest light of a source that does not say it, and the one HLG is defined with */
#define USUAL_PEAK 1000.0

/* ITU-R BT.2100, HLG: from the light of the scene to that of a screen of USUAL_PEAK, by its
   brightness raised to this */
#define HLG_GAMMA 1.2

/* How far a channel is from the brightest one, as a fraction of it, in the signal: 0 is grey,
   and more than 1 is what the output cannot have. Up to EDGE nothing is pressed. */
#define EDGE 0.6f
#define FURTHEST 1.8f       /* what BT.2020 has, in BT.709 */
#define PLACES 256          /* from 1 to FURTHEST */
/* Light below 0, as a fraction of the brightest channel, that rounding makes in 10 bits when a
   colour is at the edge of the output: it is clipped, and asks for nothing */
#define ROUNDING 0.01f
/* What is too dark to show its colour, and as few pixels as noise makes, do not count */
#define DARK 0.1f
#define FEW 10000           /* one in that many */

/* Seconds. Shorter than for overshoots: the change is small. */
#define LONGEST_WINDOW 2.0

/* How many pixels are how far beyond, for each channel */
typedef struct Beyond {
    int64_t of[3][PLACES + 1];
    int64_t seen;
} Beyond;

typedef struct State {
    VviLight *light;
    VviFormat in;
    double half;            /* of the window, in seconds */
    VviWindow *window;
    double time;            /* of the last picture */
    float room[3];          /* for the picture at work: how each channel is pressed, 0 is not */
    Beyond beyond[VVI_MOST_THREADS];
    float *lines[VVI_MOST_THREADS][3];
    VviTable unsignal;      /* the opposite of signal */
    int hlg;
    float mix[3][3];        /* from the colours of the source to those of the output */
    VviTable shown;         /* from a signal to light: 1 is VVI_PQ_PEAK, or USUAL_PEAK in HLG */
    VviTable bright;        /* HLG: what multiplies the light of the scene */
    VviTable press;         /* what multiplies a colour, by its brightest channel */
    VviTable signal;        /* from light, where 1 is white, to the signal */
} State;

/* Highlights */
typedef struct Range {
    double unit;            /* light of 1 in what the table is given */
    double peak, white;
} Range;

VviColor vvi_sdr_color(const VviSdrSettings *settings, const VviColor *source,
                       enum AVPixelFormat pixels)
{
    const int rgb = !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB);
    const enum AVColorSpace matrix = settings->gamut == AVCOL_PRI_BT2020 ? AVCOL_SPC_BT2020_NCL :
                                                                           AVCOL_SPC_BT709;

    return (VviColor){
        .range = rgb || source->range == AVCOL_RANGE_JPEG ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG,
        /* what the source does not say is not made up */
        .primaries = source->primaries == AVCOL_PRI_UNSPECIFIED ? source->primaries :
                                                                  settings->gamut,
        .transfer = AVCOL_TRC_BT709,
        .matrix = rgb ? AVCOL_SPC_RGB : matrix,
        .chroma_location = source->chroma_location,
    };
}

static double show_pq(const void *unused, double signal)
{
    (void)unused;
    return vvi_from_pq(FFMIN(signal, 1));
}

static double show_hlg(const void *unused, double signal)
{
    (void)unused;
    return vvi_from_hlg(FFMIN(signal, 1));
}

static double brighten(const void *unused, double luminance)
{
    (void)unused;
    return pow(luminance, HLG_GAMMA - 1);
}

/* The curve of ITU-R BT.2390, in PQ: nothing changes up to its knee, and the peak of the
   source becomes white. What multiplies the light, from the unit of the source to white. */
static double press(const void *context, double value)
{
    const Range *range = context;
    const double light = FFMIN(value * range->unit, range->peak);
    const double whole = vvi_to_pq(range->peak / VVI_PQ_PEAK);
    const double most = vvi_to_pq(range->white / VVI_PQ_PEAK) / whole;
    const double knee = FFMAX(1.5 * most - 0.5, 0);
    const double place = vvi_to_pq(light / VVI_PQ_PEAK) / whole;
    double made = light;

    if (range->peak > range->white && place > knee) {
        const double t = (place - knee) / (1 - knee), t2 = t * t, t3 = t2 * t;

        made = vvi_from_pq(((2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * (1 - knee) +
                            (3 * t2 - 2 * t3) * most) * whole) * VVI_PQ_PEAK;
    }
    return made / range->white / value;
}

static double encode(const void *unused, double light)
{
    (void)unused;
    return pow(FFMIN(light, 1), 1 / VVI_SCREEN_GAMMA);
}

static double decode(const void *unused, double signal)
{
    (void)unused;
    return pow(signal, VVI_SCREEN_GAMMA);
}

/* The brightest light of the source, in cd/m2 */
static double peak_of(const VviColor *color)
{
    double peak = USUAL_PEAK;

    if (color->transfer == AVCOL_TRC_ARIB_STD_B67)
        return peak;
    if (color->has_light && color->light.MaxCLL)
        peak = color->light.MaxCLL;
    else if (color->has_mastering && color->mastering.has_luminance &&
             color->mastering.max_luminance.num > 0)
        peak = av_q2d(color->mastering.max_luminance);
    return av_clipd(peak, 1, VVI_PQ_PEAK);
}

static int open_sdr(void *opaque, const void *opaque_settings, const VviFormat *in,
                    const VviFormat *target, VviFormat *out)
{
    State *state = opaque;
    const VviSdrSettings *settings = opaque_settings;
    Range range = { .peak = peak_of(&in->color), .white = settings->white };
    int ret;

    state->hlg = in->color.transfer == AVCOL_TRC_ARIB_STD_B67;
    if (!state->hlg && in->color.transfer != AVCOL_TRC_SMPTE2084) {
        fputs("vvi: the source does not say that it is in HDR, -sdr is for PQ and HLG\n", stderr);
        return AVERROR(EINVAL);
    }
    if (settings->white <= 0)
        return AVERROR(EINVAL);
    range.unit = state->hlg ? USUAL_PEAK : VVI_PQ_PEAK;
    out->color = vvi_sdr_color(settings, &in->color, in->pixels);
    out->color.chroma_location = target->color.chroma_location;
    out->pixels = vvi_light_pixels(in->pixels);
    out->overflow = VVI_INSIDE;
    if (out->pixels == AV_PIX_FMT_NONE)
        return AVERROR(ENOSYS);
    vvi_light_mix(state->mix, &av_csp_primaries_desc_from_id(vvi_light_primaries(in))->prim,
                  settings->gamut);
    /* PQ is steep: more places */
    if ((ret = vvi_table_fill(&state->shown, -8, 1, 10, state->hlg ? show_hlg : show_pq,
                              NULL)) < 0 ||
        (state->hlg && (ret = vvi_table_fill(&state->bright, -24, 1, 7, brighten, NULL)) < 0) ||
        (ret = vvi_table_fill(&state->press, -24, 1, 7, press, &range)) < 0 ||
        (ret = vvi_table_fill(&state->signal, -24, 1, 7, encode, NULL)) < 0 ||
        (ret = vvi_table_fill(&state->unsignal, -10, 1, 7, decode, NULL)) < 0 ||
        (ret = vvi_light_new(&state->light, in, out)) < 0)
        return ret;
    state->in = *in;
    if (av_pix_fmt_desc_get(in->pixels)->nb_components < 3)
        return 0;           /* grey fits */
    state->half = (settings->window > 0 ? FFMIN(settings->window, LONGEST_WINDOW) :
                                          LONGEST_WINDOW) / 2;
    out->delay += state->half;
    for (int i = 0; i < VVI_MOST_THREADS * 3; i++)
        if (!(state->lines[i / 3][i % 3] = av_malloc_array(in->width, sizeof(float))))
            return AVERROR(ENOMEM);
    return (state->window = vvi_window_new(2 * state->half)) ? 0 : AVERROR(ENOMEM);
}

/* HLG: the brightness of the scene decides for the three channels at once */
static void show_scene(const State *state, float *const *lines, int count, int width)
{
    for (int x = 0; x < width; x++) {
        /* ITU-R BT.2020 */
        const float luminance = count == 1 ? lines[0][x] :
            0.2627f * lines[0][x] + 0.6780f * lines[1][x] + 0.0593f * lines[2][x];
        const float by = vvi_table_at(&state->bright, luminance);

        for (int i = 0; i < count; i++)
            lines[i][x] *= by;
    }
}

/* The three channels are multiplied by the same number: a highlight keeps its colour */
static void press_line(const State *state, float *const *lines, int count, int width)
{
    for (int x = 0; x < width; x++) {
        const float most = count == 1 ? lines[0][x] :
                           FFMAX3(lines[0][x], lines[1][x], lines[2][x]);
        /* dark enough for nothing to be pressed, and for the table to stop */
        const float by = most < state->press.start ? state->press.values[0] :
                                                     vvi_table_at(&state->press, most);

        for (int i = 0; i < count; i++)
            lines[i][x] *= by;
    }
}

/* From the signal of the source to light in the colours of the output, below 0 for those it
   does not have */
static void to_output(const State *state, float *const *lines, int count, int width)
{
    const float (*mix)[3] = state->mix;

    for (int i = 0; i < count; i++)
        for (int x = 0; x < width; x++)
            lines[i][x] = vvi_table_at(&state->shown, lines[i][x]);
    if (state->hlg)
        show_scene(state, lines, count, width);
    for (int x = 0; count == 3 && x < width; x++) {
        const float red = lines[0][x], green = lines[1][x], blue = lines[2][x];

        for (int i = 0; i < 3; i++)
            lines[i][x] = mix[i][0] * red + mix[i][1] * green + mix[i][2] * blue;
    }
}

/* What is below 0 comes back above it, and what was just above makes room */
static void press_colors(const State *state, float *const *lines, int width)
{
    /* EDGE as light: nothing closer to grey changes */
    const float least = vvi_table_at(&state->unsignal, 1 - EDGE);

    for (int i = 0; i < 3; i++) {
        if (state->room[i] <= 0)
            continue;
        for (int x = 0; x < width; x++) {
            const float value = lines[i][x];
            const float most = FFMAX3(lines[0][x], lines[1][x], lines[2][x]);
            float part, over;

            if (most <= 0 || value >= least * most)
                continue;
            part = value / most;
            part = part < 0 ? -vvi_table_at(&state->signal, -part) :
                              vvi_table_at(&state->signal, part);
            over = 1 - part - EDGE;
            part = 1 - EDGE - over / (1 + over * state->room[i]);
            /* the brightest channel is never one of these: `most` holds for the others */
            lines[i][x] = part > 0 ? most * vvi_table_at(&state->unsignal, part) : 0;
        }
    }
}

static void work(const void *opaque, float *const *lines, int count, int width)
{
    const State *state = opaque;

    to_output(state, lines, count, width);
    if (count == 3)
        press_colors(state, lines, width);
    for (int i = 0; i < count; i++)
        for (int x = 0; x < width; x++)
            lines[i][x] = FFMAX(lines[i][x], 0);
    press_line(state, lines, count, width);
    for (int i = 0; i < count; i++)
        for (int x = 0; x < width; x++)
            lines[i][x] = vvi_table_at(&state->signal, lines[i][x]);
}

static void look(void *opaque, int part, const float *const *from, int count, int width)
{
    State *state = opaque;
    Beyond *beyond = &state->beyond[part];
    float *const *lines = state->lines[part];
    const float dark = vvi_table_at(&state->unsignal, DARK);

    for (int i = 0; i < count; i++)
        memcpy(lines[i], from[i], width * sizeof(*lines[i]));
    to_output(state, lines, count, width);
    beyond->seen += width;
    for (int x = 0; x < width; x++) {
        const float most = FFMAX3(lines[0][x], lines[1][x], lines[2][x]);

        if (FFMIN3(lines[0][x], lines[1][x], lines[2][x]) >= -ROUNDING * most || most <= 0 ||
            most * vvi_table_at(&state->press, most) < dark)
            continue;
        for (int i = 0; i < 3; i++)
            if (lines[i][x] < -ROUNDING * most) {
                const float over = vvi_table_at(&state->signal, -lines[i][x] / most - ROUNDING);

                beyond->of[i][FFMIN((int)(over / (FURTHEST - 1) * PLACES), PLACES)]++;
            }
    }
}

/* How much is pressed to bring colours this far to the edge, before it is made a strength */
static double pressed(double furthest)
{
    return 1 - (1 - (double)EDGE) / (furthest - (double)EDGE);
}

/* The room that brings the furthest colours of this picture to the edge of the output */
static VviStrength room_needed(State *state, const VviPicture *picture)
{
    VviStrength needed = { { 0 } };
    int64_t seen = 0;

    memset(state->beyond, 0, sizeof(state->beyond));
    vvi_light_look(state->light, picture, look, state);
    for (int part = 0; part < VVI_MOST_THREADS; part++)
        seen += state->beyond[part].seen;
    for (int i = 0; i < 3; i++) {
        int64_t count = 0;

        for (int place = PLACES; place >= 0; place--) {
            for (int part = 0; part < VVI_MOST_THREADS; part++)
                count += state->beyond[part].of[i][place];
            if (count > seen / FEW) {
                const double furthest = 1 + (place + 1) * (FURTHEST - 1.0) / PLACES;

                /* the more it is, the more is pressed */
                needed.of[i] = FFMIN(pressed(furthest) / pressed(FURTHEST), 1);
                break;
            }
        }
    }
    return needed;
}

/* Half of the window is many pictures. Those of a source of 16 bits or less, that no step
   changed, take half of the memory without losing anything. */
static int is_packed(const State *state, const VviPicture *picture)
{
    return picture->planes[0].width != state->in.width;
}

#define SPARE 14            /* bits of a 32-bit sample under those of 16 */

typedef struct Halving {
    const VviPicture *picture, *packed;
    int32_t lost[VVI_MOST_THREADS];     /* bits that do not fit, in each part */
} Halving;

static void pack_line(void *context, int part, int plane, int y)
{
    Halving *halving = context;
    const int32_t *from = vvi_line32(halving->picture, plane, y);
    uint16_t *to = (uint16_t *)vvi_line32(halving->packed, plane, y);
    int32_t lost = 0;

    for (int x = 0; x < halving->picture->planes[plane].width; x++) {
        to[x] = (uint16_t)(from[x] >> SPARE);
        lost |= from[x] ^ ((int32_t)to[x] << SPARE);
    }
    halving->lost[part] |= lost;
}

static void unpack_line(void *context, int part, int plane, int y)
{
    const Halving *halving = context;
    const uint16_t *from = (const uint16_t *)vvi_line32(halving->packed, plane, y);
    int32_t *to = vvi_line32(halving->picture, plane, y);

    (void)part;
    for (int x = 0; x < halving->picture->planes[plane].width; x++)
        to[x] = (int32_t)from[x] << SPARE;
}

static VviPicture *pack(const State *state, VviPicture *picture)
{
    VviFormat format = state->in;
    Halving halving = { .picture = picture };
    VviPicture *packed;
    int32_t lost = 0;

    format.width = (format.width + 1) / 2;
    if (picture->bits != 32 || state->in.width < 2 ||
        !(packed = vvi_picture_new(&format, picture->info)))
        return picture;
    halving.packed = packed;
    vvi_parallel_lines(picture, pack_line, &halving);
    for (int part = 0; part < VVI_MOST_THREADS; part++)
        lost |= halving.lost[part];
    vvi_picture_free(lost ? packed : picture);
    return lost ? picture : packed;
}

static VviPicture *unpack(const State *state, VviPicture *packed)
{
    Halving halving = { .packed = packed };
    VviPicture *picture;

    if (!is_packed(state, packed))
        return packed;
    halving.picture = picture = vvi_picture_new(&state->in, packed->info);
    if (picture)
        vvi_parallel_lines(picture, unpack_line, &halving);
    vvi_picture_free(packed);
    return picture;
}

/* Sends the pictures whose window is complete */
static int send_ready(State *state, int ended, VviNext *next)
{
    VviPicture *picture;
    VviStrength strength;
    int ret = 0;

    while (ret >= 0 && (picture = vvi_window_pop(state->window, ended, &strength))) {
        if (!(picture = unpack(state, picture)))
            return AVERROR(ENOMEM);
        for (int i = 0; i < 3; i++)
            state->room[i] = (float)(strength.of[i] * pressed(FURTHEST)) / (1 - EDGE);
        ret = vvi_light_process(state->light, picture, work, state, next);
    }
    return ret;
}

static int process_sdr(void *opaque, VviPicture *picture, VviNext *next)
{
    State *state = opaque;
    const AVRational rate = state->in.frame_rate;
    VviStrength needed;
    int ret;

    if (!state->window)
        return vvi_light_process(state->light, picture, work, state, next);
    needed = room_needed(state, picture);
    state->time = picture->info->pts != AV_NOPTS_VALUE ?
                  (double)picture->info->pts / VVI_TICKS :
                  state->time + (rate.num > 0 && rate.den > 0 ? av_q2d(av_inv_q(rate)) : 0.04);
    ret = vvi_window_push(state->window, pack(state, picture), state->time, needed);
    return ret < 0 ? ret : send_ready(state, 0, next);
}

static int finish_sdr(void *opaque, VviNext *next)
{
    State *state = opaque;

    return state->window ? send_ready(state, 1, next) : 0;
}

static void close_sdr(void *opaque)
{
    State *state = opaque;

    vvi_light_free(state->light);
    vvi_table_free(&state->shown);
    vvi_table_free(&state->bright);
    vvi_table_free(&state->press);
    vvi_table_free(&state->signal);
    vvi_table_free(&state->unsignal);
    vvi_window_free(state->window);
    for (int i = 0; i < VVI_MOST_THREADS * 3; i++)
        av_free(state->lines[i / 3][i % 3]);
}

const VviStepType vvi_sdr = {
    "sdr", sizeof(State), open_sdr, process_sdr, finish_sdr, close_sdr, 0
};
