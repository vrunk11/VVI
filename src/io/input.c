/*
 * input.c - reading and decoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>

#include "io.h"

int vvi_input_open(VviInput *input, const char *path)
{
    AVDictionary *probe = NULL;
    const AVCodec *codec = NULL;
    AVStream *stream;
    int ret;

    /* DVD files announce some streams late: look further than the default */
    av_dict_set(&probe, "probesize", "50000000", 0);
    av_dict_set(&probe, "analyzeduration", "50000000", 0);
    ret = avformat_open_input(&input->format, path, NULL, &probe);
    av_dict_free(&probe);
    if (ret < 0)
        return ret;
    ret = avformat_find_stream_info(input->format, NULL);
    if (ret < 0)
        return ret;

    ret = av_find_best_stream(input->format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (ret < 0)
        return ret;
    input->video = ret;
    stream = input->format->streams[input->video];

    input->decoder = avcodec_alloc_context3(codec);
    if (!input->decoder)
        return AVERROR(ENOMEM);
    ret = avcodec_parameters_to_context(input->decoder, stream->codecpar);
    if (ret < 0)
        return ret;
    input->decoder->pkt_timebase = stream->time_base;
    input->decoder->thread_count = 0;
    ret = avcodec_open2(input->decoder, codec, NULL);
    if (ret < 0)
        return ret;

    input->start = input->format->start_time == AV_NOPTS_VALUE ? 0 : input->format->start_time;
    input->next_pts = 0;
    return 0;
}

int vvi_input_send(VviInput *input, const AVPacket *packet)
{
    int ret = avcodec_send_packet(input->decoder, packet);

    /* A damaged packet loses a picture, not the whole job */
    if (ret == AVERROR_INVALIDDATA) {
        input->damaged++;
        return 0;
    }
    return ret;
}

int vvi_input_receive(VviInput *input, AVFrame *frame)
{
    AVStream *stream = input->format->streams[input->video];
    int64_t pts, duration;
    int ret = avcodec_receive_frame(input->decoder, frame);

    if (ret < 0)
        return ret;

    pts = frame->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        pts = input->next_pts;
    else
        pts -= av_rescale_q(input->start, AV_TIME_BASE_Q, stream->time_base);

    duration = frame->duration;
    if (duration <= 0) {
        AVRational rate = av_guess_frame_rate(input->format, stream, frame);
        duration = rate.num > 0 && rate.den > 0
                 ? av_rescale_q(1, av_inv_q(rate), stream->time_base) : 1;
    }
    frame->pts = pts;
    frame->duration = duration;
    input->next_pts = pts + duration;
    return 0;
}

void vvi_input_close(VviInput *input)
{
    avcodec_free_context(&input->decoder);
    avformat_close_input(&input->format);
}
