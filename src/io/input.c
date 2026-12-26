/*
 * input.c - reading and decoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include "input.h"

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

    return vvi_timeline_open(&input->timeline, input->format->nb_streams);
}

int vvi_input_read(VviInput *input, AVPacket *packet)
{
    const AVStream *stream;
    enum AVMediaType type;
    int64_t stamp, offset;
    int ret = av_read_frame(input->format, packet);

    if (ret < 0 || !(input->format->iformat->flags & AVFMT_TS_DISCONT))
        return ret;
    stream = input->format->streams[packet->stream_index];
    type = stream->codecpar->codec_type;
    stamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
    if (stamp != AV_NOPTS_VALUE)
        stamp = av_rescale_q(stamp, stream->time_base, AV_TIME_BASE_Q);

    offset = vvi_timeline_correct(&input->timeline, packet->stream_index,
        packet->dts != AV_NOPTS_VALUE &&
            (type == AVMEDIA_TYPE_VIDEO || type == AVMEDIA_TYPE_AUDIO),
        stamp, av_rescale_q(packet->duration, stream->time_base, AV_TIME_BASE_Q));
    offset = av_rescale_q(offset, AV_TIME_BASE_Q, stream->time_base);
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

VviFormat vvi_input_format(const VviInput *input, const AVFrame *frame)
{
    AVStream *stream = input->format->streams[input->video];
    VviFormat format = {
        .width = frame->width,
        .height = frame->height,
        .pixels = frame->format,
        .time_base = stream->time_base,
        .frame_rate = av_guess_frame_rate(input->format, stream, NULL),
        .sample_aspect = av_guess_sample_aspect_ratio(input->format, stream, (AVFrame *)frame),
        .field_order = input->decoder->field_order,
        .color = vvi_color_of(frame),
    };

    /* these formats are the full-range ones, whether the frame says it or not */
    if (frame->format == AV_PIX_FMT_YUVJ420P || frame->format == AV_PIX_FMT_YUVJ422P ||
        frame->format == AV_PIX_FMT_YUVJ444P)
        format.color.range = AVCOL_RANGE_JPEG;
    if (frame->flags & AV_FRAME_FLAG_INTERLACED)
        format.field_order = frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST ? AV_FIELD_TT
                                                                          : AV_FIELD_BB;
    return format;
}

void vvi_input_close(VviInput *input)
{
    vvi_timeline_close(&input->timeline);
    avcodec_free_context(&input->decoder);
    avformat_close_input(&input->format);
}
