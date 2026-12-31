/*
 * test_encoder.c - every format and colorimetry comes back identical from the encoder
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <string.h>

#include <libavutil/pixdesc.h>

#include "../../src/io/encoder.h"
#include "check.h"
#include "samples.h"

#define PICTURES 3

typedef struct Case {
    enum AVCodecID source;
    enum AVPixelFormat pixels;
    enum AVColorRange range;
    enum AVColorPrimaries primaries;
    enum AVColorTransferCharacteristic transfer;
    enum AVColorSpace matrix;
    int hdr10;
} Case;

#define SDR AVCOL_RANGE_MPEG, AVCOL_PRI_BT709, AVCOL_TRC_BT709, AVCOL_SPC_BT709, 0
#define PAL AVCOL_RANGE_MPEG, AVCOL_PRI_BT470BG, AVCOL_TRC_GAMMA28, AVCOL_SPC_BT470BG, 0
#define FULL AVCOL_RANGE_JPEG, AVCOL_PRI_BT709, AVCOL_TRC_BT709, AVCOL_SPC_BT709, 0
#define PQ AVCOL_RANGE_MPEG, AVCOL_PRI_BT2020, AVCOL_TRC_SMPTE2084, AVCOL_SPC_BT2020_NCL, 1
#define HLG AVCOL_RANGE_MPEG, AVCOL_PRI_BT2020, AVCOL_TRC_ARIB_STD_B67, AVCOL_SPC_BT2020_NCL, 0

static const Case cases[] = {
    { AV_CODEC_ID_MPEG2VIDEO, AV_PIX_FMT_YUV420P, PAL },
    { AV_CODEC_ID_H264, AV_PIX_FMT_YUV420P, SDR },
    { AV_CODEC_ID_H264, AV_PIX_FMT_YUV420P, FULL },
    { AV_CODEC_ID_H264, AV_PIX_FMT_YUV422P10, SDR },
    { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P, SDR },
    { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P10, PQ },
    { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P10, HLG },
    { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P12, PQ },
    { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV444P12, SDR },
    { AV_CODEC_ID_VP9, AV_PIX_FMT_YUV420P10, PQ },
    { AV_CODEC_ID_PRORES, AV_PIX_FMT_YUV422P10, SDR },
    { AV_CODEC_ID_FFV1, AV_PIX_FMT_YUV420P16, SDR },
};

static VviFormat format_of(const Case *test)
{
    VviFormat format = {
        .width = 128, .height = 96, .pixels = test->pixels,
        .frame_rate = { 25, 1 }, .sample_aspect = { 1, 1 },
        .field_order = AV_FIELD_PROGRESSIVE,
        .color = {
            .range = test->range, .primaries = test->primaries,
            .transfer = test->transfer, .matrix = test->matrix,
            .has_mastering = test->hdr10, .has_light = test->hdr10,
        },
    };

    if (test->hdr10) {
        /* BT.2020 primaries and D65, 0.005 to 1000 cd/m2 */
        const int primaries[3][2] = { { 35400, 14600 }, { 8500, 39850 }, { 6550, 2300 } };
        AVMasteringDisplayMetadata *mastering = &format.color.mastering;

        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 2; j++)
                mastering->display_primaries[i][j] = (AVRational){ primaries[i][j], 50000 };
        mastering->white_point[0] = (AVRational){ 15635, 50000 };
        mastering->white_point[1] = (AVRational){ 16450, 50000 };
        mastering->min_luminance = (AVRational){ 50, 10000 };
        mastering->max_luminance = (AVRational){ 10000000, 10000 };
        mastering->has_primaries = mastering->has_luminance = 1;
        format.color.light.MaxCLL = 1000;
        format.color.light.MaxFALL = 400;
    }
    return format;
}

/* A mid grey, so that the values are easy to find again */
static int grey(int depth, int component, int x, int y)
{
    (void)component;
    (void)x;
    (void)y;
    return 1 << (depth - 1);
}

static int same(AVRational a, AVRational b)
{
    return av_cmp_q(a, b) == 0;
}

