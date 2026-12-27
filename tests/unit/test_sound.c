/*
 * test_sound.c - sound made longer or moved keeps its shape and its place
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <libavutil/channel_layout.h>
#include <libavutil/common.h>
#include <libavutil/intfloat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mathematics.h>

#include "../../src/io/sound.h"
#include "../../src/io/sound_reader.h"
#include "check.h"

#define RATE 48000
#define PACKET 1024
#define PACKETS 200
#define HOLE_FROM 80            /* packets the source has lost */
#define HOLE_TO 100
#define FREQUENCY 1000.0
#define PI 3.14159265358979323846

/* A tone, whose phase depends on the time only */
static double tone(double seconds)
{
    return 0.5 * sin(2 * PI * FREQUENCY * seconds);
}

typedef struct Heard {
    float *samples;             /* first channel, from time 0 on */
    int64_t end;
    int touching;               /* each frame starts where the last one ends */
    int channels;
} Heard;

/* Decodes what comes out of the sound */
static int collect(VviSound *sound, AVCodecContext *decoder, Heard *heard, int64_t room)
{
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    int ret;

    CHECK(packet && frame);
    while ((ret = vvi_sound_receive(sound, packet)) >= 0) {
        /* the last one only completes the header */
        if (!packet->size) {
            av_packet_unref(packet);
            continue;
        }
        CHECK(avcodec_send_packet(decoder, packet) >= 0);
        CHECK(avcodec_receive_frame(decoder, frame) >= 0);
        CHECK(frame->format == AV_SAMPLE_FMT_S32);
        if (packet->pts != heard->end)
            heard->touching = 0;
        CHECK(packet->pts + frame->nb_samples <= room);
        for (int i = 0; i < frame->nb_samples; i++)
            heard->samples[packet->pts + i] =
                (float)(((int32_t *)frame->data[0])[i * frame->ch_layout.nb_channels] /
                        2147483648.0);
        heard->channels = frame->ch_layout.nb_channels;
        heard->end = packet->pts + frame->nb_samples;
        av_packet_unref(packet);
    }
    CHECK(ret == AVERROR(EAGAIN) || ret == AVERROR_EOF);
    av_frame_free(&frame);
    av_packet_free(&packet);
    return 0;
}

/* The same sound with packets a little further apart or closer than they last, as in a
   file whose cadence was changed, to be read as it is */
static int check_moved(AVRational moved, AVRational unit)
{
    const int packets = 1400;       /* 30 seconds */
    const int64_t length = av_rescale(packets * (int64_t)PACKET, moved.num, moved.den);
    const int64_t room = length + 10 * PACKET;
    AVFormatContext *file = avformat_alloc_context();
    AVStream *stream = avformat_new_stream(file, NULL);
    AVCodecParameters *parameters = stream->codecpar;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    float *samples = calloc(room, sizeof(*samples));
    const double step = 2 * cos(2 * PI * FREQUENCY / RATE);
    double roughest = 0, farthest = 0;
    int64_t end = 0;
    VviSoundReader *reader;

    CHECK(packet && frame && samples);
    stream->time_base = unit;
    parameters->codec_type = AVMEDIA_TYPE_AUDIO;
    parameters->codec_id = AV_CODEC_ID_PCM_F32LE;
    parameters->format = AV_SAMPLE_FMT_FLT;
    parameters->sample_rate = RATE;
    parameters->bits_per_coded_sample = 32;
    parameters->block_align = 4;
    av_channel_layout_default(&parameters->ch_layout, 1);
    CHECK(reader = vvi_sound_reader_new(stream, (AVRational){ 1, 1 }));
    CHECK(vvi_sound_reader_open(reader, &mono, AV_SAMPLE_FMT_FLT, RATE) == 0);
    for (int i = 0; i <= packets; i++) {
        const int64_t place = av_rescale(i * (int64_t)PACKET, moved.num, moved.den);

        if (i < packets) {
            CHECK(av_new_packet(packet, PACKET * 4) >= 0);
            packet->pts = packet->dts = av_rescale_q(place, (AVRational){ 1, RATE }, unit);
            for (int k = 0; k < PACKET; k++)
                AV_WL32(packet->data + 4 * k,
                        av_float2int((float)tone((i * PACKET + k) / (double)RATE)));
        }
        CHECK(vvi_sound_reader_send(reader, i < packets ? packet : NULL) == 0);
        av_packet_unref(packet);
        while (vvi_sound_reader_receive(reader, frame, 64) == 0) {
            CHECK(frame->pts == end && end + frame->nb_samples <= room);
            memcpy(samples + end, frame->data[0], frame->nb_samples * sizeof(*samples));
            end += frame->nb_samples;
            av_frame_unref(frame);
        }
        /* never far from the timestamps, but for the packet the resampler holds */
        if (i > 1 && i < packets)
            farthest = FFMAX(farthest, fabs((double)(place + PACKET - end) / RATE));
    }
    CHECK(vvi_sound_reader_receive(reader, frame, 64) == AVERROR_EOF);
    /* a cut or a silence would break the wave; it is smooth when each sample follows
       from the two before. The resampler starts when it is first needed, which is
       felt once by 3/1000 of the wave; a cut is 40 times that. */
    for (int64_t i = 200; i < end - 200; i++)
        roughest = FFMAX(roughest, fabs(samples[i] - step * samples[i - 1] + samples[i - 2]));
    fprintf(stderr, "packets moved by %d/%d: at most %.1f ms away, %.1f at the end, rough by "
            "%.5f\n", moved.num, moved.den, farthest * 1000, (end - length) * 1000.0 / RATE,
            roughest);
    CHECK(farthest < 0.008 && llabs(end - length) < RATE / 200 && roughest < 0.002);
    /* sound that needs nothing is left as it is */
    for (int64_t i = 0; moved.num == moved.den && i < end; i++)
        CHECK(samples[i] == (float)tone(i / (double)RATE));

    vvi_sound_reader_free(reader);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avformat_free_context(file);
    free(samples);
    return 0;
}

