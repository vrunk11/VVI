/*
 * output.c - writing the encoded video and the copied streams
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include "output.h"

/* Copied packets kept while the first picture is not yet decoded */
#define HELD_MAX 4096

static int copy_stream(VviOutput *output, const AVStream *from, int index)
{
    enum AVMediaType type = from->codecpar->codec_type;
    AVStream *to;
    int ret;

    if (type != AVMEDIA_TYPE_AUDIO && type != AVMEDIA_TYPE_SUBTITLE &&
        type != AVMEDIA_TYPE_ATTACHMENT)
        return 0;
    if (avformat_query_codec(output->format->oformat, from->codecpar->codec_id,
                             FF_COMPLIANCE_NORMAL) == 0) {
        fprintf(stderr, "vvi: warning: stream %d (%s) is not copied, %s cannot hold it\n",
                index, avcodec_get_name(from->codecpar->codec_id),
                output->format->oformat->name);
        return 0;
    }
    to = avformat_new_stream(output->format, NULL);
    if (!to)
        return AVERROR(ENOMEM);
    ret = avcodec_parameters_copy(to->codecpar, from->codecpar);
    if (ret < 0)
        return ret;
    to->codecpar->codec_tag = 0;
    to->time_base = from->time_base;
    to->disposition = from->disposition;
    av_dict_copy(&to->metadata, from->metadata, 0);
    output->map[index] = to->index;
    return 0;
}

static int copy_chapters(VviOutput *output, const VviInput *input)
{
    const AVFormatContext *from = input->format;
    AVFormatContext *to = output->format;

    if (!from->nb_chapters)
        return 0;
    to->chapters = av_calloc(from->nb_chapters, sizeof(*to->chapters));
    if (!to->chapters)
        return AVERROR(ENOMEM);
    for (unsigned i = 0; i < from->nb_chapters; i++) {
        const AVChapter *source = from->chapters[i];
        AVChapter *chapter = av_mallocz(sizeof(*chapter));
        int64_t shift = av_rescale_q(input->start, AV_TIME_BASE_Q, source->time_base);

        if (!chapter)
            return AVERROR(ENOMEM);
        chapter->id = source->id;
        chapter->time_base = source->time_base;
        chapter->start = source->start - shift;
        chapter->end = source->end - shift;
        av_dict_copy(&chapter->metadata, source->metadata, 0);
        to->chapters[to->nb_chapters++] = chapter;
    }
    return 0;
}

int vvi_output_open(VviOutput *output, const VviInput *input, const VviOptions *options)
{
    const AVFormatContext *from = input->format;
    int ret;

    output->input = input;
    output->options = options;
    ret = avformat_alloc_output_context2(&output->format, NULL, NULL, options->output);
    if (ret < 0)
        return ret;

    /* TrueHD in MP4 is standard, but libavformat still calls it experimental */
    output->format->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;

    output->map_size = from->nb_streams;
    output->map = av_malloc_array(output->map_size, sizeof(*output->map));
    output->held = av_calloc(HELD_MAX, sizeof(*output->held));
    output->packet = av_packet_alloc();
    if (!output->map || !output->held || !output->packet)
        return AVERROR(ENOMEM);

    for (int i = 0; i < output->map_size; i++) {
        output->map[i] = -1;
        if (i == input->video) {
            output->video = avformat_new_stream(output->format, NULL);
            if (!output->video)
                return AVERROR(ENOMEM);
            output->map[i] = output->video->index;
        } else if ((ret = copy_stream(output, from->streams[i], i)) < 0) {
            return ret;
        }
    }
    output->last_dts = av_malloc_array(output->format->nb_streams, sizeof(*output->last_dts));
    if (!output->last_dts)
        return AVERROR(ENOMEM);
    for (unsigned i = 0; i < output->format->nb_streams; i++)
        output->last_dts[i] = AV_NOPTS_VALUE;

    av_dict_copy(&output->format->metadata, from->metadata, 0);
    return copy_chapters(output, input);
}

/* Writes a packet whose timestamps are in the time base `from` */
static int write_packet(VviOutput *output, AVPacket *packet, int stream, AVRational from)
{
    AVStream *to = output->format->streams[stream];
    int step = output->format->oformat->flags & AVFMT_TS_NONSTRICT ? 0 : 1;

    packet->stream_index = stream;
    packet->pos = -1;
    av_packet_rescale_ts(packet, from, to->time_base);

    /* Muxers refuse timestamps that go backwards, as broken sources have. Equal
       ones are fine where the format allows them: TrueHD packets are shorter
       than Matroska's millisecond, pushing each one forward would slow the sound. */
    if (packet->dts == AV_NOPTS_VALUE)
        packet->dts = packet->pts;
    if (packet->dts != AV_NOPTS_VALUE && output->last_dts[stream] != AV_NOPTS_VALUE &&
        packet->dts < output->last_dts[stream] + step) {
        packet->dts = output->last_dts[stream] + step;
        if (packet->pts != AV_NOPTS_VALUE && packet->pts < packet->dts)
            packet->pts = packet->dts;
    }
    output->last_dts[stream] = packet->dts;
    return av_interleaved_write_frame(output->format, packet);
}

static int write_copy(VviOutput *output, AVPacket *packet)
{
    const VviInput *input = output->input;
    AVStream *source = input->format->streams[packet->stream_index];
    int64_t shift = av_rescale_q(input->start, AV_TIME_BASE_Q, source->time_base);

    if (packet->pts != AV_NOPTS_VALUE)
        packet->pts -= shift;
    if (packet->dts != AV_NOPTS_VALUE)
        packet->dts -= shift;
    return write_packet(output, packet, output->map[packet->stream_index], source->time_base);
}