static int check_picture(const VviFormat *format, const AVFrame *picture)
{
    const VviColor *expected = &format->color;
    VviColor color = vvi_color_of(picture);
    int depth = av_pix_fmt_desc_get(picture->format)->comp[0].depth;

    /* the decoder has its own name for full-range 8-bit pictures */
    CHECK(picture->format == (int)format->pixels || format->color.range == AVCOL_RANGE_JPEG);
    CHECK(FFABS(sample_get(picture, 0, 5, 5) - (1 << (depth - 1))) <= 1 << (depth - 8));
    CHECK(color.range == expected->range);
    CHECK(color.primaries == expected->primaries);
    CHECK(color.transfer == expected->transfer);
    CHECK(color.matrix == expected->matrix);
    if (expected->has_mastering) {
        const AVMasteringDisplayMetadata *a = &expected->mastering, *b = &color.mastering;

        CHECK(color.has_mastering && color.has_light);
        for (int i = 0; i < 3; i++)
            CHECK(same(a->display_primaries[i][0], b->display_primaries[i][0]) &&
                  same(a->display_primaries[i][1], b->display_primaries[i][1]));
        CHECK(same(a->white_point[0], b->white_point[0]));
        CHECK(same(a->min_luminance, b->min_luminance));
        CHECK(same(a->max_luminance, b->max_luminance));
        CHECK(color.light.MaxCLL == expected->light.MaxCLL);
        CHECK(color.light.MaxFALL == expected->light.MaxFALL);
    }
    return 0;
}

/* Decodes a packet (NULL: the end) and checks the pictures */
static int check_packet(AVCodecContext *decoder, const VviFormat *format,
                        const AVPacket *packet, int *seen)
{
    AVFrame *picture = av_frame_alloc();

    CHECK(picture && avcodec_send_packet(decoder, packet) >= 0);
    while (avcodec_receive_frame(decoder, picture) >= 0) {
        CHECK(check_picture(format, picture) == 0);
        ++*seen;
    }
    av_frame_free(&picture);
    return 0;
}

static int round_trip(const Case *test)
{
    const VviOptions options = { 0 };
    const VviFormat format = format_of(test);
    const AVOutputFormat *container = av_guess_format("matroska", NULL, NULL);
    VviEncoder encoder = { 0 };
    AVCodecParameters *parameters = avcodec_parameters_alloc();
    AVPacket *packet = av_packet_alloc();
    AVCodecContext *decoder;
    int seen = 0;

    CHECK(container && packet && parameters);
    CHECK(vvi_encoder_open(&encoder, &options, &format, test->source, container) == 0);
    CHECK(avcodec_parameters_from_context(parameters, encoder.codec) >= 0);
    decoder = avcodec_alloc_context3(avcodec_find_decoder(parameters->codec_id));
    CHECK(decoder && avcodec_parameters_to_context(decoder, parameters) >= 0);
    CHECK(avcodec_open2(decoder, NULL, NULL) >= 0);

    for (int i = 0; i <= PICTURES; i++) {
        AVFrame *picture = NULL;

        if (i < PICTURES) {
            CHECK(picture = frame_new(format.pixels, format.width, format.height, grey));
            vvi_color_apply(&format.color, picture);
            picture->pts = i * (VVI_TICKS / 25);
            picture->duration = VVI_TICKS / 25;
        }
        CHECK(vvi_encoder_send(&encoder, picture) >= 0);
        av_frame_free(&picture);
        while (vvi_encoder_receive(&encoder, packet) >= 0) {
            CHECK(check_packet(decoder, &format, packet, &seen) == 0);
            av_packet_unref(packet);
        }
    }
    CHECK(check_packet(decoder, &format, NULL, &seen) == 0);
    CHECK(seen == PICTURES);

    avcodec_free_context(&decoder);
    avcodec_parameters_free(&parameters);
    av_packet_free(&packet);
    vvi_encoder_close(&encoder);
    return 0;
}

/* The encoder is like the source when it can be */
static int choice(enum AVCodecID source, enum AVPixelFormat pixels, const char *container,
                  const char *expected)
{
    const VviOptions options = { 0 };
    const Case test = { source, pixels, SDR };
    const VviFormat format = format_of(&test);
    VviEncoder encoder = { 0 };

    CHECK(vvi_encoder_open(&encoder, &options, &format, source,
                           av_guess_format(container, NULL, NULL)) == 0);
    if (strcmp(encoder.codec->codec->name, expected)) {
        fprintf(stderr, "%s in %s: %s instead of %s\n", avcodec_get_name(source), container,
                encoder.codec->codec->name, expected);
        return 1;
    }
    vvi_encoder_close(&encoder);
    return 0;
}

