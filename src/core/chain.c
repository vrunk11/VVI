/*
 * chain.c - processing steps, run one after the other on every picture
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

#include "vvi/chain.h"
#include "chroma.h"
#include "convert.h"
#include "fields.h"
#include "pack.h"
#include "window.h"

/* A step at work on whole pictures, or on one of the two fields */
typedef struct Run {
    void *state;
    VviFormat input;    /* of the pictures it receives */
    VviFormat output;
    int64_t last_pts;   /* of the last one */
    int opened;
    int busy;           /* it may hold pictures */
} Run;

#define RUNS 3          /* one for each VviField */

typedef struct Step {
    const VviStepType *type;
    const void *settings;
    Run runs[RUNS];
    VviWeaver *weaver;  /* before a step that takes them woven */
} Step;


struct VviChain {
    Step *steps;
    int count;
    const VviConverter **converters;
    int converter_count;
    VviFormat target;
    int has_target;
    VviFormat output;   /* of the pictures that leave the steps, as they are packed */
    enum AVPixelFormat natural;     /* its pixels before the target changed their depth */
    VviFormat delivered;            /* of the pictures that leave the chain */
    /* from output to delivered, or NULL: only one of them */
    VviChroma *chroma;
    VviConvert *convert;
    VviChromaSettings chroma_settings;
    int has_chroma_settings;
    int bits;                       /* asked for, or 0 */
    int64_t last_pts;   /* of the last of them */
    VviWeaver *weaver;  /* before the output, where fields are always woven */
    enum AVPixelFormat source;
    int opened;
    enum AVColorRange range;    /* YUV is packed in it; unspecified: in its own */
    int untouched;      /* nothing to do: the pictures go straight through */
    double seconds;     /* of the window */
    VviWindow *window;  /* once a picture needed one */
    double time;        /* of the last picture that left the steps, in seconds */
    VviReceiver receiver;
    void *context;
};

struct VviNext {
    VviChain *chain;
    int index;          /* step the pictures go to; count: the receiver */
    enum VviField field;
};

VviChain *vvi_chain_new(VviReceiver receiver, void *context)
{
    VviChain *chain = av_mallocz(sizeof(*chain));

    if (chain) {
        chain->receiver = receiver;
        chain->context = context;
    }
    return chain;
}

static void close_run(const VviStepType *type, Run *run)
{
    if (run->opened && type->close)
        type->close(run->state);
    av_freep(&run->state);
    run->opened = run->busy = 0;
}

void vvi_chain_free(VviChain *chain)
{
    if (!chain)
        return;
    for (int i = 0; i < chain->count; i++) {
        for (int field = 0; field < RUNS; field++)
            close_run(chain->steps[i].type, &chain->steps[i].runs[field]);
        vvi_weaver_free(chain->steps[i].weaver);
    }
    vvi_weaver_free(chain->weaver);
    av_free(chain->steps);
    av_free(chain->converters);
    vvi_chroma_free(chain->chroma);
    vvi_convert_free(chain->convert);
    vvi_window_free(chain->window);
    av_free(chain);
}

int vvi_chain_add(VviChain *chain, const VviStepType *type, const void *settings)
{
    Step *steps = av_realloc_array(chain->steps, chain->count + 1, sizeof(*steps));
    Step step = { .type = type, .settings = settings };

    if (!steps)
        return AVERROR(ENOMEM);
    chain->steps = steps;
    steps[chain->count++] = step;
    return 0;
}

int vvi_chain_add_converter(VviChain *chain, const VviConverter *converter)
{
    const VviConverter **converters = av_realloc_array(chain->converters,
                                                       chain->converter_count + 1,
                                                       sizeof(*converters));

    if (!converters)
        return AVERROR(ENOMEM);
    chain->converters = converters;
    converters[chain->converter_count++] = converter;
    return 0;
}

void vvi_chain_set_chroma(VviChain *chain, const VviChromaSettings *settings)
{
    chain->has_chroma_settings = settings != NULL;
    if (settings)
        chain->chroma_settings = *settings;
}

/* Half of the window is held in memory: the larger the pictures, the shorter it
   is. 10 seconds up to 1080p, then one less each time their area doubles: 8 in 4K,
   6 in 8K, and on for any larger size. */
static double default_window(const VviFormat *format)
{
    const double area = (double)format->width * format->height / (1920 * 1080);

    return av_clipd(10 - log2(area), 1, 10);
}

