/*
 * sound.c - sound encoded again to follow a change of cadence
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdlib.h>
#include <string.h>

#include <libavutil/channel_layout.h>
#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>

#include "container.h"
#include "sound.h"
#include "sound_reader.h"
#include "vvi/transcode.h"

/* Samples in a frame when the encoder does not care */
#define USUAL_FRAME 1024

struct VviSound {
    VviSoundReader *reader;
    AVCodecContext *encoder;
    int has_loss;
    int drained;
};

/* The best first; those that lose something only when they are asked for */
static const struct Candidate {
    enum AVCodecID codec;
    int lossless;
    int most_bits;              /* per second, when it is not; for each channel in AAC */
} candidates[] = {
    { AV_CODEC_ID_FLAC, 1, 0 },
    { AV_CODEC_ID_ALAC, 1, 0 },
    { AV_CODEC_ID_S302M, 1, 0 },
    { AV_CODEC_ID_AC3,  0, 640000 },
    { AV_CODEC_ID_AAC,  0, 256000 },
};

static const void *supported(const AVCodec *codec, enum AVCodecConfig config, int *count)
{
    const void *list = NULL;

    *count = 0;
    if (avcodec_get_supported_config(NULL, codec, config, 0, &list, count) < 0)
        return NULL;
    return list;
}

/* The deepest format of the encoder */
static enum AVSampleFormat best_format(const AVCodec *codec)
{
    int count;
    const enum AVSampleFormat *list = supported(codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, &count);
    enum AVSampleFormat best = list && count ? list[0] : AV_SAMPLE_FMT_S16;

    for (int i = 1; i < count; i++)
        if (av_get_bytes_per_sample(list[i]) > av_get_bytes_per_sample(best))
            best = list[i];
    return best;
}

/* 47952 Hz is 48000 moved to another cadence, back to it */
static int usual_rate(int rate)
{
    static const int usual[] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };

    for (size_t i = 0; i < sizeof(usual) / sizeof(*usual); i++)
        if (abs(rate - usual[i]) <= usual[i] / 900)
            return usual[i];
    return rate;
}

/* The nearest rate of the encoder that is not lower, or else its highest */
static int best_rate(const AVCodec *codec, int rate)
{
    int count, best = 0;
    const int *list = supported(codec, AV_CODEC_CONFIG_SAMPLE_RATE, &count);

    if (!list || !count)
        return rate;
    for (int i = 0; i < count; i++)
        if (!best || (best < rate ? list[i] > best : list[i] >= rate && list[i] < best))
            best = list[i];
    return best;
}

/* The smallest layout of the encoder that has every channel of the source */
static int best_layout(const AVCodec *codec, const AVChannelLayout *source, AVChannelLayout *best)
{
    int count;
    const AVChannelLayout *list = supported(codec, AV_CODEC_CONFIG_CHANNEL_LAYOUT, &count);
    const AVChannelLayout *found = NULL;

    if (!list || !count)
        return av_channel_layout_copy(best, source);
    for (int i = 0; i < count; i++) {
        int complete = 1;

        if (!av_channel_layout_compare(&list[i], source))
            return av_channel_layout_copy(best, source);
        for (int k = 0; k < source->nb_channels; k++)
            if (av_channel_layout_index_from_channel(&list[i],
                    av_channel_layout_channel_from_index(source, k)) < 0)
                complete = 0;
        if (complete && (!found || list[i].nb_channels < found->nb_channels))
            found = &list[i];
    }
    return found ? av_channel_layout_copy(best, found) : AVERROR(ENOSYS);
}

/* Some containers do not say what they hold: they have AC-3, on every disc and
   broadcast, but a lossless one would be read by nothing */
static int holds(const AVOutputFormat *container, const struct Candidate *candidate)
{
    const int answer = avformat_query_codec(container, candidate->codec, FF_COMPLIANCE_NORMAL);

    /* it says yes, then refuses when the file starts */
    if (candidate->codec == AV_CODEC_ID_FLAC && !strcmp(container->name, "mov"))
        return 0;
    /* made for transport streams, which do not know it by name either */
    if (candidate->codec == AV_CODEC_ID_S302M)
        return !strcmp(container->name, "mpegts");
    return candidate->lossless ? answer == 1 : answer != 0;
}