/* Lossless, for a player that waits */
static int playback(enum AVPixelFormat pixels, int width, int height, int interlaced,
                    const char *expected)
{
    const VviOptions options = { .lossless = 1, .playback = 1 };
    const VviSource source = { AV_CODEC_ID_MPEG2VIDEO, width, height, interlaced };
    const VviEncoderChoice choice = vvi_encoder_choose(&options, pixels, &source,
                                                       av_guess_format("matroska", NULL, NULL));

    if (!choice.codec || choice.match.loss || strcmp(choice.codec->name, expected)) {
        fprintf(stderr, "%s %dx%d%s to a player: %s instead of %s\n", av_get_pix_fmt_name(pixels),
                width, height, interlaced ? " interlaced" : "",
                choice.codec ? choice.codec->name : "nothing", expected);
        return 1;
    }
    return 0;
}

int main(void)
{
    int failures = 0;

    av_log_set_level(AV_LOG_ERROR);
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        if (round_trip(&cases[i])) {
            fprintf(stderr, "case %d: %s from %s\n", (int)i,
                    av_get_pix_fmt_name(cases[i].pixels), avcodec_get_name(cases[i].source));
            failures++;
        }
    failures += choice(AV_CODEC_ID_H264, AV_PIX_FMT_YUV420P, "matroska", "libx264");
    failures += choice(AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P10, "mp4", "libx265");
    failures += choice(AV_CODEC_ID_MPEG2VIDEO, AV_PIX_FMT_YUV420P, "matroska", "libx265");
    failures += choice(AV_CODEC_ID_PRORES, AV_PIX_FMT_YUV422P10, "matroska", "prores_ks");
    /* a lossless source stays in its codec where it can */
    failures += choice(AV_CODEC_ID_V210, AV_PIX_FMT_YUV422P10, "mov", "v210");
    failures += choice(AV_CODEC_ID_V210, AV_PIX_FMT_YUV422P10, "matroska", "v210");
    failures += choice(AV_CODEC_ID_HUFFYUV, AV_PIX_FMT_YUV422P, "matroska", "huffyuv");
    failures += choice(AV_CODEC_ID_FFV1, AV_PIX_FMT_YUV420P, "matroska", "ffv1");
    failures += playback(AV_PIX_FMT_YUV420P10, 720, 576, 1, "libx264");
    failures += playback(AV_PIX_FMT_YUV420P12, 3840, 2160, 0, "libx265");
    failures += playback(AV_PIX_FMT_YUV420P12, 720, 576, 1, "ffv1");
    failures += playback(AV_PIX_FMT_YUV420P, 719, 576, 0, "ffv1");
    failures += playback(AV_PIX_FMT_YUV422P16, 720, 576, 0, "ffv1");
    /* 12 bits are beyond x264 */
    failures += choice(AV_CODEC_ID_H264, AV_PIX_FMT_YUV420P12, "matroska", "libx265");
    /* an encoder that would need a conversion is refused */
    {
        const VviOptions options = { .video_codec = "libx264" };
        const Case test = { AV_CODEC_ID_HEVC, AV_PIX_FMT_YUV420P12, SDR };
        const VviFormat format = format_of(&test);
        VviEncoder encoder = { 0 };

        CHECK(vvi_encoder_open(&encoder, &options, &format, test.source,
                               av_guess_format("matroska", NULL, NULL)) < 0);
        vvi_encoder_close(&encoder);
    }
    /* more bits: the fewest the same encoder takes */
    {
        const AVCodec *x264 = avcodec_find_encoder_by_name("libx264");
        const AVCodec *x265 = avcodec_find_encoder_by_name("libx265");
        const AVCodec *ffv1 = avcodec_find_encoder_by_name("ffv1");
        const AVCodec *raw = avcodec_find_encoder_by_name("rawvideo");

        CHECK(vvi_encoder_match(x264, AV_PIX_FMT_YUV420P9).pixels == AV_PIX_FMT_YUV420P10);
        CHECK(vvi_encoder_match(x265, AV_PIX_FMT_YUV420P12).pixels == AV_PIX_FMT_YUV420P12);
        CHECK(vvi_encoder_match(x265, AV_PIX_FMT_YUV420P14).loss > 0);
        CHECK(vvi_encoder_match(ffv1, AV_PIX_FMT_YUV420P9).pixels == AV_PIX_FMT_YUV420P9);
        CHECK(vvi_encoder_match(raw, AV_PIX_FMT_YUV420P9).pixels == AV_PIX_FMT_YUV420P9);
    }
    return failures != 0;
}
