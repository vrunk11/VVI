/*
 * chroma.c - another subsampling of chroma, by a windowed sinc
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "chroma.h"
#include "combine.h"
#include "memory.h"
#include "pack.h"
#include "parallel.h"

/* Chosen by eye: sharp edges of colour, for up to 3 % off on slow waves */
static const VviChromaSettings usual = { 4, 2.0 };

#define PI 3.14159265358979323846

/* How each sample of a line, or of a column, is made. The same weights come back every
   `phases` samples. */
typedef struct Kernel {
    int rate_in, rate_out;  /* distance between samples, in those of luma */
    int phases, taps;
    int32_t *weights;       /* taps for each phase */
    /* of each phase, without the weights of 0 at both ends */
    int first[4];           /* the first sample it takes, from its place */
    int used[4];
    const int32_t *own[4];
} Kernel;

/* Whole pictures, or the first and the second field */
enum { PICTURE, FIELDS };

/* What each thread works with. Each sample is made in one go, from its first line to its last
   weight. */
typedef struct Bench {
    const void **taken;     /* where the samples of each weight are */
    void *line;             /* with its margins */
    void *part[4];          /* the samples of each phase */
    void *made;             /* a line of the output */
} Bench;

struct VviChroma {
    VviFormat from, to;
    int bits;
    Kernel across;
    Kernel down[3];
    int margin;             /* samples repeated on both sides of a line */
    VviPlane plane;         /* a component of the source */
    int parts;
    Bench benches[VVI_MOST_THREADS];
};