/* A lossless sound stays in its codec where it can, any other becomes FLAC */
static int check_codec(enum AVCodecID source, int channels, enum AVCodecID expected)
{
    AVFormatContext *file = avformat_alloc_context();
    AVStream *stream = avformat_new_stream(file, NULL);
    VviSound *sound;

    stream->time_base = (AVRational){ 1, 1000 };
    stream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    stream->codecpar->codec_id = source;
    stream->codecpar->sample_rate = RATE;
    av_channel_layout_default(&stream->codecpar->ch_layout, channels);
    /* as discs have it: the surround speakers are on the sides */
    if (channels == 6)
        stream->codecpar->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_5POINT1;
    sound = vvi_sound_new(stream, (AVRational){ 1, 1 },
                          av_guess_format("matroska", NULL, NULL), NULL);
    CHECK(sound);
    if (vvi_sound_codec(sound)->codec_id != expected) {
        fprintf(stderr, "%s in %d channels becomes %s\n", avcodec_get_name(source), channels,
                avcodec_get_name(vvi_sound_codec(sound)->codec_id));
        return 1;
    }
    vvi_sound_free(sound);
    avformat_free_context(file);
    return 0;
}

static int check(int channels, AVRational stretch, int hole)
{
    const AVOutputFormat *matroska = av_guess_format("matroska", NULL, NULL);
    const double grow = av_q2d(stretch);
    const int64_t length = (int64_t)(PACKETS * PACKET * grow);
    AVFormatContext *file = avformat_alloc_context();
    AVStream *stream = avformat_new_stream(file, NULL);
    AVCodecParameters *parameters = stream->codecpar;
    AVPacket *packet = av_packet_alloc();
    AVCodecContext *decoder;
    Heard heard = { calloc(length + 2 * PACKET, sizeof(float)), 0, 1, 0 };
    VviSound *sound;
    double worst = 0, loudest = 0;

    stream->time_base = (AVRational){ 1, 90000 };
    parameters->codec_type = AVMEDIA_TYPE_AUDIO;
    parameters->codec_id = AV_CODEC_ID_PCM_S16LE;
    parameters->format = AV_SAMPLE_FMT_S16;
    parameters->sample_rate = RATE;
    parameters->bits_per_coded_sample = 16;
    av_channel_layout_default(&parameters->ch_layout, channels);
    parameters->block_align = 2 * channels;
    CHECK(sound = vvi_sound_new(stream, stretch, matroska, "flac"));
    CHECK(vvi_sound_codec(sound)->codec_id == AV_CODEC_ID_FLAC);
    CHECK(vvi_sound_codec(sound)->bits_per_raw_sample == 24);

    decoder = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_FLAC));
    CHECK(decoder && avcodec_parameters_from_context(parameters, vvi_sound_codec(sound)) >= 0);
    CHECK(avcodec_parameters_to_context(decoder, parameters) >= 0);
    CHECK(avcodec_open2(decoder, NULL, NULL) >= 0);

    for (int i = 0; i < PACKETS; i++) {
        if (hole && i >= HOLE_FROM && i < HOLE_TO)
            continue;
        CHECK(av_new_packet(packet, PACKET * channels * 2) >= 0);
        packet->pts = packet->dts = av_rescale(i * (int64_t)PACKET, 90000, RATE);
        for (int k = 0; k < PACKET * channels; k++)
            AV_WL16(packet->data + 2 * k,
                    (uint16_t)lrint(32767 * tone((i * PACKET + k / channels) / (double)RATE)));
        CHECK(vvi_sound_send(sound, packet) == 0);
        av_packet_unref(packet);
        CHECK(collect(sound, decoder, &heard, length + 2 * PACKET) == 0);
    }
    CHECK(vvi_sound_send(sound, NULL) == 0);
    CHECK(collect(sound, decoder, &heard, length + 2 * PACKET) == 0);

    /* as long as the pictures, without a hole, every channel there */
    CHECK(heard.touching && heard.channels == channels);
    CHECK(llabs(heard.end - length) <= 64);
    for (int64_t i = 200; i < length - 200; i++) {
        const double source = i / grow;         /* the sample of the source heard here */
        const double from = HOLE_FROM * PACKET, to = HOLE_TO * PACKET;

        if (hole && source > from - 200 && source < to + 200) {
            if (source > from + 200 && source < to - 200)
                loudest = FFMAX(loudest, fabs(heard.samples[i]));
            continue;
        }
        worst = FFMAX(worst, fabs(heard.samples[i] - tone(source / RATE)));
    }
    /* half a step of the 16-bit source, and a hair; timestamps in 1/90000 place
       what follows a hole within a sample */
    if (worst > (hole ? 0.05 : 0.00004) || loudest > 0) {
        fprintf(stderr, "%d channels, times %d/%d: off by %g, %g in the hole\n", channels,
                stretch.num, stretch.den, worst, loudest);
        return 1;
    }
    vvi_sound_free(sound);
    avcodec_free_context(&decoder);
    av_packet_free(&packet);
    avformat_free_context(file);
    free(heard.samples);
    return 0;
}

