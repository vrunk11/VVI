/*
 * test_follow.c - pictures, sound, subtitles and chapters follow a change of cadence
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>

#include "unit/check.h"
#include "vvi/transcode.h"

#define SIDE 64
#define PICTURES 240            /* 10 seconds */
#define RATE 48000
#define LINE 8                  /* second of the subtitle that is followed */
#define BURST 5                 /* second from which there is sound */

enum { VIDEO, AUDIO, SUBTITLE, STREAMS };

static int write_packet(AVFormatContext *file, int stream, const void *data, int size,
                        int64_t pts, int64_t duration, AVRational unit)
{
    AVPacket *packet = av_packet_alloc();

    CHECK(packet && av_new_packet(packet, size) >= 0);
    memcpy(packet->data, data, size);
    packet->stream_index = stream;
    packet->pts = packet->dts = pts;
    packet->duration = duration;
    packet->flags = AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(packet, unit, file->streams[stream]->time_base);
    CHECK(av_interleaved_write_frame(file, packet) >= 0);
    av_packet_free(&packet);
    return 0;
}

/* One frame of a compressed sound; all that matters is when it is */
static int write_sound(AVFormatContext *file, AVCodecContext *encoder, int64_t pts)
{
    AVFrame *frame = av_frame_alloc();
    AVPacket *packet = av_packet_alloc();

    CHECK(frame && packet);
    frame->nb_samples = encoder->frame_size;
    frame->format = encoder->sample_fmt;
    frame->sample_rate = RATE;
    frame->pts = pts;
    CHECK(av_channel_layout_copy(&frame->ch_layout, &encoder->ch_layout) >= 0);
    CHECK(av_frame_get_buffer(frame, 0) >= 0);
    for (int i = 0; i < frame->nb_samples; i++)
        ((int16_t *)frame->data[0])[i] = (int16_t)((pts + i) * 7919);
    CHECK(avcodec_send_frame(encoder, frame) >= 0);
    while (avcodec_receive_packet(encoder, packet) >= 0) {
        CHECK(!write_packet(file, AUDIO, packet->data, packet->size, pts, packet->duration,
                            (AVRational){ 1, RATE }));
        av_packet_unref(packet);
    }
    av_frame_free(&frame);
    av_packet_free(&packet);
    return 0;
}

/* 24 grey pictures per second, silence then a loud sound, two lines of
   subtitles, two chapters */
