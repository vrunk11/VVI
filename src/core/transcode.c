/*
 * transcode.c - read, process, encode, write
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <inttypes.h>

#include <libavutil/avutil.h>
#include <libavutil/pixdesc.h>

#include "vvi/chain.h"
#include "vvi/fifo.h"
#include "vvi/transcode.h"
#include "../io/input.h"
#include "../io/output.h"
#include "../io/platform.h"
#include "pack.h"

/* Pictures the queue holds between the decoder and the chain */
#define QUEUE_PICTURES 8

/* input -> queue -> chain -> output */
typedef struct Job {
    const VviOptions *options;
    VviInput input;
    VviFifo *queue;
    VviFormat format;           /* of the pictures entering the chain */
    VviChain *chain;
    int chain_opened;
    int color_changed;          /* said once */
    VviOutput output;
    AVPacket *packet;
    AVFrame *frame;
} Job;

static int report(const char *what, const char *name, int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE];

    av_strerror(error, text, sizeof(text));
    fprintf(stderr, "vvi: %s%s%s: %s\n", what, name ? " " : "", name ? name : "", text);
    return error;
}

/* End of the chain */
static int write_picture(void *context, const VviFormat *format, AVFrame *picture)
{
    Job *job = context;
    int ret = vvi_output_picture(&job->output, picture);
    int64_t pictures = job->output.encoder.pictures;

    (void)format;
    if (ret < 0)
        return report("cannot write", job->options->output, ret);
    if (job->options->progress && pictures % 25 == 0)
        fprintf(stderr, "\r%" PRId64 " pictures", pictures);
    return 0;
}

/* Opens the chain. It gives the fewest bits that lose nothing: another depth is
   asked of it when the user wants one, or when the encoder does not have that. */
static int open_chain(Job *job)
{
    const VviFormat *format = vvi_chain_format(job->chain);
    int depth = job->options->depth;
    int ret = vvi_chain_open(job->chain, &job->format, job->options->bits);

    if (ret < 0)
        return ret;
    if (!depth && format->overflow) {
        const int source = vvi_pixels_depth(job->format.pixels);

        depth = vvi_output_depth(&job->output, vvi_pixels_with_depth(format->pixels, source),
                                 vvi_pixels_depth(format->pixels));
        if (!depth)
            depth = source;
        if (depth <= source)
            fputs("vvi: warning: no more bits than in the source: where processing goes beyond "
                  "black and white, some levels next to them become one\n", stderr);
    }
    if (job->options->window)
        vvi_chain_set_window(job->chain, job->options->window);
    return depth ? vvi_chain_set_depth(job->chain, depth) : 0;
}

static int process(Job *job, AVFrame *picture)
{
    VviColor color;
    int ret;

    if (!job->chain_opened) {
        job->format = vvi_input_format(&job->input, picture);
        ret = open_chain(job);
        if (ret < 0)
            return report("cannot process", job->options->input, ret);
        job->chain_opened = 1;
        ret = vvi_output_start(&job->output, vvi_chain_format(job->chain),
                               vvi_chain_delay(job->chain));
        if (ret < 0)
            return report("cannot write", job->options->output, ret);
    }
    /* the encoder cannot change format on the way, and nothing here converts */
    if (picture->width != job->format.width || picture->height != job->format.height ||
        picture->format != (int)job->format.pixels) {
        fprintf(stderr, "vvi: the source goes from %dx%d %s to %dx%d %s after %" PRId64
                " pictures, one output cannot hold both\n",
                job->format.width, job->format.height, av_get_pix_fmt_name(job->format.pixels),
                picture->width, picture->height, av_get_pix_fmt_name(picture->format),
                job->output.encoder.pictures);
        return AVERROR(ENOSYS);
    }
    color = vvi_color_of(picture);
    if (!job->color_changed && !vvi_color_equal(&color, &job->format.color)) {
        fputs("vvi: warning: the colorimetry of the source changes on the way, "
              "the output keeps the first one\n", stderr);
        job->color_changed = 1;
    }
    ret = vvi_chain_push(job->chain, picture);
    if (ret == AVERROR(ENOMEM) && vvi_chain_delay(job->chain) > 0)
        fputs("vvi: no memory left for the pictures held, a shorter -window takes less\n",
              stderr);
    return ret;
}

