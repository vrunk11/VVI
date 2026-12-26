/*
 * output.c - encoding and writing
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>

#include "io.h"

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

/* The source's format when the encoder takes it, the closest one otherwise */
static enum AVPixelFormat encoder_format(const AVCodec *codec, enum AVPixelFormat source)
{
    const enum AVPixelFormat *list = NULL;
    const void *configs = NULL;

    if (avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                     &configs, NULL) < 0 || !configs)
        return source;
    list = configs;
    for (int i = 0; list[i] != AV_PIX_FMT_NONE; i++)
        if (list[i] == source)
            return source;
    return avcodec_find_best_pix_fmt_of_list(list, source, 0, NULL);
}

static int depth(enum AVPixelFormat format)
{
    const AVPixFmtDescriptor *description = av_pix_fmt_desc_get(format);

    return description ? description->comp[0].depth : 8;
}

static int set_option(AVCodecContext *encoder, const char *name, const char *value)
{
    int ret = av_opt_set(encoder->priv_data, name, value, 0);

    if (ret < 0)
        fprintf(stderr, "vvi: encoder %s does not accept -%s %s\n",
                encoder->codec->name, name, value);
    return ret;
}

/* Picture layout to announce in the output, so that players still deinterlace */
static enum AVFieldOrder field_order(const VviInput *input, const AVFrame *frame)
{
    if (frame->flags & AV_FRAME_FLAG_INTERLACED)
        return frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST ? AV_FIELD_TT : AV_FIELD_BB;
    return input->decoder->field_order;
}

