/*
 * transcode.c - read, queue, encode, write
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <inttypes.h>

#include <libavutil/avutil.h>

#include "vvi/fifo.h"
#include "vvi/transcode.h"
#include "../io/io.h"
#include "../io/platform.h"

/* Pictures the queue holds between the decoder and the encoder */
#define QUEUE_PICTURES 8

static int report(const char *what, const char *name, int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE];

    av_strerror(error, text, sizeof(text));
    fprintf(stderr, "vvi: %s%s%s: %s\n", what, name ? " " : "", name ? name : "", text);
    return error;
}

/* Sends the queued pictures on. Processing steps will sit here, between the
   queue and the encoder. */
static int drain(VviFifo *queue, VviOutput *output, const VviInput *input,
                 const VviOptions *options)
{
    AVFrame *frame;

    while ((frame = vvi_fifo_pop(queue))) {
        int ret = vvi_output_picture(output, input, options, frame);

        av_frame_free(&frame);
        if (ret < 0)
            return report("cannot write", options->output, ret);
        if (options->progress && output->pictures % 25 == 0)
            fprintf(stderr, "\r%" PRId64 " pictures", output->pictures);
    }
    return 0;
}

/* Moves every picture the decoder has ready into the queue */
static int collect(VviInput *input, AVFrame *frame, VviFifo *queue,
                   VviOutput *output, const VviOptions *options)
{
    for (;;) {
        int ret = vvi_input_receive(input, frame);

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret < 0)
            return report("cannot decode", options->input, ret);
        if (vvi_fifo_full(queue) && (ret = drain(queue, output, input, options)) < 0)
            return ret;
        ret = vvi_fifo_push(queue, frame);
        if (ret < 0)
            return report("cannot queue a picture", NULL, ret);
    }
}

static int run(VviInput *input, VviOutput *output, VviFifo *queue,
               AVPacket *packet, AVFrame *frame, const VviOptions *options)
{
    int ret;

    for (;;) {
        ret = vvi_input_read(input, packet);
        if (ret == AVERROR_EOF)
            break;
        if (ret < 0)
            return report("cannot read", options->input, ret);

        if (packet->stream_index == input->video) {
            ret = vvi_input_send(input, packet);
            if (ret < 0)
                report("cannot decode", options->input, ret);
            else
                ret = collect(input, frame, queue, output, options);
            if (ret >= 0)
                ret = drain(queue, output, input, options);
        } else {
            ret = vvi_output_copy(output, input, packet);
            if (ret < 0)
                report("cannot write", options->output, ret);
        }
        av_packet_unref(packet);
        if (ret < 0)
            return ret;
    }

    /* end of the input: empty the decoder, then the queue, then the encoder */
    ret = vvi_input_send(input, NULL);
    if (ret < 0)
        return report("cannot decode", options->input, ret);
    if ((ret = collect(input, frame, queue, output, options)) < 0 ||
        (ret = drain(queue, output, input, options)) < 0)
        return ret;
    ret = vvi_output_finish(output);
    if (ret < 0)
        return report("cannot finish", options->output, ret);
    return 0;
}

int vvi_transcode(const VviOptions *options)
{
    VviInput input = { 0 };
    VviOutput output = { 0 };
    VviFifo *queue = NULL;
    AVPacket *packet = NULL;
    AVFrame *frame = NULL;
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

    ret = vvi_input_open(&input, options->input);
    if (ret < 0) {
        report("cannot open", options->input, ret);
        goto end;
    }
    ret = vvi_output_open(&output, &input, options);
    if (ret < 0) {
        report("cannot prepare", options->output, ret);
        goto end;
    }
    queue = vvi_fifo_new(QUEUE_PICTURES);
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    if (!queue || !packet || !frame) {
        ret = report("cannot start", NULL, AVERROR(ENOMEM));
        goto end;
    }

    ret = run(&input, &output, queue, packet, frame, options);
    if (ret >= 0) {
        fprintf(stderr, "%svvi: %" PRId64 " pictures written to %s\n",
                options->progress ? "\r" : "", output.pictures, options->output);
        if (input.damaged)
            fprintf(stderr, "vvi: warning: %" PRId64 " damaged packets skipped\n",
                    input.damaged);
        if (input.jumps)
            fprintf(stderr, "vvi: warning: %" PRId64 " timestamp jumps in the source made continuous\n",
                    input.jumps);
    }

end:
    av_frame_free(&frame);
    av_packet_free(&packet);
    vvi_fifo_free(queue);
    {
        int created = output.created;

        vvi_output_close(&output);
        if (ret < 0 && created)
            vvi_remove_file(options->output);
    }
    vvi_input_close(&input);
    return ret < 0 ? ret : 0;
}
