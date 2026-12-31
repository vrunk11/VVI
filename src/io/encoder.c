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

#include "container.h"
#include "encoder.h"
#include "pixels.h"
#include "../core/pack.h"

/* What an encoder gets when the command line does not say otherwise. Encoders
   that are not listed work too, with their own defaults. */
static const struct EncoderDefaults {
    const char *name;
    const char *crf;
    const char *option, *value;     /* one private option, or NULL */
    const char *lossless;           /* value of `option` that loses nothing, or NULL */
} known[] = {
    { "libx265", "18", "x265-params", "log-level=error",
      "log-level=error:lossless=1" },
    { "libx264", "18", "qp", NULL, "0" },
    { "libx264rgb", "18", "qp", NULL, "0" },
    { "libsvtav1", "20", NULL, NULL, NULL },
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

/* The pixel formats of the encoder, up to AV_PIX_FMT_NONE; NULL: it does not say which,
   opening it will */
static const enum AVPixelFormat *formats_of(const AVCodec *codec)
{
    const void *configs = NULL;

    return avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs,
                                        NULL) < 0 ? NULL : configs;
}

/* Does the encoder have this very pixel format? */
static int takes(const AVCodec *codec, enum AVPixelFormat pixels)
{
    const enum AVPixelFormat *list = formats_of(codec);

    for (int i = 0; list && list[i] != AV_PIX_FMT_NONE; i++)
        if (list[i] == pixels)
            return 1;
    return !list;
}

static int has_alpha(enum AVPixelFormat pixels)
{
    return !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_ALPHA);
}

/* FFmpeg says that libx265 takes alpha, most libraries were built without it */
static int opens(const AVCodec *codec, enum AVPixelFormat pixels)
{
    AVCodecContext *trial = avcodec_alloc_context3(codec);
    const int level = av_log_get_level();
    int ret;

    if (!trial)
        return 0;
    trial->width = trial->height = 128;
    trial->pix_fmt = pixels;
    trial->time_base = (AVRational){ 1, 25 };
    av_log_set_level(AV_LOG_QUIET);
    ret = avcodec_open2(trial, codec, NULL);
    av_log_set_level(level);
    avcodec_free_context(&trial);
    return ret >= 0;
}

VviMatch vvi_encoder_match(const AVCodec *codec, enum AVPixelFormat pixels)
{
    const enum AVPixelFormat *list = formats_of(codec);
    enum AVPixelFormat others[128];
    VviMatch match;
    size_t count = 0;

    if (!list)
        return (VviMatch){ .pixels = pixels };
    match = vvi_closest_pixels(pixels, list);
    if (match.pixels == AV_PIX_FMT_NONE || !has_alpha(match.pixels) ||
        opens(codec, match.pixels))
        return match;
    for (int i = 0; list[i] != AV_PIX_FMT_NONE && count + 1 < COUNT(others); i++)
        if (!has_alpha(list[i]))
            others[count++] = list[i];
    others[count] = AV_PIX_FMT_NONE;
    return vvi_closest_pixels(pixels, others);
}

static int has_option(const AVCodec *codec, const char *name)
{
    return codec->priv_class &&
           av_opt_find((void *)&codec->priv_class, name, NULL, 0, AV_OPT_SEARCH_FAKE_OBJ);
}

/* Can this encoder do what is asked, in this container? */
static const AVCodec *usable(const char *name, const VviOptions *options,
                             const AVOutputFormat *container)
{
    const AVCodec *codec = avcodec_find_encoder_by_name(name);

    if (!codec || !vvi_container_fits(container, codec->id) ||
        (options->crf && !has_option(codec, "crf")) ||
        (options->preset && !has_option(codec, "preset")))
        return NULL;
    return codec;
}