static int make_source(const char *path, enum AVCodecID audio)
{
    static uint8_t picture[SIDE * SIDE * 3 / 2];
    static int16_t samples[RATE / 24];
    AVFormatContext *file = NULL;
    AVCodecParameters *p;
    AVCodecContext *encoder = NULL;
    int64_t sent = 0;

    CHECK(avformat_alloc_output_context2(&file, NULL, "matroska", path) >= 0);
    for (int i = 0; i < STREAMS; i++)
        CHECK(avformat_new_stream(file, NULL));
    p = file->streams[VIDEO]->codecpar;
    p->codec_type = AVMEDIA_TYPE_VIDEO;
    p->codec_id = AV_CODEC_ID_RAWVIDEO;
    p->codec_tag = MKTAG('I', '4', '2', '0');
    p->format = AV_PIX_FMT_YUV420P;
    p->width = p->height = SIDE;
    file->streams[VIDEO]->avg_frame_rate = (AVRational){ 24, 1 };
    p = file->streams[AUDIO]->codecpar;
    p->codec_type = AVMEDIA_TYPE_AUDIO;
    p->codec_id = audio;
    p->format = AV_SAMPLE_FMT_S16;
    p->sample_rate = RATE;
    p->bits_per_coded_sample = audio == AV_CODEC_ID_PCM_S16LE ? 16 : 0;
    if (audio != AV_CODEC_ID_PCM_S16LE) {
        encoder = avcodec_alloc_context3(avcodec_find_encoder(audio));
        CHECK(encoder);
        encoder->sample_fmt = AV_SAMPLE_FMT_S16;
        encoder->sample_rate = RATE;
        encoder->bit_rate = 128000;
        av_channel_layout_default(&encoder->ch_layout, 1);
        CHECK(avcodec_open2(encoder, NULL, NULL) >= 0);
    }
    av_channel_layout_default(&p->ch_layout, 1);
    p = file->streams[SUBTITLE]->codecpar;
    p->codec_type = AVMEDIA_TYPE_SUBTITLE;
    p->codec_id = AV_CODEC_ID_SUBRIP;

    file->chapters = av_calloc(2, sizeof(*file->chapters));
    CHECK(file->chapters);
    for (int i = 0; i < 2; i++) {
        AVChapter *chapter = file->chapters[i] = av_mallocz(sizeof(*chapter));

        CHECK(chapter);
        file->nb_chapters++;
        chapter->id = i + 1;
        chapter->time_base = (AVRational){ 1, 1 };
        chapter->start = 5 * i;
        chapter->end = 5 * i + 5;
    }
    CHECK(avio_open(&file->pb, path, AVIO_FLAG_WRITE) >= 0);
    CHECK(avformat_write_header(file, NULL) >= 0);
    memset(picture, 128, sizeof(picture));
    for (int i = 0; i < PICTURES; i++) {
        for (int k = 0; k < RATE / 24; k++)
            samples[k] = i < BURST * 24 ? 0 : k / 24 % 2 ? 16000 : -16000;
        CHECK(!write_packet(file, VIDEO, picture, sizeof(picture), i, 1, (AVRational){ 1, 24 }));
        if (!encoder)
            CHECK(!write_packet(file, AUDIO, samples, sizeof(samples), i, 1,
                                (AVRational){ 1, 24 }));
        for (; encoder && (sent + 1) * encoder->frame_size <= (i + 1) * (RATE / 24); sent++)
            CHECK(!write_sound(file, encoder, sent * encoder->frame_size));
        if (i == 24 || i == LINE * 24)
            CHECK(!write_packet(file, SUBTITLE, "hello", 5, i, 24, (AVRational){ 1, 24 }));
    }
    avcodec_free_context(&encoder);
    CHECK(av_write_trailer(file) >= 0);
    avio_closep(&file->pb);
    avformat_free_context(file);
    return 0;
}

typedef struct Found {
    int pictures;
    double last_picture, line, line_lasts, chapter, last_sound, burst, sound_end, rate;
    enum AVCodecID video, audio;
    int sample_rate, sounds;
    uint32_t video_bytes;       /* a sum of everything in the pictures */
    uint32_t bytes;             /* a sum of everything in the sound */
} Found;

static int look(const char *path, Found *found)
{
    AVFormatContext *file = NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    AVCodecContext *decoder;
    double sample;

    *found = (Found){ .burst = -1 };
    CHECK(packet && frame && avformat_open_input(&file, path, NULL, NULL) >= 0);
    CHECK(avformat_find_stream_info(file, NULL) >= 0);
    CHECK(file->nb_streams == STREAMS && file->nb_chapters == 2);
    found->chapter = file->chapters[1]->start * av_q2d(file->chapters[1]->time_base);
    found->rate = av_q2d(file->streams[VIDEO]->avg_frame_rate);
    found->video = file->streams[VIDEO]->codecpar->codec_id;
    found->audio = file->streams[AUDIO]->codecpar->codec_id;
    found->sample_rate = file->streams[AUDIO]->codecpar->sample_rate;
    sample = 1.0 / found->sample_rate;
    decoder = avcodec_alloc_context3(avcodec_find_decoder(found->audio));
    CHECK(decoder && avcodec_parameters_to_context(decoder, file->streams[AUDIO]->codecpar) >= 0);
    CHECK(avcodec_open2(decoder, NULL, NULL) >= 0);

    while (av_read_frame(file, packet) >= 0) {
        const double unit = av_q2d(file->streams[packet->stream_index]->time_base);

        if (packet->stream_index == VIDEO) {
            found->pictures++;
            for (int i = 0; i < packet->size; i++)
                found->video_bytes = found->video_bytes * 31 + packet->data[i];
            found->last_picture = fmax(found->last_picture, packet->pts * unit);
        } else if (packet->stream_index == SUBTITLE) {
            found->line = packet->pts * unit;
            found->line_lasts = packet->duration * unit;
        } else {
            found->sounds++;
            found->last_sound = packet->pts * unit;
            for (int i = 0; i < packet->size; i++)
                found->bytes = found->bytes * 31 + packet->data[i];
            CHECK(avcodec_send_packet(decoder, packet) >= 0);
            while (avcodec_receive_frame(decoder, frame) >= 0) {
                for (int i = 0; i < frame->nb_samples && found->burst < 0; i++)
                    if (frame->format == AV_SAMPLE_FMT_S16
                            ? ((int16_t *)frame->data[0])[i] < -8000
                            : frame->format == AV_SAMPLE_FMT_S32 &&
                              ((int32_t *)frame->data[0])[i] < -8000 * 65536)
                        found->burst = packet->pts * unit + i * sample;
                found->sound_end = packet->pts * unit + frame->nb_samples * sample;
            }
        }
        av_packet_unref(packet);
    }
    avcodec_free_context(&decoder);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avformat_close_input(&file);
    return 0;
}