int vvi_chain_is_empty(const VviChain *chain)
{
    return !chain->count;
}

/* Opens a step for pictures of this format, which becomes the one it sends */
static int open_run(VviChain *chain, Step *step, VviFormat *format)
{
    Run *run = &step->runs[format->field];
    const VviFormat *target = chain->has_target ? &chain->target : &run->input;
    VviFormat half;
    int ret = 0;

    run->state = av_mallocz(step->type->state_size ? step->type->state_size : 1);
    if (!run->state)
        return AVERROR(ENOMEM);
    run->input = *format;
    run->last_pts = AV_NOPTS_VALUE;
    run->opened = 1;
    if (chain->has_target && format->field != VVI_WHOLE) {
        half = vvi_field_format(target, format->field);
        target = &half;
    }
    if (step->type->open)
        ret = step->type->open(run->state, step->settings, &run->input, target, format);
    format->bits = run->input.bits;
    format->field = run->input.field;
    run->output = *format;
    if (ret < 0)
        fprintf(stderr, "vvi: cannot start the step %s\n", step->type->name);
    return ret;
}

/* The same for one field, once the step is open for whole pictures */
static int open_field(VviChain *chain, Step *step, enum VviField field)
{
    const VviFormat wanted = vvi_field_format(&step->runs[VVI_WHOLE].output, field);
    VviFormat format = vvi_field_format(&step->runs[VVI_WHOLE].input, field);
    const int ret = open_run(chain, step, &format);

    if (ret >= 0 && (format.width != wanted.width || format.height != wanted.height ||
                     format.pixels != wanted.pixels)) {
        fprintf(stderr, "vvi: the step %s does not make the same pictures of a field as of a "
                "whole one\n", step->type->name);
        return AVERROR_BUG;
    }
    return ret;
}

/* Gives what the steps left to the converters that were added, in order, each used once at
   most */
static int open_converters(VviChain *chain, VviFormat *format)
{
    for (int i = 0; chain->has_target && i < chain->converter_count; i++) {
        const VviConverter *converter = chain->converters[i];
        const unsigned missing = vvi_differences(format, &chain->target);
        int ret;

        if (!missing || !vvi_packable(format->pixels) ||
            !converter->suits(format, &chain->target, missing))
            continue;
        if ((ret = vvi_chain_add(chain, converter->type, converter->settings)) < 0 ||
            (ret = open_run(chain, &chain->steps[chain->count - 1], format)) < 0)
            return ret;
    }
    return 0;
}

static int is_rgb(enum AVPixelFormat pixels)
{
    return !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB);
}

/* Prepares what is between the steps and the target: the depth when packing, which rounds
   once, then chroma by our own conversion, or whatever is left by FFmpeg */
static int reach_target(VviChain *chain)
{
    VviFormat *output = &chain->output;
    VviFormat packed;
    enum AVPixelFormat pixels;
    int chroma;

    vvi_chroma_free(chain->chroma);
    chain->chroma = NULL;
    vvi_convert_free(chain->convert);
    chain->convert = NULL;
    output->pixels = chain->natural;
    chain->range = AVCOL_RANGE_UNSPECIFIED;
    chain->untouched = !chain->count && !output->overflow;
    chain->delivered = *output;
    if (!chain->has_target)
        return 0;

    if (vvi_differences(output, &chain->target) & VVI_RATE) {
        fprintf(stderr, "vvi: nothing here converts %g pictures per second to %g\n",
                av_q2d(output->frame_rate), av_q2d(chain->target.frame_rate));
        return AVERROR(ENOSYS);
    }
    /* the range changes with the depth, in the same rounding */
    packed = *output;
    if (chain->target.color.range != AVCOL_RANGE_UNSPECIFIED && vvi_packable(output->pixels) &&
        !is_rgb(output->pixels) && !is_rgb(chain->target.pixels)) {
        chain->range = packed.color.range = chain->target.color.range;
        if (vvi_is_limited(output) != vvi_is_limited(&packed))
            chain->untouched = 0;
        if (vvi_is_limited(&packed))
            output->pixels = packed.pixels = vvi_pixels_plain(output->pixels);
    }
    /* pictures no step touches keep their depth until chroma, which rounds once with it */
    chroma = vvi_chroma_suits(&packed, &chain->target);
    pixels = chroma && chain->untouched ? output->pixels :
             vvi_pixels_with_depth(output->pixels, vvi_pixels_depth(chain->target.pixels));
    if (pixels != AV_PIX_FMT_NONE && pixels != output->pixels) {
        output->pixels = packed.pixels = pixels;
        chain->untouched = 0;
    }
    chain->delivered = *output;
    chain->delivered.pixels = chain->target.pixels;
    chain->delivered.color = chain->target.color;
    if (packed.pixels == chain->target.pixels && !vvi_differences(&packed, &chain->target))
        return 0;
    if (chroma)
        return vvi_chroma_new(&chain->chroma, &packed, &chain->delivered,
                              chain->bits == 64 ? 64 : 0,
                              chain->has_chroma_settings ? &chain->chroma_settings : NULL);
    if (!vvi_convertible(output->pixels, chain->target.pixels)) {
        fprintf(stderr, "vvi: nothing here converts %s to %s\n",
                av_get_pix_fmt_name(output->pixels), av_get_pix_fmt_name(chain->target.pixels));
        return AVERROR(ENOSYS);
    }
    chain->convert = vvi_convert_new(&chain->delivered);
    return chain->convert ? 0 : AVERROR(ENOMEM);
}