int main(void)
{
    CHECK(check(2, (AVRational){ 1001, 1000 }, 0) == 0);
    CHECK(check(2, (AVRational){ 1000, 1001 }, 0) == 0);
    CHECK(check(6, (AVRational){ 25, 24 }, 0) == 0);
    CHECK(check(8, (AVRational){ 1001, 960 }, 0) == 0);
    CHECK(check(1, (AVRational){ 1001, 1000 }, 1) == 0);
    CHECK(check_codec(AV_CODEC_ID_TRUEHD, 6, AV_CODEC_ID_TRUEHD) == 0);
    /* the encoder stops at 5.1 */
    CHECK(check_codec(AV_CODEC_ID_TRUEHD, 8, AV_CODEC_ID_FLAC) == 0);
    CHECK(check_codec(AV_CODEC_ID_PCM_S24LE, 2, AV_CODEC_ID_PCM_S24LE) == 0);
    CHECK(check_codec(AV_CODEC_ID_AC3, 6, AV_CODEC_ID_FLAC) == 0);
    /* in the units of Matroska, transport streams and MP4 */
    CHECK(check_moved((AVRational){ 1, 1 }, (AVRational){ 1, 1000 }) == 0);
    CHECK(check_moved((AVRational){ 1001, 1000 }, (AVRational){ 1, 1000 }) == 0);
    CHECK(check_moved((AVRational){ 1000, 1001 }, (AVRational){ 1, 90000 }) == 0);
    CHECK(check_moved((AVRational){ 1001, 1000 }, (AVRational){ 1, RATE }) == 0);
    return 0;
}