/* Everything is where it was in the source, multiplied by stretch, to the unit of
   Matroska. codec, video: what the sound and the pictures are encoded in;
   NULL: copied to the byte */
static int check(const Found *source, const char *input, const char *output, const char *cadence,
                 double stretch, const char *codec, const char *video)
{
    const VviOptions options = {
        .input = input, .output = output, .cadence = cadence, .audio_codec = codec,
        .overwrite = 1,
        .video_codec = video,
    };
    const double near = 0.0011;
    Found found;

    CHECK(vvi_transcode(&options) == 0);
    CHECK(look(output, &found) == 0);
    fprintf(stderr, "%d pictures at %.3f to %.3f, %d packets of sound at %d to %.3f, line at "
            "%.3f for %.3f, chapter at %.3f\n", found.pictures, found.rate, found.last_picture,
            found.sounds, found.sample_rate, found.last_sound, found.line, found.line_lasts,
            found.chapter);
    CHECK(found.pictures == PICTURES);
    CHECK(video || found.video_bytes == source->video_bytes);
    CHECK(fabs(found.rate - 24 / stretch) < 0.001);
    CHECK(fabs(found.last_picture - (PICTURES - 1) / 24.0 * stretch) < near);
    CHECK(fabs(found.line - LINE * stretch) < near);
    CHECK(fabs(found.line_lasts - stretch) < near);
    CHECK(fabs(found.chapter - BURST * stretch) < near);
    if (codec) {
        CHECK(found.audio == AV_CODEC_ID_FLAC && found.sample_rate == RATE);
        CHECK(fabs(found.sound_end - source->sound_end * stretch) < 0.003);
    } else {
        CHECK(found.audio == source->audio && found.sounds == source->sounds &&
              found.bytes == source->bytes);
        CHECK(fabs(found.last_sound - source->last_sound * stretch) < near);
        /* uncompressed sound is declared slower */
        CHECK(found.sample_rate == (found.audio == AV_CODEC_ID_PCM_S16LE ?
                                    (int)lrint(RATE / stretch) : RATE));
    }
    if (source->audio == AV_CODEC_ID_PCM_S16LE)
        CHECK(fabs(found.burst - BURST * stretch) < near);
    return 0;
}

/* Answers with the choice that has this word in it, for each question */
typedef struct Answer {
    const char *words[2];
    int times;
} Answer;

static int answer(void *context, const char *problem, const char *const *choices, int count)
{
    Answer *given = context;

    const char *word = given->times < 2 && given->words[given->times] ?
                       given->words[given->times] : "no more questions";

    fprintf(stderr, "%s\n", problem);
    given->times++;
    for (int i = 0; i < count; i++)
        if (strstr(choices[i], word))
            return i;
    return -1;
}

/* A transport stream has no FLAC, and nothing lossless for a single channel. Nobody is asked
   when the sound of the source can be copied instead. */