int vvi_chain_set_target(VviChain *chain, const VviFormat *target)
{
    chain->target = *target;
    chain->has_target = 1;
    return chain->opened ? reach_target(chain) : 0;
}

int vvi_chain_open(VviChain *chain, const VviFormat *input, int bits)
{
    VviFormat format = *input;
    int ret = 0, depth;

    format.bits = bits ? bits : 32;
    chain->bits = bits;
    chain->source = input->pixels;
    if (chain->count && !vvi_packable(input->pixels)) {
        fprintf(stderr, "vvi: pictures in %s cannot be processed\n",
                av_get_pix_fmt_name(input->pixels));
        return AVERROR(ENOSYS);
    }

    for (int i = 0; ret >= 0 && i < chain->count; i++)
        ret = open_run(chain, &chain->steps[i], &format);
    if (ret < 0 || (ret = open_converters(chain, &format)) < 0)
        return ret;

    chain->output = format;
    chain->natural = format.pixels;
    chain->last_pts = AV_NOPTS_VALUE;
    chain->seconds = default_window(&format);
    /* one more bit, or two where no format has just one more */
    depth = FFMAX(vvi_pixels_depth(input->pixels) + 1, vvi_pixels_depth(format.pixels));
    /* full range has nothing more to give when it is there already */
    if (format.overflow == VVI_NEAR && !vvi_is_limited(&format))
        chain->output.overflow = format.overflow = VVI_BEYOND;
    for (; format.overflow == VVI_BEYOND && depth <= 16; depth++) {
        enum AVPixelFormat pixels = vvi_pixels_with_depth(format.pixels, depth);

        if (pixels != AV_PIX_FMT_NONE) {
            chain->natural = pixels;
            break;
        }
    }
    chain->opened = 1;
    return reach_target(chain);
}

const VviFormat *vvi_chain_format(const VviChain *chain)
{
    return &chain->delivered;
}

enum AVPixelFormat vvi_chain_pixels(const VviChain *chain)
{
    return chain->natural;
}

int vvi_chain_narrows(const VviChain *chain)
{
    return chain->range == AVCOL_RANGE_MPEG && !vvi_is_limited(&chain->output);
}

int vvi_chain_set_depth(VviChain *chain, int depth)
{
    enum AVPixelFormat pixels = vvi_pixels_with_depth(chain->output.pixels, depth);

    if (pixels == AV_PIX_FMT_NONE) {
        fprintf(stderr, "vvi: no %d-bit format is like %s\n", depth,
                av_get_pix_fmt_name(chain->output.pixels));
        return AVERROR(ENOSYS);
    }
    if (pixels != chain->output.pixels)
        chain->untouched = 0;
    chain->output.pixels = chain->delivered.pixels = pixels;
    return 0;
}

void vvi_chain_set_window(VviChain *chain, double seconds)
{
    chain->seconds = seconds;
}

double vvi_chain_window(const VviChain *chain)
{
    return chain->seconds;
}

double vvi_chain_delay(const VviChain *chain)
{
    return chain->output.delay + (chain->output.overflow ? chain->seconds / 2 : 0);
}

/* Does the picture have the size and the planes of this format? */
static int matches(const VviPicture *picture, const VviFormat *format)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(format->pixels);

    return picture->bits == format->bits && picture->count == layout->nb_components &&
           picture->planes[0].width == format->width &&
           picture->planes[0].height == format->height &&
           (picture->count < 3 ||
            (picture->planes[1].width == AV_CEIL_RSHIFT(format->width, layout->log2_chroma_w) &&
             picture->planes[1].height == AV_CEIL_RSHIFT(format->height, layout->log2_chroma_h)));
}

