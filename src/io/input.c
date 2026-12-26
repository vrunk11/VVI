/*
 * input.c - reading and decoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>

#include "io.h"

/* Timestamps of one stream going back by more than this restarted; less is
   ordinary disorder. In AV_TIME_BASE units. */
#define JUMP_BACK (AV_TIME_BASE / 10)
/* Timestamps ahead of every stream by more than this leapt */
#define JUMP_AHEAD (10 * (int64_t)AV_TIME_BASE)

/* In AV_TIME_BASE units */
typedef struct VviTrack {
    int64_t end;        /* where the last packet ends, corrected */
    int64_t offset;     /* correction applied to this stream */
} VviTrack;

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

    input->tracks = av_calloc(input->format->nb_streams, sizeof(*input->tracks));
    if (!input->tracks)
        return AVERROR(ENOMEM);
    input->track_count = input->format->nb_streams;
    for (int i = 0; i < input->track_count; i++)
        input->tracks[i].end = AV_NOPTS_VALUE;
    return 0;
}

/* Correction for a packet, in AV_TIME_BASE units. Streams do not cross a jump
   at the same packet: each one keeps its correction until its own timestamps
   fit the new one better. */
static int64_t correction(VviInput *input, const AVPacket *packet, const AVStream *stream)
{
    enum AVMediaType type = stream->codecpar->codec_type;
    int64_t stamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
    int64_t latest = AV_NOPTS_VALUE;
    VviTrack *track;

    /* Some inputs add streams while being read: those are not followed */
    if (packet->stream_index >= input->track_count)
        return input->offset;
    track = &input->tracks[packet->stream_index];
    if (stamp == AV_NOPTS_VALUE)
        return track->offset;
    stamp = av_rescale_q(stamp, stream->time_base, AV_TIME_BASE_Q);

    for (int i = 0; i < input->track_count; i++)
        if (input->tracks[i].end != AV_NOPTS_VALUE &&
            (latest == AV_NOPTS_VALUE || input->tracks[i].end > latest))
            latest = input->tracks[i].end;
    if (latest != AV_NOPTS_VALUE &&
        FFABS(stamp + input->offset - latest) < FFABS(stamp + track->offset - latest))
        track->offset = input->offset;

    /* Subtitles are too sparse to tell a jump from a silence */
    if (packet->dts == AV_NOPTS_VALUE ||
        (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO))
        return track->offset;

    if ((track->end != AV_NOPTS_VALUE && stamp + track->offset < track->end - JUMP_BACK) ||
        (latest != AV_NOPTS_VALUE && stamp + track->offset > latest + JUMP_AHEAD)) {
        track->offset = (track->end != AV_NOPTS_VALUE ? track->end : latest) - stamp;
        input->offset = track->offset;
        input->jumps++;
    }
    track->end = stamp + track->offset +
                 av_rescale_q(packet->duration, stream->time_base, AV_TIME_BASE_Q);
    return track->offset;
}

int vvi_input_read(VviInput *input, AVPacket *packet)
{
    const AVStream *stream;
    int64_t offset;
    int ret = av_read_frame(input->format, packet);

    if (ret < 0 || !(input->format->iformat->flags & AVFMT_TS_DISCONT))
        return ret;
    stream = input->format->streams[packet->stream_index];
    offset = av_rescale_q(correction(input, packet, stream), AV_TIME_BASE_Q, stream->time_base);
    if (packet->pts != AV_NOPTS_VALUE)
        packet->pts += offset;
    if (packet->dts != AV_NOPTS_VALUE)
        packet->dts += offset;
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
    av_freep(&input->tracks);
    avcodec_free_context(&input->decoder);
    avformat_close_input(&input->format);
}