static int check_question(const Found *source, const char *input, const char *name)
{
    static const struct {
        const char *words[2];
        int written;
        enum AVCodecID audio;
        const char *extension;
    } cases[] = {
        { { "stop" }, 0, AV_CODEC_ID_NONE, "ts" },
        { { "nothing like this" }, 0, AV_CODEC_ID_NONE, "ts" },
        { { "keep the original", "stop" }, 0, AV_CODEC_ID_NONE, "ts" },
        { { "may be broken" }, 1, AV_CODEC_ID_NONE, "ts" },
        { { "some loss" }, 1, AV_CODEC_ID_AC3, "ts" },
        { { "keep the original", "switch to mkv" }, 1, AV_CODEC_ID_FLAC, "mkv" },
    };

    const int copied = source->audio != AV_CODEC_ID_PCM_S16LE;

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        const int written = copied || cases[i].written;
        char asked[1024], made[1024];
        Answer given = { { cases[i].words[0], cases[i].words[1] }, 0 };
        const VviOptions options = {
            .input = input, .output = asked, .audio_codec = "flac", .overwrite = 1,
            .ask = answer, .ask_context = &given,
        };
        AVFormatContext *file = NULL;

        snprintf(asked, sizeof(asked), "%s-question.ts", name);
        snprintf(made, sizeof(made), "%s-question.%s", name,
                 copied ? "ts" : cases[i].extension);
        CHECK((vvi_transcode(&options) == 0) == written);
        CHECK(given.times == (copied ? 0 : cases[i].words[1] ? 2 : 1));
        if (!written)
            continue;
        CHECK(avformat_open_input(&file, made, NULL, NULL) >= 0);
        CHECK(avformat_find_stream_info(file, NULL) >= 0);
        if (copied || cases[i].audio != AV_CODEC_ID_NONE)
            CHECK(file->streams[AUDIO]->codecpar->codec_id ==
                  (copied ? source->audio : cases[i].audio));
        CHECK(file->streams[VIDEO]->codecpar->codec_id == source->video);
        avformat_close_input(&file);
    }
    return 0;
}

/* A container that says it holds FLAC, then refuses it: an error, and no file is left */
static int check_unforeseen(const char *input, const char *name)
{
    char output[1024];
    const VviOptions options = {
        .input = input, .output = output, .container = "psp", .audio_codec = "flac",
        .overwrite = 1,
    };
    FILE *file;

    snprintf(output, sizeof(output), "%s-unforeseen.mp4", name);
    CHECK(vvi_transcode(&options) < 0);
    file = fopen(output, "rb");
    if (file)
        fclose(file);
    CHECK(!file);
    return 0;
}

int main(int argc, char **argv)
{
    static const enum AVCodecID audio[] = { AV_CODEC_ID_PCM_S16LE, AV_CODEC_ID_MP2 };
    char input[1024], first[1024], output[1024], back[1024];

    CHECK(argc == 2);
    snprintf(input, sizeof(input), "%s-source.mkv", argv[1]);
    snprintf(first, sizeof(first), "%s-first.mkv", argv[1]);
    snprintf(output, sizeof(output), "%s-output.mkv", argv[1]);
    snprintf(back, sizeof(back), "%s-back.mkv", argv[1]);
    for (int i = 0; i < 2; i++) {
        Found source;

        CHECK(make_source(input, audio[i]) == 0);
        CHECK(look(input, &source) == 0);
        /* pictures decoded in another order than shown */
        CHECK(check(&source, input, first, NULL, 1, NULL, "libx264") == 0);
        CHECK(look(first, &source) == 0);
        CHECK(check_question(&source, first, argv[1]) == 0);
        CHECK(check_unforeseen(first, argv[1]) == 0);
        CHECK(check(&source, first, output, "integer", 1, NULL, NULL) == 0);
        CHECK(check(&source, first, output, "decimal", 1.001, NULL, NULL) == 0);
        /* and back to where it was */
        CHECK(check(&source, output, back, "integer", 1, NULL, NULL) == 0);
        /* encoded again, from the source and from a file that was moved */
        CHECK(check(&source, first, back, "decimal", 1.001, "flac", "ffv1") == 0);
        CHECK(check(&source, output, back, NULL, 1.001, "flac", NULL) == 0);
    }
    return 0;
}