/* Keeps the first of the encoders that change the pictures the least */
static void consider(VviEncoderChoice *best, const AVCodec *codec, enum AVPixelFormat pixels)
{
    const VviMatch match = codec ? vvi_encoder_match(codec, pixels) :
                                   (VviMatch){ .pixels = AV_PIX_FMT_NONE };

    if (match.pixels != AV_PIX_FMT_NONE &&
        (!best->codec || vvi_match_compare(&match, &best->match) < 0))
        *best = (VviEncoderChoice){ codec, match };
}

/* Can it hold pictures of this size, and say by itself that they are interlaced? Those that code
   blocks of pixels need whole samples of chroma, in each field. */
static int suits_playback(const AVCodec *codec, enum AVPixelFormat pixels, const VviSource *source)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(pixels);
    const int lines = (source->interlaced ? 2 : 1) << layout->log2_chroma_h;

    return codec->id == AV_CODEC_ID_FFV1 ||
           (!(source->width % (1 << layout->log2_chroma_w)) && !(source->height % lines) &&
            (!source->interlaced || vvi_encoder_says_fields(codec)));
}

/* Among those that lose nothing of the pictures they get, the one that changes them the least
   to begin with: where FFV1 has the depth and HEVC does not, it is FFV1 */
static VviEncoderChoice choose_lossless(const VviOptions *asked, enum AVPixelFormat pixels,
                                        const VviSource *source, const AVOutputFormat *container)
{
    static const char *const lossless[] = { "ffv1", "libx265", "libx264", "libx264rgb" };
    static const char *const playback[] = { "libx264", "libx265", "ffv1" };
    const VviOptions options = { 0 };
    const AVCodec *codec = vvi_codec_is_lossless(source->codec) ?
                           avcodec_find_encoder(source->codec) : NULL;
    VviEncoderChoice best = { 0 };

    if (codec)
        consider(&best, usable(codec->name, &options, container), pixels);
    for (size_t i = 0; asked->playback && i < COUNT(playback); i++) {
        codec = usable(playback[i], &options, container);
        if (codec && suits_playback(codec, pixels, source))
            consider(&best, codec, pixels);
    }
    for (size_t i = 0; i < COUNT(lossless); i++)
        consider(&best, usable(lossless[i], &options, container), pixels);
    /* last, the samples themselves, where the container has a name for their layout */
    if (!strcmp(container->name, "matroska") && avcodec_pix_fmt_to_codec_tag(pixels))
        consider(&best, usable("rawvideo", &options, container), pixels);
    return best;
}

VviEncoderChoice vvi_encoder_choose(const VviOptions *options, enum AVPixelFormat pixels,
                                    const VviSource *source, const AVOutputFormat *container)
{
    VviEncoderChoice best = { 0 };
    const AVCodec *codec;

    if (options->video_codec) {
        consider(&best, avcodec_find_encoder_by_name(options->video_codec), pixels);
        return best;
    }
    if (options->lossless)
        return choose_lossless(options, pixels, source, container);
    /* a lossless source stays in its own codec: v210 gives v210 */
    if (vvi_codec_is_lossless(source->codec) && (codec = avcodec_find_encoder(source->codec)))
        consider(&best, usable(codec->name, options, container), pixels);
    for (size_t i = 0; i < COUNT(similar); i++)
        if (similar[i].source == source->codec)
            consider(&best, usable(similar[i].name, options, container), pixels);
    for (size_t i = 0; i < COUNT(better); i++)
        consider(&best, usable(better[i], options, container), pixels);
    return best;
}

