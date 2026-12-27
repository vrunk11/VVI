/*
 * sound_reader.c - decoded sound that stays with its timestamps
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>

#include "sound_reader.h"

/* In seconds. Beyond the first, the source has a hole or a repetition. Below the
   second, it is the rounding of the timestamps. */
#define HOLE 0.1
#define ROUNDING 0.0015

/* The distance to the timestamps is averaged over this many seconds, and made up
   for in as many: the change of pitch stays far below what can be heard */
#define SMOOTH 1.0
#define FASTEST 0.005

#define BLOCK 4096

struct VviSoundReader {
    AVRational stretch;
    AVRational time_base;       /* of the packets */
    AVCodecContext *decoder;
    AVFrame *decoded;
    /* what is wanted */
    AVChannelLayout layout;
    enum AVSampleFormat format;
    int rate;
    /* the resampler, and what it was opened for */
    SwrContext *resampler;
    AVChannelLayout source_layout;
    enum AVSampleFormat source_format;
    int source_rate;
    int made_rate;              /* the rate the resampler believes it makes */
    AVAudioFifo *ready;
    int64_t next;               /* time of the first sample that is ready */
    double origin;              /* time where the resampler started */
    int64_t made;               /* samples it has made since */
    double behind;              /* average distance to the timestamps, in seconds */
    int started, correcting, ended;
};