/* Modified Bessel function of the first kind, order 0 */
static double bessel(double x)
{
    double sum = 1, term = 1;

    for (int k = 1; term > sum * 1e-17; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

/* x: distance in zeros of the sinc */
static double kaiser_sinc(double x, const VviChromaSettings *settings)
{
    const double place = x / settings->lobes;

    if (fabs(place) >= 1)
        return 0;
    return (x == 0 ? 1 : sin(PI * x) / (PI * x)) *
           bessel(settings->beta * sqrt(1 - place * place)) / bessel(settings->beta);
}

/* start_in, start_out: place of the first sample of each grid, in samples of luma */
static int make_kernel(Kernel *kernel, int bits, int rate_in, int rate_out, double start_in,
                       double start_out, const VviChromaSettings *settings)
{
    /* what the coarser of the two grids can hold, in samples of the input */
    const double zero = FFMAX(1.0, (double)rate_out / rate_in);
    const double reach = settings->lobes * zero;

    kernel->rate_in = rate_in;
    kernel->rate_out = rate_out;
    kernel->phases = FFMAX(1, rate_in / rate_out);
    kernel->taps = 2 * (int)ceil(reach) + 1;
    kernel->weights = av_calloc(kernel->phases * kernel->taps, sizeof(*kernel->weights));
    if (!kernel->weights)
        return AVERROR(ENOMEM);

    for (int phase = 0; phase < kernel->phases; phase++) {
        int32_t *weights = kernel->weights + phase * kernel->taps;
        const double place = (phase * rate_out + start_out - start_in) / rate_in;
        const int middle = (int)lrint(place);
        int64_t left = INT64_C(1) << VVI_WEIGHT_BITS(bits);
        double sum = 0;

        kernel->first[phase] = middle - kernel->taps / 2;
        for (int i = 0; i < kernel->taps; i++)
            sum += kaiser_sinc((kernel->first[phase] + i - place) / zero, settings);
        for (int i = 0; i < kernel->taps; i++) {
            weights[i] = (int32_t)lrint(kaiser_sinc((kernel->first[phase] + i - place) / zero,
                                                    settings) / sum * (1 << VVI_WEIGHT_BITS(bits)));
            left -= weights[i];
        }
        /* exactly 1 in all: what is even stays even */
        weights[kernel->taps / 2] += (int32_t)left;

        kernel->own[phase] = weights;
        kernel->used[phase] = kernel->taps;
        for (; !weights[kernel->used[phase] - 1]; kernel->used[phase]--)
            ;
        for (; !*kernel->own[phase]; kernel->own[phase]++, kernel->first[phase]++)
            kernel->used[phase]--;
    }
    return 0;
}

/* Does it give back what it takes? */
static int changes_nothing(const Kernel *kernel)
{
    return kernel->rate_in == kernel->rate_out && kernel->used[0] == 1 && !kernel->first[0];
}

#define REPEAT_ENDS(type)                                                           \
    do {                                                                            \
        type *samples = line;                                                       \
        for (int i = 1; i <= margin; i++) {                                         \
            samples[-i] = samples[0];                                               \
            samples[width - 1 + i] = samples[width - 1];                            \
        }                                                                           \
    } while (0)

static void repeat_ends(void *line, int bits, int width, int margin)
{
    if (bits == 64)
        REPEAT_ENDS(int64_t);
    else if (bits == 32)
        REPEAT_ENDS(int32_t);
    else
        REPEAT_ENDS(int16_t);
}

/* Puts the samples of the phases one after the other */
#define INTERLEAVE(type)                                                            \
    do {                                                                            \
        const type *a = bench->part[0], *b = bench->part[1];                        \
        if (phases == 2)                                                            \
            for (int x = 0; x < width / 2; x++) {                                   \
                ((type *)to)[2 * x] = a[x];                                         \
                ((type *)to)[2 * x + 1] = b[x];                                     \
            }                                                                       \
        for (int x = phases == 2 ? width / 2 * 2 : 0; x < width; x++)               \
            ((type *)to)[x] = ((const type *)bench->part[x % phases])[x / phases];  \
    } while (0)

/* `line` has its margins */
static void filter_line(const VviChroma *state, const Bench *bench, const void *line, void *to,
                        int width)
{
    const int bits = state->bits;
    const Kernel *kernel = &state->across;
    const int phases = kernel->phases;
    const int stride = phases * kernel->rate_out / kernel->rate_in;

    for (int phase = 0; phase < phases && phase < width; phase++) {
        for (int i = 0; i < kernel->used[phase]; i++)
            bench->taken[i] = (const uint8_t *)line +
                              (kernel->first[phase] + i) * (ptrdiff_t)(bits / 8);
        vvi_combine(bits, phases == 1 ? to : bench->part[phase], bench->taken,
                    kernel->own[phase], kernel->used[phase],
                    (width - phase + phases - 1) / phases, stride);
    }
    if (phases == 1)
        return;
    if (bits == 64)
        INTERLEAVE(int64_t);
    else if (bits == 32)
        INTERLEAVE(int32_t);
    else
        INTERLEAVE(int16_t);
}

static void *line_of(const VviPlane *plane, int bits, int y)
{
    return (uint8_t *)plane->data + y * plane->stride * (bits / 8);
}

/* Makes line y of a picture, or of a field: one line out of `step` */
static void filter_column(const Bench *bench, const Kernel *kernel, int bits,
                          const VviPlane *from, int start, int step, int y, void *to)
{
    const int height = (from->height - start + step - 1) / step;
    const int phase = y % kernel->phases;
    const int first = kernel->first[phase] +
                      (int)((int64_t)(y - phase) * kernel->rate_out / kernel->rate_in);

    for (int i = 0; i < kernel->used[phase]; i++)
        bench->taken[i] = line_of(from, bits, start + step * av_clip(first + i, 0, height - 1));
    vvi_combine(bits, to, bench->taken, kernel->own[phase], kernel->used[phase], from->width, 1);
}

/* Where the first sample of chroma is, in samples of luma */
static double place_across(const VviFormat *format, int rate)
{
    switch (format->color.chroma_location) {
    case AVCHROMA_LOC_CENTER:
    case AVCHROMA_LOC_TOP:
    case AVCHROMA_LOC_BOTTOM:
        return (rate - 1) / 2.0;
    default:
        /* video has it on the left when nothing is said */
        return 0;
    }
}

static double place_down(const VviFormat *format, int rate)
{
    switch (format->color.chroma_location) {
    case AVCHROMA_LOC_TOPLEFT:
    case AVCHROMA_LOC_TOP:
        return 0;
    case AVCHROMA_LOC_BOTTOMLEFT:
    case AVCHROMA_LOC_BOTTOM:
        return rate - 1;
    default:
        return (rate - 1) / 2.0;
    }
}

/* The same place, among the lines of one field */
static double place_in_field(const VviFormat *format, int rate, int field)
{
    return (rate * field + place_down(format, rate) - field) / 2;
}

int vvi_chroma_suits(const VviFormat *from, const VviFormat *to)
{
    const AVPixFmtDescriptor *a = av_pix_fmt_desc_get(from->pixels);
    const AVPixFmtDescriptor *b = av_pix_fmt_desc_get(to->pixels);

    return vvi_differences(from, to) == VVI_LAYOUT && vvi_packable(from->pixels) &&
           vvi_packable(to->pixels) && !(a->flags & AV_PIX_FMT_FLAG_RGB) &&
           a->nb_components >= 3 && a->nb_components == b->nb_components &&
           a->log2_chroma_w <= 2 && a->log2_chroma_h <= 2 &&
           b->log2_chroma_w <= 2 && b->log2_chroma_h <= 2 &&
           (a->log2_chroma_w != b->log2_chroma_w || a->log2_chroma_h != b->log2_chroma_h);
}

static int make_kernels(VviChroma *state, const VviChromaSettings *settings)
{
    const AVPixFmtDescriptor *a = av_pix_fmt_desc_get(state->from.pixels);
    const AVPixFmtDescriptor *b = av_pix_fmt_desc_get(state->to.pixels);
    const int across_in = 1 << a->log2_chroma_w, across_out = 1 << b->log2_chroma_w;
    const int down_in = 1 << a->log2_chroma_h, down_out = 1 << b->log2_chroma_h;
    const VviFormat *from = &state->from, *to = &state->to;
    int ret = make_kernel(&state->across, state->bits, across_in, across_out,
                          place_across(from, across_in), place_across(to, across_out), settings);

    if (ret >= 0)
        ret = make_kernel(&state->down[PICTURE], state->bits, down_in, down_out,
                          place_down(from, down_in), place_down(to, down_out), settings);
    for (int field = 0; ret >= 0 && field < 2; field++)
        ret = make_kernel(&state->down[FIELDS + field], state->bits, down_in, down_out,
                          place_in_field(from, down_in, field),
                          place_in_field(to, down_out, field), settings);
    return ret;
}

static int make_room(VviChroma *state)
{
    const AVPixFmtDescriptor *from = av_pix_fmt_desc_get(state->from.pixels);
    const int bytes = state->bits / 8;
    VviPlane *plane = &state->plane;
    int taps = state->across.taps;
    size_t width;

    for (int i = 0; i < 3; i++)
        taps = FFMAX(taps, state->down[i].taps);
    /* and what vvi_combine() may read beyond */
    state->margin = state->across.taps + 32;
    width = state->to.width + 2 * (size_t)state->margin;
    plane->width = AV_CEIL_RSHIFT(state->from.width, from->log2_chroma_w);
    plane->height = AV_CEIL_RSHIFT(state->from.height, from->log2_chroma_h);
    plane->stride = FFALIGN(plane->width, 32);
    plane->data = av_malloc_array(plane->height, plane->stride * bytes);
    if (!plane->data)
        return AVERROR(ENOMEM);
    state->parts = vvi_parallel_parts();
    for (int part = 0; part < state->parts; part++) {
        Bench *bench = &state->benches[part];

        bench->taken = av_calloc(taps, sizeof(*bench->taken));
        bench->line = av_malloc_array(width, bytes);
        bench->made = av_malloc_array(width, bytes);
        if (!bench->taken || !bench->line || !bench->made)
            return AVERROR(ENOMEM);
        for (int i = 0; state->across.phases > 1 && i < state->across.phases; i++)
            if (!(bench->part[i] = av_malloc_array(width, bytes)))
                return AVERROR(ENOMEM);
    }
    return 0;
}

int vvi_chroma_new(VviChroma **chroma, const VviFormat *from, const VviFormat *to, int bits,
                   const VviChromaSettings *settings)
{
    const int fast = vvi_pixels_depth(from->pixels) <= 10 && vvi_pixels_depth(to->pixels) <= 12;
    VviChroma *state;
    int ret;

    *chroma = NULL;
    if (!settings)
        settings = &usual;
    if (settings->lobes < 1 || settings->beta < 0)
        return AVERROR(EINVAL);
    if (!(state = av_mallocz(sizeof(*state))))
        return AVERROR(ENOMEM);
    state->from = *from;
    state->to = *to;
    state->bits = bits ? bits : fast ? 16 : 32;
    if ((ret = make_kernels(state, settings)) < 0 || (ret = make_room(state)) < 0) {
        vvi_chroma_free(state);
        return ret;
    }
    *chroma = state;
    return 0;
}

void vvi_chroma_free(VviChroma *state)
{
    if (!state)
        return;
    av_free(state->across.weights);
    for (int i = 0; i < 3; i++)
        av_free(state->down[i].weights);
    for (int part = 0; part < state->parts; part++) {
        Bench *bench = &state->benches[part];

        for (int i = 0; i < 4; i++)
            av_free(bench->part[i]);
        av_free(bench->taken);
        av_free(bench->line);
        av_free(bench->made);
    }
    av_free(state->plane.data);
    av_free(state);
}

static void *line_with_margins(const VviChroma *state, const Bench *bench)
{
    return (uint8_t *)bench->line + state->margin * (state->bits / 8);
}

/* Inside the chain */
typedef struct Resampling {
    const VviChroma *state;
    const VviPlane *from, *to;
    const Kernel *kernel;
} Resampling;

static void resample_part(void *context, int part, int parts)
{
    const Resampling *work = context;
    const VviChroma *state = work->state;
    const VviPlane *from = work->from, *to = work->to;
    const Kernel *kernel = work->kernel;
    const Bench *bench = &state->benches[part];
    const int bits = state->bits;
    void *line = line_with_margins(state, bench);

    for (int y = vvi_part_start(to->height, part, parts);
         y < vvi_part_start(to->height, part + 1, parts); y++) {
        if (changes_nothing(kernel))
            memcpy(line, line_of(from, bits, y), from->width * (size_t)(bits / 8));
        else
            filter_column(bench, kernel, bits, from, 0, 1, y, line);
        if (changes_nothing(&state->across)) {
            memcpy(line_of(to, bits, y), line, to->width * (size_t)(bits / 8));
        } else {
            repeat_ends(line, bits, from->width, state->margin);
            filter_line(state, bench, line, line_of(to, bits, y), to->width);
        }
    }
}

void vvi_chroma_resample(const VviChroma *state, const VviPlane *from, const VviPlane *to,
                         enum VviField field)
{
    Resampling work = {
        state, from, to, &state->down[field == VVI_WHOLE ? PICTURE : FIELDS + field - VVI_TOP],
    };

    vvi_parallel(resample_part, &work, state->parts);
}

/* One component, between two pictures in the formats of files */
typedef struct Conversion {
    const VviChroma *state;
    const AVFrame *from;
    AVFrame *to;
    int component;
} Conversion;

static void read_part(void *context, int part, int parts)
{
    const Conversion *work = context;
    const VviPlane *plane = &work->state->plane;
    const int bits = work->state->bits;

    for (int y = vvi_part_start(plane->height, part, parts);
         y < vvi_part_start(plane->height, part + 1, parts); y++)
        vvi_unpack_line(work->from, work->component, y, line_of(plane, bits, y), bits,
                        plane->width);
}

/* Down first, on the lines of the source, then across */
static void convert_part(void *context, int part, int parts)
{
    const Conversion *work = context;
    const VviChroma *state = work->state;
    const Bench *bench = &state->benches[part];
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(state->to.pixels);
    const int width = AV_CEIL_RSHIFT(work->to->width, layout->log2_chroma_w);
    const int height = AV_CEIL_RSHIFT(work->to->height, layout->log2_chroma_h);
    const VviPlane *plane = &state->plane;
    const int fields = (work->from->flags & AV_FRAME_FLAG_INTERLACED) && plane->height > 1 ? 2 : 1;
    const int down = plane->height != height, across = !changes_nothing(&state->across);
    const int bits = state->bits;
    void *line = line_with_margins(state, bench);

    for (int y = vvi_part_start(height, part, parts); y < vvi_part_start(height, part + 1, parts);
         y++) {
        const Kernel *kernel = &state->down[fields == 2 ? FIELDS + y % 2 : PICTURE];
        const void *made = down || across ? line : line_of(plane, bits, y);

        if (down)
            filter_column(bench, kernel, bits, plane, fields == 2 ? y % 2 : 0, fields, y / fields,
                          line);
        else if (across)
            memcpy(line, line_of(plane, bits, y), plane->width * (size_t)(bits / 8));
        if (across) {
            repeat_ends(line, bits, plane->width, state->margin);
            filter_line(state, bench, line, bench->made, width);
            made = bench->made;
        }
        vvi_pack_line(made, bits, &state->to, state->from.pixels, work->to, work->component, y,
                      width);
    }
}

/* Luma and alpha: only the way they are written may change */
static void pass_part(void *context, int part, int parts)
{
    const Conversion *work = context;
    const VviChroma *state = work->state;
    const int width = work->to->width, height = work->to->height;
    void *line = state->benches[part].line;

    for (int y = vvi_part_start(height, part, parts); y < vvi_part_start(height, part + 1, parts);
         y++) {
        vvi_unpack_line(work->from, work->component, y, line, state->bits, width);
        vvi_pack_line(line, state->bits, &state->to, state->from.pixels, work->to,
                      work->component, y, width);
    }
}

int vvi_chroma_convert(VviChroma *state, AVFrame *picture)
{
    const int count = av_pix_fmt_desc_get(state->to.pixels)->nb_components;
    AVFrame *made = av_frame_alloc();
    int ret = made ? av_frame_copy_props(made, picture) : AVERROR(ENOMEM);

    if (ret >= 0) {
        made->format = state->to.pixels;
        made->width = picture->width;
        made->height = picture->height;
        vvi_color_apply(&state->to.color, made);
        ret = vvi_frame_get_buffer(made);
    }
    for (int i = 0; ret >= 0 && i < count; i++) {
        Conversion work = { state, picture, made, i };

        if (i == 1 || i == 2) {
            vvi_parallel(read_part, &work, state->parts);
            vvi_parallel(convert_part, &work, state->parts);
        } else if (!vvi_share_component(made, picture, i)) {
            vvi_parallel(pass_part, &work, state->parts);
        }
    }
    if (ret >= 0) {
        av_frame_unref(picture);
        av_frame_move_ref(picture, made);
    }
    av_frame_free(&made);
    return ret < 0 ? ret : 0;
}