/* Sends a picture in a format of files out of the chain. It may take its contents. */
static int deliver(VviChain *chain, AVFrame *frame)
{
    int ret;

    if (chain->range != AVCOL_RANGE_UNSPECIFIED)
        frame->color_range = chain->range;
    ret = chain->chroma ? vvi_chroma_convert(chain->chroma, frame) :
          chain->convert ? vvi_convert(chain->convert, frame) : 0;
    return ret < 0 ? ret : chain->receiver(chain->context, &chain->delivered, frame);
}

/* Back to the format of files. Takes the picture. */
static int write(VviChain *chain, VviPicture *picture, VviStrength strength)
{
    AVFrame *frame = av_frame_alloc();
    int ret = !frame ? AVERROR(ENOMEM) :
              vvi_pack(picture, &chain->output, chain->source, strength, chain->range, frame);

    vvi_picture_free(picture);
    if (ret >= 0)
        ret = deliver(chain, frame);
    av_frame_free(&frame);
    return ret;
}

/* Writes the pictures whose window is complete */
static int write_ready(VviChain *chain, int ended)
{
    VviPicture *picture;
    VviStrength strength;
    int ret = 0;

    while (ret >= 0 && (picture = vvi_window_pop(chain->window, ended, &strength)))
        ret = write(chain, picture, strength);
    return ret;
}

/* Moves chain->time on to this picture. Without a timestamp, it follows the last. */
static double next_time(VviChain *chain, const AVFrame *info)
{
    const AVRational rate = chain->output.frame_rate;
    const double step = rate.num > 0 && rate.den > 0 ? av_q2d(av_inv_q(rate)) : 1 / 25.0;

    return chain->time = info->pts == AV_NOPTS_VALUE ? chain->time + step :
                                                       (double)info->pts / VVI_TICKS;
}

/* End of the chain. Takes the picture. */
static int leave(VviChain *chain, VviPicture *picture)
{
    VviStrength needed;
    double time;
    int ret;

    if (!chain->output.overflow)
        return write(chain, picture, (VviStrength){ { 0 } });

    needed = vvi_strength_needed(picture, &chain->output, chain->source);
    time = next_time(chain, picture->info);
    if (!chain->window && !(chain->window = vvi_window_new(chain->seconds))) {
        vvi_picture_free(picture);
        return AVERROR(ENOMEM);
    }
    ret = vvi_window_push(chain->window, picture, time, needed);
    return ret < 0 ? ret : write_ready(chain, 0);
}

/* The step is over with these pictures: it sends those it holds, and starts anew when others
   come. They leave in order before a picture that goes to another run. */
static int empty_run(VviChain *chain, int index, enum VviField field)
{
    Step *step = &chain->steps[index];
    Run *run = &step->runs[field];
    VviNext after = { chain, index + 1, field };
    int ret = 0;

    if (run->busy && step->type->finish) {
        ret = step->type->finish(run->state, &after);
        close_run(step->type, run);
    }
    run->busy = 0;
    return ret;
}

/* Gives a picture to a step. Takes it. */
static int run_step(VviChain *chain, int index, enum VviField field, VviPicture *picture)
{
    Run *run = &chain->steps[index].runs[field];
    const VviStepType *type = chain->steps[index].type;
    VviNext after = { chain, index + 1, field };
    int ret = 0;

    for (int i = 0; ret >= 0 && i < RUNS; i++)
        if ((i == VVI_WHOLE) != (field == VVI_WHOLE))
            ret = empty_run(chain, index, (enum VviField)i);
    if (ret >= 0 && !run->opened && field != VVI_WHOLE) {
        ret = open_field(chain, &chain->steps[index], field);
    } else if (ret >= 0 && !run->opened) {
        VviFormat format = run->input;

        ret = open_run(chain, &chain->steps[index], &format);
    }
    if (ret < 0) {
        vvi_picture_free(picture);
        return ret;
    }
    run->busy = 1;
    return type->process(run->state, picture, &after);
}

