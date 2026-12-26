/*
 * encoder.c - video encoding
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>

#include "encoder.h"
#include "../core/pack.h"

/* What an encoder gets when the command line does not say otherwise. Encoders
   that are not listed work too, with their own defaults. */
static const struct EncoderDefaults {
    const char *name;
    const char *crf;
    const char *option, *value;     /* one private option, or NULL */
} known[] = {
    { "libx265", "18", "x265-params", "log-level=error" },
    { "libx264", "18", NULL, NULL },
    { "libx264rgb", "18", NULL, NULL },
    { "libsvtav1", "20", NULL, NULL },
};

/* The encoder like the source, for the codecs worth writing again */
static const struct Similar {
    enum AVCodecID source;
    const char *name;
} similar[] = {
    { AV_CODEC_ID_H264, "libx264" },
    { AV_CODEC_ID_HEVC, "libx265" },
    { AV_CODEC_ID_AV1, "libsvtav1" },
    { AV_CODEC_ID_PRORES, "prores_ks" },
    { AV_CODEC_ID_FFV1, "ffv1" },
};

/* For the other sources, in order of preference. FFV1 is lossless and takes
   what no other does, such as 16 bits. */
static const char *const better[] = { "libx265", "libx264", "libx264rgb", "ffv1" };

#define COUNT(array) (sizeof(array) / sizeof(*(array)))

static const struct EncoderDefaults *defaults_of(const char *name)
{
    static const struct EncoderDefaults none = { 0 };

    for (size_t i = 0; i < COUNT(known); i++)
        if (!strcmp(known[i].name, name))
            return &known[i];
    return &none;
}

/* Does the encoder have this very pixel format? */
static int takes(const AVCodec *codec, enum AVPixelFormat pixels)
{
    const void *configs = NULL;
    const enum AVPixelFormat *list;

    /* no list: the encoder does not say, opening it will */
    if (avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                     &configs, NULL) < 0 || !configs)
        return 1;
    list = configs;
    for (int i = 0; list[i] != AV_PIX_FMT_NONE; i++)
        if (list[i] == pixels)
            return 1;
    return 0;
}

static int has_option(const AVCodec *codec, const char *name)
{
    return codec->priv_class &&
           av_opt_find((void *)&codec->priv_class, name, NULL, 0, AV_OPT_SEARCH_FAKE_OBJ);
}

/* Some containers do not say what they hold: trust them with the codecs made
   for distribution only */
static int fits(const AVOutputFormat *container, enum AVCodecID codec)
{
    int known_answer = avformat_query_codec(container, codec, FF_COMPLIANCE_NORMAL);

    return known_answer > 0 ||
           (known_answer < 0 && (codec == AV_CODEC_ID_H264 || codec == AV_CODEC_ID_HEVC));
}

/* Can this encoder do what is asked, in this container? */
static const AVCodec *usable(const char *name, const VviOptions *options,
                             enum AVPixelFormat pixels, const AVOutputFormat *container)
{
    const AVCodec *codec = avcodec_find_encoder_by_name(name);

    if (!codec || !takes(codec, pixels) || !fits(container, codec->id) ||
        (options->crf && !has_option(codec, "crf")) ||
        (options->preset && !has_option(codec, "preset")))
        return NULL;
    return codec;
}

static const AVCodec *choose(const VviOptions *options, enum AVPixelFormat pixels,
                             enum AVCodecID source, const AVOutputFormat *container)
{
    const AVCodec *codec;

    for (size_t i = 0; i < COUNT(similar); i++)
        if (similar[i].source == source &&
            (codec = usable(similar[i].name, options, pixels, container)))
            return codec;
    for (size_t i = 0; i < COUNT(better); i++)
        if ((codec = usable(better[i], options, pixels, container)))
            return codec;
    return NULL;
}

static int set_option(AVCodecContext *codec, const char *name, const char *value)
{
    int ret = value ? av_opt_set(codec->priv_data, name, value, 0) : 0;

    if (ret < 0)
        fprintf(stderr, "vvi: encoder %s does not accept -%s %s\n",
                codec->codec->name, name, value);
    return ret;
}

static int add_side_data(AVCodecContext *codec, enum AVFrameSideDataType type,
                         const void *value, size_t size)
{
    AVFrameSideData *data = av_frame_side_data_new(&codec->decoded_side_data,
                                                   &codec->nb_decoded_side_data,
                                                   type, size, 0);

    if (!data)
        return AVERROR(ENOMEM);
    memcpy(data->data, value, size);
    return 0;
}

static int describe_colors(AVCodecContext *codec, const VviColor *color)
{
    int ret = 0;

    codec->color_range = color->range;
    codec->color_primaries = color->primaries;
    codec->color_trc = color->transfer;
    codec->colorspace = color->matrix;
    codec->chroma_sample_location = color->chroma_location;
    if (color->has_mastering)
        ret = add_side_data(codec, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA,
                            &color->mastering, sizeof(color->mastering));
    if (ret >= 0 && color->has_light)
        ret = add_side_data(codec, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
                            &color->light, sizeof(color->light));
    return ret;
}