/* Sends the queued pictures through the chain */
static int drain(Job *job)
{
    AVFrame *picture;
    int ret = 0;

    while (ret >= 0 && (picture = vvi_fifo_pop(job->queue))) {
        ret = process(job, picture);
        av_frame_free(&picture);
    }
    return ret;
}

/* Moves every picture the decoder has ready into the queue */
static int collect(Job *job)
{
    for (;;) {
        int ret = vvi_input_receive(&job->input, job->frame);

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret < 0)
            return report("cannot decode", job->options->input, ret);
        if (vvi_fifo_full(job->queue) && (ret = drain(job)) < 0)
            return ret;
        ret = vvi_fifo_push(job->queue, job->frame);
        if (ret < 0)
            return report("cannot queue a picture", NULL, ret);
    }
}

/* Decodes a video packet (NULL: the end) and processes what comes out */
static int decode(Job *job, const AVPacket *packet)
{
    int ret = vvi_input_send(&job->input, packet);

    if (ret < 0)
        return report("cannot decode", job->options->input, ret);
    ret = collect(job);
    return ret < 0 ? ret : drain(job);
}

/* Reads the input to its end */
static int run(Job *job)
{
    int ret;

    while ((ret = vvi_input_read(&job->input, job->packet)) >= 0) {
        if (job->packet->stream_index == job->input.video) {
            ret = decode(job, job->packet);
        } else {
            ret = vvi_output_copy(&job->output, job->packet);
            if (ret < 0)
                report("cannot write", job->options->output, ret);
        }
        av_packet_unref(job->packet);
        if (ret < 0)
            return ret;
    }
    if (ret != AVERROR_EOF)
        return report("cannot read", job->options->input, ret);

    /* end of the input: empty the decoder and the queue, the chain, the encoder */
    ret = decode(job, NULL);
    if (ret < 0)
        return ret;
    if (job->chain_opened && (ret = vvi_chain_finish(job->chain)) < 0)
        return report("cannot process", job->options->input, ret);
    ret = vvi_output_finish(&job->output);
    if (ret < 0)
        return report("cannot finish", job->options->output, ret);
    return 0;
}

static int prepare(Job *job)
{
    int ret = vvi_input_open(&job->input, job->options->input);

    if (ret < 0)
        return report("cannot open", job->options->input, ret);
    ret = vvi_output_open(&job->output, &job->input, job->options);
    if (ret < 0)
        return report("cannot prepare", job->options->output, ret);

    job->queue = vvi_fifo_new(QUEUE_PICTURES);
    job->packet = av_packet_alloc();
    job->frame = av_frame_alloc();
    /* the steps the options ask for are added here, see src/filters */
    job->chain = vvi_chain_new(write_picture, job);
    if (!job->queue || !job->packet || !job->frame || !job->chain)
        return report("cannot start", NULL, AVERROR(ENOMEM));
    return 0;
}

static void summarize(const Job *job)
{
    fprintf(stderr, "%svvi: %" PRId64 " pictures written to %s with %s\n",
            job->options->progress ? "\r" : "", job->output.encoder.pictures,
            job->options->output, job->output.encoder.codec->codec->name);
    if (job->input.damaged)
        fprintf(stderr, "vvi: warning: %" PRId64 " damaged packets skipped\n",
                job->input.damaged);
    if (job->input.timeline.jumps)
        fprintf(stderr, "vvi: warning: %" PRId64 " timestamp jumps in the source made continuous\n",
                job->input.timeline.jumps);
}

static void release(Job *job)
{
    vvi_chain_free(job->chain);
    vvi_fifo_free(job->queue);
    av_frame_free(&job->frame);
    av_packet_free(&job->packet);
    vvi_output_close(&job->output);
    vvi_input_close(&job->input);
}

int vvi_transcode(const VviOptions *options)
{
    Job job = { .options = options };
    int ret;

    av_log_set_level(AV_LOG_ERROR);

    if (vvi_same_file(options->input, options->output)) {
        fputs("vvi: the output is the input file\n", stderr);
        return AVERROR(EINVAL);
    }
    if (!options->overwrite && vvi_file_exists(options->output)) {
        fprintf(stderr, "vvi: %s exists, -y replaces it\n", options->output);
        return AVERROR(EEXIST);
    }

    ret = prepare(&job);
    if (ret >= 0)
        ret = run(&job);
    if (ret >= 0)
        summarize(&job);
    release(&job);
    /* created stays set once the output is closed */
    if (ret < 0 && job.output.created)
        vvi_remove_file(options->output);
    return ret < 0 ? ret : 0;
}