/* Takes the fields apart for a step. Takes the picture. */
static int run_fields(VviChain *chain, int index, VviPicture *picture)
{
    const VviFormat *whole = &chain->steps[index].runs[VVI_WHOLE].input;
    int ret = 0;

    for (int field = VVI_TOP; ret >= 0 && field <= VVI_BOTTOM; field++) {
        const VviFormat format = vvi_field_format(whole, (enum VviField)field);
        VviPicture *half = vvi_field_take(picture, &format);

        ret = half ? run_step(chain, index, (enum VviField)field, half) : AVERROR(ENOMEM);
    }
    vvi_picture_free(picture);
    return ret;
}

/* Sends a whole picture to a step or out of the chain. Takes it. */
static int send_whole(VviChain *chain, int index, VviPicture *picture)
{
    if (index == chain->count)
        return leave(chain, picture);
    if ((picture->info->flags & AV_FRAME_FLAG_INTERLACED) && !chain->steps[index].type->woven)
        return run_fields(chain, index, picture);
    return run_step(chain, index, VVI_WHOLE, picture);
}

/* Fields stay apart from a step to the next, until one wants them woven. Takes the picture. */
static int send_field(VviChain *chain, int index, enum VviField field, VviPicture *picture)
{
    const int last = index == chain->count;
    VviWeaver **weaver = last ? &chain->weaver : &chain->steps[index].weaver;
    VviPicture *whole;
    int ret;

    if (!last && !chain->steps[index].type->woven)
        return run_step(chain, index, field, picture);
    if (!*weaver && !(*weaver = vvi_weaver_new())) {
        vvi_picture_free(picture);
        return AVERROR(ENOMEM);
    }
    ret = vvi_weaver_push(*weaver, field, picture, last ? &chain->output :
                          &chain->steps[index].runs[VVI_WHOLE].input, &whole);
    return ret < 0 || !whole ? ret : send_whole(chain, index, whole);
}

int vvi_next(VviNext *next, VviPicture *picture)
{
    VviChain *chain = next->chain;
    const enum VviField field = next->field;
    const int last = next->index == chain->count;
    const VviFormat *whole = last ? &chain->output :
                                    &chain->steps[next->index].runs[VVI_WHOLE].input;
    const VviFormat format = field == VVI_WHOLE ? *whole : vvi_field_format(whole, field);
    /* of the step that sends, for each of its runs */
    int64_t *before = next->index ? &chain->steps[next->index - 1].runs[field].last_pts :
                                    &chain->last_pts;
    const int64_t pts = picture->info->pts;

    if (!matches(picture, &format)) {
        fprintf(stderr, "vvi: the step %s sent a picture of another format than announced\n",
                chain->steps[next->index - 1].type->name);
        vvi_picture_free(picture);
        return AVERROR_BUG;
    }
    if (next->index > 0 && *before != AV_NOPTS_VALUE && pts != AV_NOPTS_VALUE && pts <= *before) {
        fprintf(stderr, "vvi: the step %s sent a picture that does not start after the one "
                "before it\n", chain->steps[next->index - 1].type->name);
        vvi_picture_free(picture);
        return AVERROR_BUG;
    }
    *before = pts;
    vvi_color_apply(&format.color, picture->info);
    return field == VVI_WHOLE ? send_whole(chain, next->index, picture) :
                                send_field(chain, next->index, field, picture);
}

int vvi_chain_push(VviChain *chain, AVFrame *frame)
{
    /* without a step, only the depth of the output differs from the input's */
    const VviFormat *format = chain->count ? &chain->steps[0].runs[VVI_WHOLE].input :
                                             &chain->output;
    VviNext first = { chain, 0, VVI_WHOLE };
    VviPicture *picture;

    if (chain->untouched) {
        int ret = deliver(chain, frame);

        av_frame_unref(frame);
        return ret;
    }
    picture = vvi_unpack(frame, format);
    av_frame_unref(frame);
    return picture ? vvi_next(&first, picture) : AVERROR(ENOMEM);
}

int vvi_chain_finish(VviChain *chain)
{
    for (int i = 0; i < chain->count; i++) {
        int ret = 0;

        for (int field = 0; ret >= 0 && field < RUNS; field++)
            ret = empty_run(chain, i, (enum VviField)field);
        if (ret < 0)
            return ret;
        if (vvi_weaver_waits(i + 1 < chain->count ? chain->steps[i + 1].weaver :
                                                    chain->weaver)) {
            fprintf(stderr, "vvi: the step %s did not send as many pictures for both fields\n",
                    chain->steps[i].type->name);
            return AVERROR_BUG;
        }
    }
    return chain->window ? write_ready(chain, 1) : 0;
}