static int open_encoder(VviOutput *output, const VviInput *input,
                        const VviOptions *options, const AVFrame *frame)
{
    const char *name = options->video_codec ? options->video_codec : "libx265";
    const AVCodec *codec = avcodec_find_encoder_by_name(name);
    AVStream *source = input->format->streams[input->video];
    AVCodecContext *encoder;
    const char *crf = options->crf;
    int ret;

    if (!codec) {
        fprintf(stderr, "vvi: no encoder named %s in this FFmpeg\n", name);
        return AVERROR_ENCODER_NOT_FOUND;
    }
    encoder = output->encoder = avcodec_alloc_context3(codec);
    if (!encoder)
        return AVERROR(ENOMEM);

    encoder->width = frame->width;
    encoder->height = frame->height;
    encoder->pix_fmt = encoder_format(codec, frame->format);
    /* losing bits is visible on HDR: never do it silently */
    if (depth(encoder->pix_fmt) < depth(frame->format))
        fprintf(stderr, "vvi: warning: this %s only takes %d bits, the %d-bit source is reduced\n",
                name, depth(encoder->pix_fmt), depth(frame->format));
    encoder->time_base = source->time_base;
    /* MPEG-4 part 2 cannot express the 1/90000 of DVD and transport streams */
    if (codec->id == AV_CODEC_ID_MPEG4)
        av_reduce(&encoder->time_base.num, &encoder->time_base.den,
                  source->time_base.num, source->time_base.den, 65535);
    encoder->framerate = av_guess_frame_rate(input->format, source, NULL);
    encoder->sample_aspect_ratio = av_guess_sample_aspect_ratio(input->format, source,
                                                                (AVFrame *)frame);
    encoder->color_range = frame->color_range;
    encoder->color_primaries = frame->color_primaries;
    encoder->color_trc = frame->color_trc;
    encoder->colorspace = frame->colorspace;
    encoder->chroma_sample_location = frame->chroma_location;
    encoder->field_order = field_order(input, frame);
    encoder->thread_count = 0;
    encoder->flags |= AV_CODEC_FLAG_FRAME_DURATION;
    if (output->format->oformat->flags & AVFMT_GLOBALHEADER)
        encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    /* HDR10 mastering display and light levels go to the encoder */
    for (int i = 0; i < frame->nb_side_data; i++) {
        const AVFrameSideData *data = frame->side_data[i];
        if (data->type == AV_FRAME_DATA_MASTERING_DISPLAY_METADATA ||
            data->type == AV_FRAME_DATA_CONTENT_LIGHT_LEVEL)
            av_frame_side_data_clone(&encoder->decoded_side_data,
                                     &encoder->nb_decoded_side_data, data, 0);
    }

    if (!crf && (!strcmp(name, "libx264") || !strcmp(name, "libx265")))
        crf = "18";
    if (!strcmp(name, "libx265"))
        av_opt_set(encoder->priv_data, "x265-params", "log-level=error", 0);
    if (crf && (ret = set_option(encoder, "crf", crf)) < 0)
        return ret;
    if (options->preset && (ret = set_option(encoder, "preset", options->preset)) < 0)
        return ret;

    ret = avcodec_open2(encoder, codec, NULL);
    if (ret < 0)
        return ret;
    ret = avcodec_parameters_from_context(output->video->codecpar, encoder);
    if (ret < 0)
        return ret;
    output->video->codecpar->field_order = encoder->field_order;

    output->video->time_base = encoder->time_base;
    output->video->avg_frame_rate = encoder->framerate;
    output->video->sample_aspect_ratio = encoder->sample_aspect_ratio;
    output->video->disposition = source->disposition;
    av_dict_copy(&output->video->metadata, source->metadata, 0);
    /* players of Apple expect this tag for HEVC in MP4 and MOV */
    if (codec->id == AV_CODEC_ID_HEVC &&
        (!strcmp(output->format->oformat->name, "mp4") ||
         !strcmp(output->format->oformat->name, "mov")))
        output->video->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    return 0;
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

static int write_copy(VviOutput *output, const VviInput *input, AVPacket *packet)
{
    AVStream *source = input->format->streams[packet->stream_index];
    int64_t shift = av_rescale_q(input->start, AV_TIME_BASE_Q, source->time_base);

    if (packet->pts != AV_NOPTS_VALUE)
        packet->pts -= shift;
    if (packet->dts != AV_NOPTS_VALUE)
        packet->dts -= shift;
    return write_packet(output, packet, output->map[packet->stream_index], source->time_base);
}

int vvi_output_copy(VviOutput *output, const VviInput *input, AVPacket *packet)
{
    /* Some inputs add streams while being read: those are not in the map */
    if (packet->stream_index >= output->map_size || output->map[packet->stream_index] < 0)
        return 0;
    if (output->header_written)
        return write_copy(output, input, packet);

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

static int write_header(VviOutput *output, const VviInput *input, const VviOptions *options)
{
    int ret;

    if (!(output->format->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&output->format->pb, options->output, AVIO_FLAG_WRITE);
        if (ret < 0)
            return ret;
        output->created = 1;
    }
    ret = avformat_write_header(output->format, NULL);
    if (ret < 0)
        return ret;
    output->header_written = 1;

    for (int i = 0; i < output->held_count; i++) {
        ret = write_copy(output, input, output->held[i]);
        av_packet_free(&output->held[i]);
        if (ret < 0)
            return ret;
    }
    output->held_count = 0;
    return 0;
}

/* Sends a picture to the encoder (NULL drains it) and writes what comes out */
static int encode(VviOutput *output, const AVFrame *frame)
{
    int ret = avcodec_send_frame(output->encoder, frame);

    if (ret < 0)
        return ret;
    for (;;) {
        ret = avcodec_receive_packet(output->encoder, output->packet);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret < 0)
            return ret;
        ret = write_packet(output, output->packet, output->video->index,
                           output->encoder->time_base);
        if (ret < 0)
            return ret;
    }
}

/* Brings a picture to the size and format the encoder was opened with */
static int convert(VviOutput *output, AVFrame *frame)
{
    AVCodecContext *encoder = output->encoder;
    AVFrame *to;
    int ret;

    if (frame->width == encoder->width && frame->height == encoder->height &&
        frame->format == encoder->pix_fmt)
        return 0;

    if (!output->converted && !(output->converted = av_frame_alloc()))
        return AVERROR(ENOMEM);
    to = output->converted;
    av_frame_unref(to);
    to->width = encoder->width;
    to->height = encoder->height;
    to->format = encoder->pix_fmt;
    ret = av_frame_get_buffer(to, 0);
    if (ret < 0)
        return ret;

    output->scaler = sws_getCachedContext(output->scaler,
        frame->width, frame->height, frame->format,
        to->width, to->height, to->format,
        SWS_BICUBIC | SWS_ACCURATE_RND, NULL, NULL, NULL);
    if (!output->scaler)
        return AVERROR(EINVAL);
    sws_scale(output->scaler, (const uint8_t *const *)frame->data, frame->linesize,
              0, frame->height, to->data, to->linesize);
    ret = av_frame_copy_props(to, frame);
    if (ret < 0)
        return ret;
    av_frame_unref(frame);
    av_frame_move_ref(frame, to);
    return 0;
}

int vvi_output_picture(VviOutput *output, const VviInput *input,
                       const VviOptions *options, AVFrame *frame)
{
    int ret;

    if (!output->encoder) {
        ret = open_encoder(output, input, options, frame);
        if (ret < 0)
            return ret;
        ret = write_header(output, input, options);
        if (ret < 0)
            return ret;
    }
    ret = convert(output, frame);
    if (ret < 0)
        return ret;

    {
        AVRational from = input->format->streams[input->video]->time_base;

        frame->duration = av_rescale_q(frame->duration, from, output->encoder->time_base);
        frame->pts = av_rescale_q(frame->pts, from, output->encoder->time_base);
    }
    if (output->pictures && frame->pts <= output->last_picture_pts)
        frame->pts = output->last_picture_pts + 1;
    output->last_picture_pts = frame->pts;
    /* the encoder chooses the type of each picture, not the source */
    frame->pict_type = AV_PICTURE_TYPE_NONE;
    output->pictures++;
    return encode(output, frame);
}

int vvi_output_finish(VviOutput *output)
{
    int ret;

    if (!output->encoder) {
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
    av_frame_free(&output->converted);
    sws_freeContext(output->scaler);
    avcodec_free_context(&output->encoder);
    if (output->format) {
        if (!(output->format->oformat->flags & AVFMT_NOFILE))
            avio_closep(&output->format->pb);
        avformat_free_context(output->format);
        output->format = NULL;
    }
}
