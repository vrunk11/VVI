/*
 * input.c - reading and decoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include "container.h"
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
    input->stretch = (AVRational){ 1, 1 };
    input->next_pts = 0;
    input->last_pts = AV_NOPTS_VALUE;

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

void vvi_input_keep_packets(VviInput *input)
{
    input->format->flags |= AVFMT_FLAG_GENPTS;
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

/* MPEG-2 says in its header whether every picture is progressive. When it does not, as on DVD,
   interlaced ones may come at any time, even if the first ones are 2:2. */
static int may_interlace(const AVCodecParameters *video)
{
    const uint8_t *data = video->extradata;

    if (video->codec_id != AV_CODEC_ID_MPEG2VIDEO)
        return 0;
    /* the sequence extension: start code, 4 bits of type, 8 of profile and level, the flag */
    for (int i = 0; i + 5 < video->extradata_size; i++)
        if (!data[i] && !data[i + 1] && data[i + 2] == 1 && data[i + 3] == 0xB5 &&
            data[i + 4] >> 4 == 1)
            return !(data[i + 5] & 8);
    return 0;
}

/* Interlaced as soon as one of them says so: the container, or the video itself. Many codecs,
   such as UtVideo, know nothing of fields, and many containers neither. */
enum AVFieldOrder vvi_input_field_order(const VviInput *input)
{
    const enum AVFieldOrder video = input->decoder->field_order;

    return vvi_interlaced(video) ? video :
           input->format->streams[input->video]->codecpar->field_order;
}

/* Marks the pictures made of two woven fields, and only those */
static void mark_fields(VviInput *input, AVFrame *frame)
{
    const enum AVFieldOrder order = vvi_input_field_order(input);
    const enum AVCodecID codec = input->decoder->codec_id;

    /* for these codecs it means that the picture is a single field */
    if ((codec == AV_CODEC_ID_HEVC || codec == AV_CODEC_ID_VVC) &&
        (frame->flags & AV_FRAME_FLAG_INTERLACED)) {
        frame->flags &= ~AV_FRAME_FLAG_INTERLACED;
        if (!input->fields_reported)
            fputs("vvi: warning: each picture of the source is a single field, they stay apart\n",
                  stderr);
        input->fields_reported = 1;
        return;
    }
    if ((frame->flags & AV_FRAME_FLAG_INTERLACED) || !vvi_interlaced(order))
        return;
    /* 2:2, both fields taken at once: MPEG-2 says it for each picture, and that its chroma is
       that of a whole one. With the other codecs a picture without the mark proves nothing. */
    if (codec == AV_CODEC_ID_MPEG2VIDEO)
        return;
    frame->flags |= AV_FRAME_FLAG_INTERLACED;
    if (order == AV_FIELD_TT || order == AV_FIELD_TB)
        frame->flags |= AV_FRAME_FLAG_TOP_FIELD_FIRST;
    else
        frame->flags &= ~AV_FRAME_FLAG_TOP_FIELD_FIRST;
}

int vvi_input_receive(VviInput *input, AVFrame *frame)
{
    AVStream *stream = input->format->streams[input->video];
    const AVRational unit = av_mul_q(stream->time_base, input->stretch);
    int64_t pts, duration;
    int ret = avcodec_receive_frame(input->decoder, frame);

    if (ret < 0)
        return ret;
    mark_fields(input, frame);

    pts = frame->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        pts = input->next_pts;
    else
        pts = av_rescale_q(pts - av_rescale_q(input->start, AV_TIME_BASE_Q, stream->time_base),
                           unit, VVI_TIME_BASE);
    /* broken sources go backwards or repeat themselves */
    if (input->last_pts != AV_NOPTS_VALUE && pts <= input->last_pts)
        pts = input->last_pts + 1;

    duration = av_rescale_q(frame->duration, unit, VVI_TIME_BASE);
    if (duration <= 0) {
        AVRational rate = av_guess_frame_rate(input->format, stream, frame);
        duration = rate.num > 0 && rate.den > 0
                 ? av_rescale_q(1, av_mul_q(av_inv_q(rate), input->stretch), VVI_TIME_BASE) : 1;
    }
    frame->pts = pts;
    frame->duration = duration;
    input->last_pts = pts;
    input->next_pts = pts + duration;
    return 0;
}

AVRational vvi_input_rate(const VviInput *input)
{
    AVStream *stream = input->format->streams[input->video];
    const AVRational rate = av_guess_frame_rate(input->format, stream, NULL);
    const AVRational average = stream->avg_frame_rate;

    /* A film moved to another cadence without being encoded again still has the old rate
       inside its video: the timestamps are right, 1/1000 away */
    if (rate.num > 0 && average.num > 0) {
        const double moved = fabs(av_q2d(average) / av_q2d(rate) - 1);

        if (moved > 0.0008 && moved < 0.0012)
            return average;
    }
    return rate;
}

/* Does the file say that its rate changes? The average is then not the rate
   that its timestamps are made of, nor half of it as with interlaced pictures. */
static int variable(const AVStream *stream)
{
    const double base = av_q2d(stream->r_frame_rate), average = av_q2d(stream->avg_frame_rate);

    if (stream->r_frame_rate.num <= 0 || stream->avg_frame_rate.num <= 0)
        return 0;
    return fabs(base / average - 1) > 0.005 && fabs(base / average - 2) > 0.01;
}

int vvi_input_is_variable(const VviInput *input)
{
    return variable(input->format->streams[input->video]);
}

AVRational vvi_input_base_rate(const VviInput *input)
{
    const AVStream *stream = input->format->streams[input->video];

    return variable(stream) ? stream->r_frame_rate : vvi_input_rate(input);
}

VviFormat vvi_input_format(const VviInput *input, const AVFrame *frame)
{
    AVStream *stream = input->format->streams[input->video];
    VviFormat format = {
        .width = frame->width,
        .height = frame->height,
        .pixels = frame->format,
        .variable_rate = variable(stream),
        .sample_aspect = av_guess_sample_aspect_ratio(input->format, stream, (AVFrame *)frame),
        .color = vvi_color_of(frame),
    };
    const AVRational rate = vvi_input_rate(input);
    const enum AVFieldOrder order = vvi_input_field_order(input);

    format.frame_rate = rate.num > 0 && rate.den > 0 ? av_div_q(rate, input->stretch) : rate;

    /* these formats are the full-range ones, whether the frame says it or not */
    if (frame->format == AV_PIX_FMT_YUVJ420P || frame->format == AV_PIX_FMT_YUVJ422P ||
        frame->format == AV_PIX_FMT_YUVJ444P)
        format.color.range = AVCOL_RANGE_JPEG;
    if (frame->flags & AV_FRAME_FLAG_INTERLACED)
        format.field_order = frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST ? AV_FIELD_TT
                                                                          : AV_FIELD_BB;
    /* a 2:2 picture may come first, and others after it */
    else
        format.field_order = input->fields_reported ? AV_FIELD_PROGRESSIVE : order;
    /* a 2:2 picture says nothing of the others: under a 3:2 pulldown its first field alternates.
       Discs start with the top one. */
    if (!vvi_interlaced(format.field_order) && may_interlace(stream->codecpar))
        format.field_order = AV_FIELD_TT;
    return format;
}

void vvi_input_close(VviInput *input)
{
    vvi_timeline_close(&input->timeline);
    avcodec_free_context(&input->decoder);
    avformat_close_input(&input->format);
}
