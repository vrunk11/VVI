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
#include "pack.h"
#include "window.h"

typedef struct Step {
    const VviStepType *type;
    const void *settings;
    void *state;
    VviFormat input;    /* of the pictures it receives */
    int opened;
} Step;

struct VviChain {
    Step *steps;
    int count;
    VviFormat output;   /* of the pictures that leave the chain */
    enum AVPixelFormat source;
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

void vvi_chain_free(VviChain *chain)
{
    if (!chain)
        return;
    for (int i = 0; i < chain->count; i++) {
        Step *step = &chain->steps[i];

        if (step->opened && step->type->close)
            step->type->close(step->state);
        av_free(step->state);
    }
    av_free(chain->steps);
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
    step.state = av_mallocz(type->state_size ? type->state_size : 1);
    if (!step.state)
        return AVERROR(ENOMEM);
    steps[chain->count++] = step;
    return 0;
}

/* Half of the window is held in memory: the larger the pictures, the shorter it
   is. 10 seconds up to 1080p, then one less each time their area doubles: 8 in 4K,
   6 in 8K, and on for any larger size. */
static double default_window(const VviFormat *format)
{
    const double area = (double)format->width * format->height / (1920 * 1080);

    return av_clipd(10 - log2(area), 1, 10);
}

int vvi_chain_open(VviChain *chain, const VviFormat *input, int bits)
{
    VviFormat format = *input;

    format.bits = bits ? bits : 32;
    chain->source = input->pixels;
    chain->untouched = !chain->count;
    if (!chain->untouched && !vvi_packable(input->pixels)) {
        fprintf(stderr, "vvi: pictures in %s cannot be processed\n",
                av_get_pix_fmt_name(input->pixels));
        return AVERROR(ENOSYS);
    }

    for (int i = 0; i < chain->count; i++) {
        Step *step = &chain->steps[i];
        int ret = 0;

        step->input = format;
        step->opened = 1;
        if (step->type->open)
            ret = step->type->open(step->state, step->settings, &step->input, &format);
        format.bits = step->input.bits;
        if (ret < 0) {
            fprintf(stderr, "vvi: cannot start the step %s\n", step->type->name);
            return ret;
        }
    }
    chain->output = format;
    chain->seconds = default_window(&format);
    /* one more bit, or two where no format has just one more */
    for (int depth = vvi_pixels_depth(input->pixels) + 1; format.overflow && depth <= 16; depth++) {
        enum AVPixelFormat pixels = vvi_pixels_with_depth(format.pixels, depth);

        if (pixels != AV_PIX_FMT_NONE) {
            chain->output.pixels = pixels;
            break;
        }
    }
    return 0;
}

const VviFormat *vvi_chain_format(const VviChain *chain)
{
    return &chain->output;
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
    chain->output.pixels = pixels;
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
    return chain->output.overflow ? chain->seconds / 2 : 0;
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

/* Back to the format of files. Takes the picture. */
static int write(VviChain *chain, VviPicture *picture, VviStrength strength)
{
    AVFrame *frame = av_frame_alloc();
    int ret = frame ? vvi_pack(picture, &chain->output, chain->source, strength, frame) :
                      AVERROR(ENOMEM);

    vvi_picture_free(picture);
    if (ret >= 0)
        ret = chain->receiver(chain->context, &chain->output, frame);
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

/* Moves chain->time on to this picture. It always goes forward, whatever the
   timestamps: the window would otherwise never let go of the pictures. */
static double next_time(VviChain *chain, const AVFrame *info)
{
    const VviFormat *format = &chain->output;
    const double step = format->frame_rate.num > 0 && format->frame_rate.den > 0 ?
                        av_q2d(av_inv_q(format->frame_rate)) : 1 / 25.0;
    double time = chain->time + step;

    if (info->pts != AV_NOPTS_VALUE && format->time_base.num > 0 && format->time_base.den > 0) {
        const double stamp = info->pts * av_q2d(format->time_base);

        if (!chain->window || stamp > chain->time)
            time = stamp;
    }
    return chain->time = time;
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

int vvi_next(VviNext *next, VviPicture *picture)
{
    VviChain *chain = next->chain;
    int last = next->index == chain->count;
    const VviFormat *format = last ? &chain->output : &chain->steps[next->index].input;

    if (!matches(picture, format)) {
        fprintf(stderr, "vvi: the step %s sent a picture of another format than announced\n",
                chain->steps[next->index - 1].type->name);
        vvi_picture_free(picture);
        return AVERROR_BUG;
    }
    vvi_color_apply(&format->color, picture->info);
    if (!last) {
        const Step *step = &chain->steps[next->index];
        VviNext after = { chain, next->index + 1 };

        return step->type->process(step->state, picture, &after);
    }
    return leave(chain, picture);
}

int vvi_chain_push(VviChain *chain, AVFrame *frame)
{
    /* without a step, only the depth of the output differs from the input's */
    const VviFormat *format = chain->count ? &chain->steps[0].input : &chain->output;
    VviNext first = { chain, 0 };
    VviPicture *picture;

    if (chain->untouched) {
        int ret = chain->receiver(chain->context, &chain->output, frame);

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
        const Step *step = &chain->steps[i];
        VviNext after = { chain, i + 1 };
        int ret = step->type->finish ? step->type->finish(step->state, &after) : 0;

        if (ret < 0)
            return ret;
    }
    return chain->window ? write_ready(chain, 1) : 0;
}