static int open_encoder(VviSound *sound, const struct Candidate *candidate,
                        const AVOutputFormat *container)
{
    const AVCodecContext *source = vvi_sound_reader_source(sound->reader);
    const AVCodec *codec = avcodec_find_encoder(candidate->codec);
    AVCodecContext *encoder;
    int ret;

    if (!codec || !holds(container, candidate))
        return AVERROR_ENCODER_NOT_FOUND;
    encoder = sound->encoder = avcodec_alloc_context3(codec);
    if (!encoder)
        return AVERROR(ENOMEM);
    encoder->sample_fmt = best_format(codec);
    encoder->sample_rate = best_rate(codec, usual_rate(source->sample_rate));
    /* fewer samples would be a loss */
    if (candidate->lossless && encoder->sample_rate < usual_rate(source->sample_rate))
        return AVERROR(ENOSYS);
    /* SMPTE 302M goes by pairs */
    if (candidate->codec == AV_CODEC_ID_S302M && source->ch_layout.nb_channels % 2)
        return AVERROR(ENOSYS);
    if ((ret = best_layout(codec, &source->ch_layout, &encoder->ch_layout)) < 0)
        return ret;
    encoder->time_base = (AVRational){ 1, encoder->sample_rate };
    /* the one for TrueHD is still called experimental */
    encoder->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    if (candidate->lossless && !av_get_exact_bits_per_sample(codec->id) &&
        av_get_bytes_per_sample(encoder->sample_fmt) == 4)
        encoder->bits_per_raw_sample = 24;
    if (!candidate->lossless)
        encoder->bit_rate = candidate->codec == AV_CODEC_ID_AC3 ? candidate->most_bits :
                            candidate->most_bits * (int64_t)encoder->ch_layout.nb_channels;
    if (container->flags & AVFMT_GLOBALHEADER)
        encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if ((ret = avcodec_open2(encoder, codec, NULL)) < 0)
        return ret;
    sound->has_loss = !candidate->lossless;
    return 0;
}

/* Opens an encoder, and the reader for what it takes */
static int try_encoder(VviSound *sound, const struct Candidate *candidate,
                       const AVOutputFormat *container)
{
    int ret = open_encoder(sound, candidate, container);

    if (ret >= 0)
        ret = vvi_sound_reader_open(sound->reader, &sound->encoder->ch_layout,
                                    sound->encoder->sample_fmt, sound->encoder->sample_rate);
    if (ret < 0)
        avcodec_free_context(&sound->encoder);
    return ret;
}

int vvi_audio_codec_valid(const char *name)
{
    if (!strcmp(name, "copy"))
        return 1;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(*candidates); i++)
        if (!strcmp(name, avcodec_get_name(candidates[i].codec)))
            return 1;
    return 0;
}

VviSound *vvi_sound_new(const AVStream *stream, AVRational stretch,
                        const AVOutputFormat *container, const char *codec)
{
    const enum AVCodecID source = stream->codecpar->codec_id;
    VviSound *sound = av_mallocz(sizeof(*sound));

    if (!sound)
        return NULL;
    sound->reader = vvi_sound_reader_new(stream, stretch);
    if (!sound->reader)
        goto fail;
    /* a lossless source stays in its own codec */
    if (!codec && vvi_codec_is_lossless(source)) {
        const int deep = vvi_sound_reader_source(sound->reader)->sample_fmt != AV_SAMPLE_FMT_S16;

        if (try_encoder(sound, &(struct Candidate){ source, 1, 0 }, container) >= 0)
            return sound;
        /* the samples of discs are only laid out in another way than in files */
        if ((source == AV_CODEC_ID_PCM_BLURAY || source == AV_CODEC_ID_PCM_DVD) &&
            try_encoder(sound, &(struct Candidate){ deep ? AV_CODEC_ID_PCM_S24LE :
                                                    AV_CODEC_ID_PCM_S16LE, 1, 0 },
                        container) >= 0)
            return sound;
    }
    for (size_t i = 0; i < sizeof(candidates) / sizeof(*candidates); i++) {
        if (codec && !strcmp(codec, VVI_SOUND_LOSSY) ? candidates[i].lossless :
            codec ? strcmp(codec, avcodec_get_name(candidates[i].codec)) != 0 :
                    !candidates[i].lossless)
            continue;
        if (try_encoder(sound, &candidates[i], container) >= 0)
            return sound;
    }
fail:
    vvi_sound_free(sound);
    return NULL;
}

void vvi_sound_free(VviSound *sound)
{
    if (!sound)
        return;
    vvi_sound_reader_free(sound->reader);
    avcodec_free_context(&sound->encoder);
    av_free(sound);
}

const AVCodecContext *vvi_sound_codec(const VviSound *sound)
{
    return sound->encoder;
}

int vvi_sound_has_loss(const VviSound *sound)
{
    return sound->has_loss;
}

int vvi_sound_send(VviSound *sound, const AVPacket *packet)
{
    return vvi_sound_reader_send(sound->reader, packet);
}

/* Gives the next samples to the encoder */
static int encode_next(VviSound *sound)
{
    AVCodecContext *encoder = sound->encoder;
    AVFrame *frame = av_frame_alloc();
    int ret;

    if (!frame)
        return AVERROR(ENOMEM);
    ret = vvi_sound_reader_receive(sound->reader, frame,
                                   encoder->frame_size > 0 ? encoder->frame_size : USUAL_FRAME);
    if (ret == AVERROR_EOF) {
        sound->drained = 1;
        ret = avcodec_send_frame(encoder, NULL);
    } else if (ret >= 0) {
        ret = avcodec_send_frame(encoder, frame);
    }
    av_frame_free(&frame);
    return ret;
}

int vvi_sound_receive(VviSound *sound, AVPacket *packet)
{
    int ret;

    while ((ret = avcodec_receive_packet(sound->encoder, packet)) == AVERROR(EAGAIN) &&
           !sound->drained)
        if ((ret = encode_next(sound)) < 0)
            break;
    return ret;
}