/* Channels without names get the usual ones for their number */
static int name_channels(AVChannelLayout *layout)
{
    if (layout->order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(layout, layout->nb_channels);
    return av_channel_layout_check(layout) ? 0 : AVERROR(EINVAL);
}

static int open_decoder(VviSoundReader *reader, const AVStream *stream)
{
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    int ret;

    if (!codec)
        return AVERROR_DECODER_NOT_FOUND;
    reader->decoder = avcodec_alloc_context3(codec);
    if (!reader->decoder)
        return AVERROR(ENOMEM);
    if ((ret = avcodec_parameters_to_context(reader->decoder, stream->codecpar)) < 0)
        return ret;
    reader->decoder->pkt_timebase = stream->time_base;
    if ((ret = avcodec_open2(reader->decoder, codec, NULL)) < 0)
        return ret;
    if (reader->decoder->sample_rate <= 0 || reader->decoder->ch_layout.nb_channels <= 0)
        return AVERROR_INVALIDDATA;
    return name_channels(&reader->decoder->ch_layout);
}

VviSoundReader *vvi_sound_reader_new(const AVStream *stream, AVRational stretch)
{
    VviSoundReader *reader = av_mallocz(sizeof(*reader));

    if (!reader)
        return NULL;
    reader->stretch = stretch;
    reader->time_base = stream->time_base;
    reader->decoded = av_frame_alloc();
    if (!reader->decoded || open_decoder(reader, stream) < 0) {
        vvi_sound_reader_free(reader);
        return NULL;
    }
    return reader;
}

void vvi_sound_reader_free(VviSoundReader *reader)
{
    if (!reader)
        return;
    avcodec_free_context(&reader->decoder);
    av_frame_free(&reader->decoded);
    swr_free(&reader->resampler);
    av_channel_layout_uninit(&reader->layout);
    av_channel_layout_uninit(&reader->source_layout);
    av_audio_fifo_free(reader->ready);
    av_free(reader);
}

const AVCodecContext *vvi_sound_reader_source(const VviSoundReader *reader)
{
    return reader->decoder;
}

int vvi_sound_reader_open(VviSoundReader *reader, const AVChannelLayout *layout,
                          enum AVSampleFormat format, int rate)
{
    const int ret = av_channel_layout_copy(&reader->layout, layout);

    if (ret < 0)
        return ret;
    reader->format = format;
    reader->rate = rate;
    reader->ready = av_audio_fifo_alloc(format, layout->nb_channels, BLOCK);
    return reader->ready ? 0 : AVERROR(ENOMEM);
}

/* Resamples `count` samples, or empties the resampler when samples is NULL */
static int resample(VviSoundReader *reader, const uint8_t **samples, int count)
{
    const int room = swr_get_out_samples(reader->resampler, count);
    uint8_t **out = NULL;
    int ret;

    if (room <= 0)
        return room;
    ret = av_samples_alloc_array_and_samples(&out, NULL, reader->layout.nb_channels, room,
                                             reader->format, 0);
    if (ret < 0)
        return ret;
    ret = swr_convert(reader->resampler, out, room, samples, count);
    if (ret > 0) {
        reader->made += ret;
        ret = av_audio_fifo_write(reader->ready, (void **)out, ret);
    }
    av_freep(&out[0]);
    av_freep(&out);
    return FFMIN(ret, 0);
}

/* What the resampler still holds comes out */
static int close_resampler(VviSoundReader *reader)
{
    const int ret = reader->resampler ? resample(reader, NULL, 0) : 0;

    swr_free(&reader->resampler);
    return ret;
}

static int open_resampler(VviSoundReader *reader, const AVFrame *frame)
{
    /* only the ratio of the two rates counts */
    const AVRational ratio = av_mul_q(reader->stretch,
                                      (AVRational){ reader->rate, frame->sample_rate });
    int ret = av_channel_layout_copy(&reader->source_layout, &frame->ch_layout);

    if (ret < 0 || (ret = name_channels(&reader->source_layout)) < 0)
        return ret;
    reader->source_rate = frame->sample_rate;
    reader->source_format = frame->format;
    reader->made_rate = ratio.num;
    ret = swr_alloc_set_opts2(&reader->resampler, &reader->layout, reader->format, ratio.num,
                              &reader->source_layout, frame->format, ratio.den, 0, NULL);
    if (ret < 0)
        return ret;
    /* 64-bit inside, and a long filter that keeps the high frequencies */
    av_opt_set_sample_fmt(reader->resampler, "internal_sample_fmt", AV_SAMPLE_FMT_DBLP, 0);
    av_opt_set_int(reader->resampler, "filter_size", 64, 0);
    av_opt_set_double(reader->resampler, "cutoff", 0.98, 0);
    return swr_init(reader->resampler);
}

static int same_source(const VviSoundReader *reader, const AVFrame *frame)
{
    return reader->resampler && reader->source_rate == frame->sample_rate &&
           reader->source_format == (enum AVSampleFormat)frame->format &&
           (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC
                ? reader->source_layout.nb_channels == frame->ch_layout.nb_channels
                : !av_channel_layout_compare(&reader->source_layout, &frame->ch_layout));
}

static int fill_hole(VviSoundReader *reader, int64_t samples)
{
    const int channels = reader->layout.nb_channels;
    uint8_t **silence = NULL;
    int ret = av_samples_alloc_array_and_samples(&silence, NULL, channels, BLOCK,
                                                 reader->format, 0);

    if (ret < 0)
        return ret;
    av_samples_set_silence(silence, 0, BLOCK, channels, reader->format);
    while (ret >= 0 && samples > 0) {
        const int count = (int)FFMIN(samples, BLOCK);

        ret = av_audio_fifo_write(reader->ready, (void **)silence, count);
        samples -= count;
    }
    av_freep(&silence[0]);
    av_freep(&silence);
    return FFMIN(ret, 0);
}

/* Starts or restarts the sound at this time, in samples */
static int restart(VviSoundReader *reader, const AVFrame *frame, double time)
{
    int ret = close_resampler(reader);

    if (ret < 0)
        return ret;
    if (!reader->started) {
        reader->next = llrint(time);
        reader->started = 1;
    } else {
        const int64_t end = reader->next + av_audio_fifo_size(reader->ready);

        if ((ret = fill_hole(reader, llrint(time) - end)) < 0)
            return ret;
        time = FFMAX(time, (double)end);
    }
    reader->origin = time;
    reader->made = 0;
    reader->behind = 0;
    reader->correcting = 0;
    return open_resampler(reader, frame);
}

/* Moves the sound gently towards the timestamps, `distance` seconds away */
static int correct(VviSoundReader *reader, double distance, double length)
{
    double speed;

    reader->behind += (distance - reader->behind) * FFMIN(length / SMOOTH, 1);
    /* sound that is right is not touched */
    if (!reader->correcting && fabs(reader->behind) < ROUNDING)
        return 0;
    reader->correcting = 1;
    speed = av_clipd(reader->behind / SMOOTH, -FASTEST, FASTEST);
    /* set again with each frame, before this distance ends */
    return swr_set_compensation(reader->resampler, (int)lrint(speed * 10 * reader->rate),
                                10 * reader->rate);
}

static int take_frame(VviSoundReader *reader, const AVFrame *frame)
{
    /* where this frame comes if nothing is done */
    const double expected = reader->resampler
        ? reader->origin + reader->made + swr_get_delay(reader->resampler, reader->made_rate) : 0;
    double time = expected;
    int ret = 0;

    if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
        time = frame->best_effort_timestamp * av_q2d(reader->time_base) *
               av_q2d(reader->stretch) * reader->rate;
    if (reader->started && time < expected - HOLE * reader->rate)
        return 0;       /* this time already has its sound */
    if (!reader->started || time > expected + HOLE * reader->rate)
        ret = restart(reader, frame, time);
    else if (!same_source(reader, frame))
        ret = restart(reader, frame, expected);
    else
        ret = correct(reader, (time - expected) / reader->rate,
                      (double)frame->nb_samples / frame->sample_rate);
    if (ret < 0)
        return ret;
    return resample(reader, (const uint8_t **)frame->extended_data, frame->nb_samples);
}

int vvi_sound_reader_send(VviSoundReader *reader, const AVPacket *packet)
{
    int ret;

    if (reader->ended)
        return AVERROR_EOF;
    ret = avcodec_send_packet(reader->decoder, packet);
    while (ret >= 0 && (ret = avcodec_receive_frame(reader->decoder, reader->decoded)) >= 0) {
        ret = take_frame(reader, reader->decoded);
        av_frame_unref(reader->decoded);
        if (ret < 0)
            return ret;
    }
    if (ret == AVERROR(ENOMEM))
        return ret;
    /* anything else is a damaged packet: its time is filled when the next one comes */
    if (packet)
        return 0;
    reader->ended = 1;
    return close_resampler(reader);
}

int vvi_sound_reader_receive(VviSoundReader *reader, AVFrame *frame, int count)
{
    const int left = av_audio_fifo_size(reader->ready);
    int ret;

    if (left < count && !reader->ended)
        return AVERROR(EAGAIN);
    if (!left)
        return AVERROR_EOF;
    frame->nb_samples = FFMIN(left, count);
    frame->format = reader->format;
    frame->sample_rate = reader->rate;
    if ((ret = av_channel_layout_copy(&frame->ch_layout, &reader->layout)) < 0 ||
        (ret = av_frame_get_buffer(frame, 0)) < 0 ||
        (ret = av_audio_fifo_read(reader->ready, (void **)frame->extended_data,
                                  frame->nb_samples)) < 0)
        return ret;
    frame->pts = reader->next;
    reader->next += frame->nb_samples;
    return 0;
}
