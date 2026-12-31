/*
 * container.c - the kind of file the output is
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/avstring.h>
#include <libavutil/error.h>

#include "container.h"

/* By extension, "mkv", or by the name FFmpeg gives it, "matroska" */
static const AVOutputFormat *find(const char *name)
{
    const AVOutputFormat *container;
    char file[64];

    snprintf(file, sizeof(file), "x.%s", name);
    container = av_guess_format(NULL, file, NULL);
    return container ? container : av_guess_format(name, NULL, NULL);
}

const AVOutputFormat *vvi_container(const VviOptions *options)
{
    const AVOutputFormat *container;

    if (options->container)
        return find(options->container);
    container = av_guess_format(NULL, options->output, NULL);
    return container ? container : find("matroska");
}

int vvi_container_extension(const char *name, char *extension, size_t size)
{
    const AVOutputFormat *container = find(name);
    const char *known = container ? container->extensions : NULL;

    if (!container)
        return AVERROR_MUXER_NOT_FOUND;
    /* what was typed when it is one, "m2ts", or else the usual one */
    if (!known || av_match_name(name, known))
        av_strlcpy(extension, name, size);
    else
        av_strlcpy(extension, known, FFMIN(size, strcspn(known, ",") + 1));
    return 0;
}

int vvi_container_fits(const AVOutputFormat *container, enum AVCodecID codec)
{
    const int answer = avformat_query_codec(container, codec, FF_COMPLIANCE_NORMAL);

    static const enum AVCodecID broadcast[] = {
        AV_CODEC_ID_MPEG1VIDEO, AV_CODEC_ID_MPEG2VIDEO, AV_CODEC_ID_MPEG4, AV_CODEC_ID_H264,
        AV_CODEC_ID_HEVC, AV_CODEC_ID_VC1,
        AV_CODEC_ID_MP2, AV_CODEC_ID_MP3, AV_CODEC_ID_AAC, AV_CODEC_ID_AC3, AV_CODEC_ID_EAC3,
        AV_CODEC_ID_DTS, AV_CODEC_ID_TRUEHD, AV_CODEC_ID_OPUS, AV_CODEC_ID_S302M,
        AV_CODEC_ID_DVB_SUBTITLE, AV_CODEC_ID_DVB_TELETEXT, AV_CODEC_ID_HDMV_PGS_SUBTITLE,
    };
    unsigned tag;

    /* AVI has names for a few layouts of raw pictures only, and takes the others without a
       word: nothing reads them back */
    if (codec == AV_CODEC_ID_RAWVIDEO && !strcmp(container->name, "avi"))
        return 0;
    /* Matroska also holds what AVI has a name for, v210 for example, without saying it */
    if (!strcmp(container->name, "matroska") &&
        av_codec_get_tag2(container->codec_tag, codec, &tag))
        return 1;
    /* transport streams do not say, and take anything: what they have no name for cannot be
       read back. Another container that does not say is taken not to hold it. */
    if (answer < 0 && !strcmp(container->name, "mpegts"))
        for (size_t i = 0; i < sizeof(broadcast) / sizeof(*broadcast); i++)
            if (broadcast[i] == codec)
                return 1;
    return answer > 0;
}

int vvi_codec_is_lossless(enum AVCodecID codec)
{
    const AVCodecDescriptor *descriptor = avcodec_descriptor_get(codec);

    return descriptor && (descriptor->props & AV_CODEC_PROP_LOSSLESS) &&
           !(descriptor->props & AV_CODEC_PROP_LOSSY);
}

int vvi_interlaced(enum AVFieldOrder order)
{
    return order != AV_FIELD_UNKNOWN && order != AV_FIELD_PROGRESSIVE;
}

/* WebM only says that there are fields, not which one is first */
int vvi_container_says_fields(const AVOutputFormat *container)
{
    static const char *const names[] = { "matroska", "mov", "mp4", "yuv4mpegpipe" };

    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (!strcmp(container->name, names[i]))
            return 1;
    return 0;
}

int vvi_codec_says_fields(enum AVCodecID codec)
{
    switch (codec) {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_VC1:
    case AV_CODEC_ID_FFV1:
    case AV_CODEC_ID_PRORES:
    case AV_CODEC_ID_DNXHD:
    case AV_CODEC_ID_DVVIDEO:
        return 1;
    default:
        return 0;
    }
}

int vvi_says_full_range(const AVOutputFormat *container, enum AVCodecID codec)
{
    switch (codec) {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_AV1:
    case AV_CODEC_ID_VP9:
    case AV_CODEC_ID_MJPEG:
        return 1;
    /* always read as limited, whatever the container says */
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_PRORES:
    case AV_CODEC_ID_DNXHD:
        return 0;
    default:
        return !strcmp(container->name, "matroska") || !strcmp(container->name, "webm") ||
               !strcmp(container->name, "yuv4mpegpipe");
    }
}

/* Matroska and MP4 describe the pictures in detail */
static int describes(const AVOutputFormat *container)
{
    static const char *const names[] = { "matroska", "webm", "mov", "mp4" };

    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (!strcmp(container->name, names[i]))
            return 1;
    return 0;
}

int vvi_mpeg2_has_aspect(AVRational aspect)
{
    return !av_cmp_q(aspect, (AVRational){ 4, 3 }) || !av_cmp_q(aspect, (AVRational){ 16, 9 }) ||
           !av_cmp_q(aspect, (AVRational){ 221, 100 });
}

int vvi_says_aspect(const AVOutputFormat *container, enum AVCodecID codec, AVRational aspect)
{
    if (describes(container) || !strcmp(container->name, "avi") ||
        !strcmp(container->name, "nut"))
        return 1;
    return codec == AV_CODEC_ID_H264 || codec == AV_CODEC_ID_HEVC ||
           (codec == AV_CODEC_ID_MPEG2VIDEO && vvi_mpeg2_has_aspect(aspect));
}

int vvi_container_hides(const AVOutputFormat *container)
{
    return describes(container);
}

int vvi_says_primaries(const AVOutputFormat *container, enum AVCodecID codec)
{
    switch (codec) {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_AV1:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_PRORES:
        return 1;
    default:
        return describes(container);
    }
}