int vvi_encoder_depth(const VviOptions *options, enum AVPixelFormat pixels, int least,
                      enum AVCodecID source, const AVOutputFormat *container)
{
    const char *name = options->video_codec;
    const AVCodec *usual = name ? avcodec_find_encoder_by_name(name)
                                : choose(options, pixels, source, container);

    for (int depth = least; usual && depth <= 16; depth++) {
        enum AVPixelFormat deeper = vvi_pixels_with_depth(pixels, depth);

        if (deeper == AV_PIX_FMT_NONE)
            continue;
        if (takes(usual, deeper))
            return depth;
    }
    return 0;
}

int vvi_encoder_open(VviEncoder *encoder, const VviOptions *options, const VviFormat *format,
                     enum AVCodecID source, const AVOutputFormat *container)
{
    const char *name = options->video_codec;
    const AVCodec *found = name ? avcodec_find_encoder_by_name(name)
                                : choose(options, format->pixels, source, container);
    const struct EncoderDefaults *defaults;
    AVCodecContext *codec;
    int ret;

    if (!found) {
        if (name)
            fprintf(stderr, "vvi: no encoder named %s in this FFmpeg\n", name);
        else
            fprintf(stderr, "vvi: no encoder of this FFmpeg takes %s in %s with these options\n",
                    av_get_pix_fmt_name(format->pixels), container->name);
        return AVERROR_ENCODER_NOT_FOUND;
    }
    if (!takes(found, format->pixels)) {
        fprintf(stderr, "vvi: %s does not take %s, the format of the pictures; "
                "without -c:v, vvi chooses an encoder that does\n",
                found->name, av_get_pix_fmt_name(format->pixels));
        return AVERROR(ENOSYS);
    }
    defaults = defaults_of(found->name);
    codec = encoder->codec = avcodec_alloc_context3(found);
    if (!codec)
        return AVERROR(ENOMEM);

    codec->width = format->width;
    codec->height = format->height;
    codec->pix_fmt = format->pixels;
    ret = describe_colors(codec, &format->color);
    if (ret < 0)
        return ret;

    encoder->time_base = codec->time_base = format->time_base;
    /* MPEG-4 part 2 cannot express the 1/90000 of DVD and transport streams */
    if (found->id == AV_CODEC_ID_MPEG4)
        av_reduce(&codec->time_base.num, &codec->time_base.den,
                  format->time_base.num, format->time_base.den, 65535);
    codec->framerate = format->frame_rate;
    codec->sample_aspect_ratio = format->sample_aspect;
    codec->field_order = format->field_order;

    codec->thread_count = 0;
    codec->flags |= AV_CODEC_FLAG_FRAME_DURATION;
    if (container->flags & AVFMT_GLOBALHEADER)
        codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if ((defaults->option && (ret = set_option(codec, defaults->option, defaults->value)) < 0) ||
        (ret = set_option(codec, "crf", options->crf ? options->crf : defaults->crf)) < 0 ||
        (ret = set_option(codec, "preset", options->preset)) < 0)
        return ret;
    return avcodec_open2(codec, found, NULL);
}

void vvi_encoder_close(VviEncoder *encoder)
{
    avcodec_free_context(&encoder->codec);
}

/* Metadata that changes from picture to picture and that is not written */
static void report_dynamic(VviEncoder *encoder, const AVFrame *picture)
{
    static const struct {
        enum AVFrameSideDataType type;
        const char *name;
    } dynamic[] = {
        { AV_FRAME_DATA_DYNAMIC_HDR_PLUS, "HDR10+" },
        { AV_FRAME_DATA_DOVI_METADATA, "Dolby Vision" },
        { AV_FRAME_DATA_DYNAMIC_HDR_VIVID, "HDR Vivid" },
    };

    if (encoder->dynamic_reported)
        return;
    for (size_t i = 0; i < COUNT(dynamic); i++)
        if (av_frame_get_side_data(picture, dynamic[i].type)) {
            fprintf(stderr, "vvi: warning: the %s metadata is not written, only the base picture is\n",
                    dynamic[i].name);
            encoder->dynamic_reported = 1;
        }
}

int vvi_encoder_send(VviEncoder *encoder, AVFrame *picture)
{
    AVCodecContext *codec = encoder->codec;

    if (!picture)
        return avcodec_send_frame(codec, NULL);

    report_dynamic(encoder, picture);
    picture->duration = av_rescale_q(picture->duration, encoder->time_base, codec->time_base);
    picture->pts = av_rescale_q(picture->pts, encoder->time_base, codec->time_base);
    if (encoder->pictures && picture->pts <= encoder->last_pts)
        picture->pts = encoder->last_pts + 1;
    encoder->last_pts = picture->pts;
    encoder->pictures++;
    /* the encoder chooses the type of each picture, not the source */
    picture->pict_type = AV_PICTURE_TYPE_NONE;
    return avcodec_send_frame(codec, picture);
}

int vvi_encoder_receive(VviEncoder *encoder, AVPacket *packet)
{
    return avcodec_receive_packet(encoder->codec, packet);
}