const char *vvi_encoder_lossy(enum AVPixelFormat pixels, const VviSource *source,
                              const AVOutputFormat *container)
{
    /* only those that lose something have it */
    const VviOptions options = { .crf = VVI_CRF_HIGHEST };
    const VviEncoderChoice best = vvi_encoder_choose(&options, pixels, source, container);

    return best.codec ? best.codec->name : NULL;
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

int vvi_encoder_says_fields(const AVCodec *encoder)
{
    static const char *const names[] = {
        "libx264", "mpeg2video", "mpeg4", "ffv1", "prores", "prores_aw", "prores_ks", "dnxhd",
    };

    for (size_t i = 0; i < COUNT(names); i++)
        if (!strcmp(encoder->name, names[i]))
            return 1;
    return 0;
}

int vvi_encoder_open(VviEncoder *encoder, const VviOptions *options, const VviFormat *format,
                     enum AVCodecID source, const AVOutputFormat *container)
{
    const char *name = options->video_codec;
    const VviSource like = { source, format->width, format->height,
                             vvi_interlaced(format->field_order) };
    const AVCodec *found = name ? avcodec_find_encoder_by_name(name)
                                : vvi_encoder_choose(options, format->pixels, &like,
                                                     container).codec;
    const int quick = options->playback && options->lossless;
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

    codec->time_base = VVI_TIME_BASE;
    /* some containers have no timestamps, only a rate */
    if (!(container->flags & AVFMT_VARIABLE_FPS) && format->frame_rate.num > 0)
        codec->time_base = av_inv_q(format->frame_rate);
    /* MPEG-4 part 2 has 16 bits for it */
    else if (found->id == AV_CODEC_ID_MPEG4)
        codec->time_base = (AVRational){ 1, 60000 };
    codec->framerate = format->frame_rate;
    codec->sample_aspect_ratio = format->sample_aspect;
    codec->field_order = format->field_order;
    /* the lines of each field together, and the stream says so */
    if (vvi_interlaced(format->field_order) && vvi_encoder_says_fields(found))
        codec->flags |= AV_CODEC_FLAG_INTERLACED_DCT | AV_CODEC_FLAG_INTERLACED_ME;

    codec->thread_count = 0;
    codec->flags |= AV_CODEC_FLAG_FRAME_DURATION;
    if (container->flags & AVFMT_GLOBALHEADER)
        codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if ((defaults->option &&
         (ret = set_option(codec, defaults->option, options->lossless && defaults->lossless ?
                           defaults->lossless : defaults->value)) < 0) ||
        (!options->lossless &&
         (ret = set_option(codec, "crf", options->crf ? options->crf : defaults->crf)) < 0) ||
        (ret = set_option(codec, "preset", quick && defaults->lossless ? "ultrafast" :
                                                                         options->preset)) < 0)
        return ret;
    if ((ret = avcodec_open2(codec, found, NULL)) < 0)
        return ret;
    encoder->thread = vvi_codec_thread_new(codec);
    return encoder->thread ? 0 : AVERROR(ENOMEM);
}

void vvi_encoder_close(VviEncoder *encoder)
{
    vvi_codec_thread_free(encoder->thread);
    encoder->thread = NULL;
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
            fprintf(stderr, "vvi: warning: the %s metadata is not written, only the base "
                    "picture is\n",
                    dynamic[i].name);
            encoder->dynamic_reported = 1;
        }
}

int vvi_encoder_send(VviEncoder *encoder, AVFrame *picture)
{
    AVCodecContext *codec = encoder->codec;

    if (!picture)
        return vvi_codec_thread_send(encoder->thread, NULL);

    report_dynamic(encoder, picture);
    picture->duration = av_rescale_q(picture->duration, VVI_TIME_BASE, codec->time_base);
    picture->pts = av_rescale_q(picture->pts, VVI_TIME_BASE, codec->time_base);
    if (encoder->pictures && picture->pts <= encoder->last_pts)
        picture->pts = encoder->last_pts + 1;
    encoder->last_pts = picture->pts;
    encoder->pictures++;
    /* the encoder chooses the type of each picture, not the source */
    picture->pict_type = AV_PICTURE_TYPE_NONE;
    return vvi_codec_thread_send(encoder->thread, picture);
}

int vvi_encoder_receive(VviEncoder *encoder, AVPacket *packet)
{
    return vvi_codec_thread_receive(encoder->thread, packet);
}