int vvi_output_copy(VviOutput *output, AVPacket *packet)
{
    /* Some inputs add streams while being read: those are not in the map */
    if (packet->stream_index >= output->map_size || output->map[packet->stream_index] < 0)
        return 0;
    if (output->header_written)
        return write_copy(output, packet);

    if (output->held_count == HELD_MAX) {
        fputs("vvi: no video picture could be decoded\n", stderr);
        return AVERROR_INVALIDDATA;
    }
    output->held[output->held_count] = av_packet_clone(packet);
    if (!output->held[output->held_count])
        return AVERROR(ENOMEM);
    output->held_count++;
    return 0;
}

static int write_header(VviOutput *output)
{
    int ret;

    if (!(output->format->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&output->format->pb, output->options->output, AVIO_FLAG_WRITE);
        if (ret < 0)
            return ret;
        output->created = 1;
    }
    ret = avformat_write_header(output->format, NULL);
    if (ret < 0)
        return ret;
    output->header_written = 1;

    for (int i = 0; i < output->held_count; i++) {
        ret = write_copy(output, output->held[i]);
        av_packet_free(&output->held[i]);
        if (ret < 0)
            return ret;
    }
    output->held_count = 0;
    return 0;
}

/* How to show the pictures: rotation, 3D, 360 degrees */
static int copy_presentation(AVCodecParameters *to, const AVCodecParameters *from)
{
    static const enum AVPacketSideDataType types[] = {
        AV_PKT_DATA_DISPLAYMATRIX, AV_PKT_DATA_STEREO3D, AV_PKT_DATA_SPHERICAL,
    };

    for (size_t i = 0; i < sizeof(types) / sizeof(*types); i++) {
        const AVPacketSideData *data = av_packet_side_data_get(from->coded_side_data,
                                                               from->nb_coded_side_data, types[i]);
        AVPacketSideData *copy;

        if (!data)
            continue;
        copy = av_packet_side_data_new(&to->coded_side_data, &to->nb_coded_side_data,
                                       types[i], data->size, 0);
        if (!copy)
            return AVERROR(ENOMEM);
        memcpy(copy->data, data->data, data->size);
    }
    return 0;
}

static enum AVCodecID source_codec(const VviOutput *output)
{
    return output->input->format->streams[output->input->video]->codecpar->codec_id;
}

int vvi_output_depth(const VviOutput *output, enum AVPixelFormat pixels, int least)
{
    return vvi_encoder_depth(output->options, pixels, least, source_codec(output),
                             output->format->oformat);
}

/* Opens the encoder and describes what it makes to the container */
static int start_video(VviOutput *output, const VviFormat *format)
{
    const AVOutputFormat *container = output->format->oformat;
    const AVStream *source = output->input->format->streams[output->input->video];
    AVStream *video = output->video;
    const AVCodecContext *codec;
    int ret = vvi_encoder_open(&output->encoder, output->options, format,
                               source_codec(output), container);

    if (ret < 0)
        return ret;
    codec = output->encoder.codec;
    ret = avcodec_parameters_from_context(video->codecpar, codec);
    if (ret < 0)
        return ret;
    video->codecpar->field_order = format->field_order;
    ret = copy_presentation(video->codecpar, source->codecpar);
    if (ret < 0)
        return ret;
    video->time_base = codec->time_base;
    video->avg_frame_rate = codec->framerate;
    video->sample_aspect_ratio = codec->sample_aspect_ratio;
    video->disposition = source->disposition;
    av_dict_copy(&video->metadata, source->metadata, 0);
    /* players of Apple expect this tag for HEVC in MP4 and MOV */
    if (codec->codec_id == AV_CODEC_ID_HEVC &&
        (!strcmp(container->name, "mp4") || !strcmp(container->name, "mov")))
        video->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    return 0;
}

/* Encodes a picture (NULL drains the encoder) and writes what comes out */
static int encode(VviOutput *output, AVFrame *picture)
{
    int ret = vvi_encoder_send(&output->encoder, picture);

    while (ret >= 0) {
        ret = vvi_encoder_receive(&output->encoder, output->packet);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret >= 0)
            ret = write_packet(output, output->packet, output->video->index,
                               output->encoder.codec->time_base);
    }
    return ret;
}

int vvi_output_start(VviOutput *output, const VviFormat *format, double delay)
{
    int ret = start_video(output, format);

    /* the muxer waits that much longer for the pictures before it writes the sound */
    output->format->max_interleave_delta += (int64_t)(delay * AV_TIME_BASE);
    return ret < 0 ? ret : write_header(output);
}

int vvi_output_picture(VviOutput *output, AVFrame *picture)
{
    return encode(output, picture);
}

int vvi_output_finish(VviOutput *output)
{
    int ret;

    if (!output->header_written) {
        fputs("vvi: no video picture could be decoded\n", stderr);
        return AVERROR_INVALIDDATA;
    }
    ret = encode(output, NULL);
    if (ret < 0)
        return ret;
    return av_write_trailer(output->format);
}

void vvi_output_close(VviOutput *output)
{
    for (int i = 0; i < output->held_count; i++)
        av_packet_free(&output->held[i]);
    av_freep(&output->held);
    av_freep(&output->map);
    av_freep(&output->last_dts);
    av_packet_free(&output->packet);
    vvi_encoder_close(&output->encoder);
    if (output->format) {
        if (!(output->format->oformat->flags & AVFMT_NOFILE))
            avio_closep(&output->format->pb);
        avformat_free_context(output->format);
        output->format = NULL;
    }
}
