/*
 * test_crop.c - the edges that a file says not to show are left out, and nothing else
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/intreadwrite.h>

#include "unit/check.h"
#include "vvi/transcode.h"
#include "../src/io/input.h"

enum { WIDTH = 64, HEIGHT = 48, SIZE = WIDTH * HEIGHT * 3 / 2 };

/* A picture whose luma says where each pixel was, with these edges to hide */
static int make(const char *path, const uint32_t *edges, enum AVFieldOrder order)
{
    AVFormatContext *format = NULL;
    AVPacket *packet = av_packet_alloc();
    AVPacketSideData *data;
    AVCodecParameters *video;
    AVStream *stream;
    int ret = avformat_alloc_output_context2(&format, NULL, "matroska", path);

    if (ret < 0 || !packet || !(stream = avformat_new_stream(format, NULL)))
        return -1;
    video = stream->codecpar;
    video->codec_type = AVMEDIA_TYPE_VIDEO;
    video->codec_id = AV_CODEC_ID_RAWVIDEO;
    video->codec_tag = MKTAG('I', '4', '2', '0');
    video->format = AV_PIX_FMT_YUV420P;
    video->width = WIDTH;
    video->height = HEIGHT;
    video->field_order = order;
    stream->time_base = (AVRational){ 1, 25 };
    data = av_packet_side_data_new(&video->coded_side_data, &video->nb_coded_side_data,
                                   AV_PKT_DATA_FRAME_CROPPING, 16, 0);
    if (!data || av_new_packet(packet, SIZE) < 0)
        return -1;
    for (int i = 0; i < 4; i++)
        AV_WL32(data->data + 4 * i, edges[i]);
    for (int i = 0; i < SIZE; i++)
        packet->data[i] = (uint8_t)(i < WIDTH * HEIGHT ? i % WIDTH + i / WIDTH * 4 : 128);
    packet->pts = packet->dts = 0;
    packet->duration = 1;
    packet->flags = AV_PKT_FLAG_KEY;
    if ((ret = avio_open(&format->pb, path, AVIO_FLAG_WRITE)) >= 0 &&
        (ret = avformat_write_header(format, NULL)) >= 0 &&
        (ret = av_interleaved_write_frame(format, packet)) >= 0)
        ret = av_write_trailer(format);
    avio_closep(&format->pb);
    avformat_free_context(format);
    av_packet_free(&packet);
    return ret;
}

/* Does the first picture read start at this pixel, with this size? */
static int reads(const char *path, int keeps_hidden, int x, int y, int width, int height)
{
    VviInput input = { .keeps_hidden = keeps_hidden };
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    int good = 0;

    if (packet && frame && vvi_input_open(&input, path) >= 0 &&
        vvi_input_read(&input, packet) >= 0 && vvi_input_send(&input, packet) >= 0 &&
        vvi_input_send(&input, NULL) >= 0 && vvi_input_receive(&input, frame) >= 0) {
        good = frame->width == width && frame->height == height &&
               frame->data[0][0] == (uint8_t)(x + y * 4) &&
               frame->data[0][(height - 1) * frame->linesize[0] + width - 1] ==
                   (uint8_t)(x + width - 1 + (y + height - 1) * 4);
        if (!good)
            fprintf(stderr, "%dx%d, first pixel %d\n", frame->width, frame->height,
                    frame->data[0][0]);
    }
    av_frame_free(&frame);
    av_packet_free(&packet);
    vvi_input_close(&input);
    return good;
}

static int shows(const char *path, int x, int y, int width, int height)
{
    return reads(path, 0, x, y, width, height);
}

/* The same video in Matroska, with these edges to hide */
static int hide(const char *from, const char *to, const uint32_t *edges)
{
    AVFormatContext *in = NULL, *out = NULL;
    AVPacket *packet = av_packet_alloc();
    AVPacketSideData *data;
    AVStream *stream;
    int ret;

    if (!packet || avformat_open_input(&in, from, NULL, NULL) < 0 ||
        avformat_find_stream_info(in, NULL) < 0 ||
        avformat_alloc_output_context2(&out, NULL, "matroska", to) < 0 ||
        !(stream = avformat_new_stream(out, NULL)) ||
        avcodec_parameters_copy(stream->codecpar, in->streams[0]->codecpar) < 0)
        return -1;
    stream->time_base = in->streams[0]->time_base;
    data = av_packet_side_data_new(&stream->codecpar->coded_side_data,
                                   &stream->codecpar->nb_coded_side_data,
                                   AV_PKT_DATA_FRAME_CROPPING, 16, 0);
    if (!data)
        return -1;
    for (int i = 0; i < 4; i++)
        AV_WL32(data->data + 4 * i, edges[i]);
    if ((ret = avio_open(&out->pb, to, AVIO_FLAG_WRITE)) >= 0)
        ret = avformat_write_header(out, NULL);
    while (ret >= 0 && av_read_frame(in, packet) >= 0) {
        av_packet_rescale_ts(packet, in->streams[0]->time_base, stream->time_base);
        packet->pos = -1;
        ret = av_interleaved_write_frame(out, packet);
    }
    if (ret >= 0)
        ret = av_write_trailer(out);
    avio_closep(&out->pb);
    avformat_free_context(out);
    avformat_close_input(&in);
    av_packet_free(&packet);
    return ret;
}

/* Copied to a container that cannot hide edges: the video says it instead */
static int copy_hides(const char *name, const uint32_t *edges)
{
    char raw[1024], video[1024], hidden[1024], copy[1024];
    VviOptions encode = { .input = raw, .output = video, .overwrite = 1,
                          .video_codec = "libx264", .preset = "ultrafast" };
    VviOptions remux = { .input = hidden, .output = copy, .overwrite = 1, .aspect = "16/9" };
    VviInput input = { 0 };
    uint32_t found[4] = { 0 };
    int good;

    snprintf(raw, sizeof(raw), "%s.mkv", name);
    snprintf(video, sizeof(video), "%s-264.mkv", name);
    snprintf(hidden, sizeof(hidden), "%s-hidden.mkv", name);
    snprintf(copy, sizeof(copy), "%s-copy.ts", name);
    if (vvi_transcode(&encode) < 0 || hide(video, hidden, edges) < 0 ||
        vvi_transcode(&remux) < 0 || vvi_input_open(&input, copy) < 0)
        return 0;
    /* the shape is that of what is shown */
    good = !vvi_input_container_hides(&input) && vvi_input_find_hidden(&input, found) >= 0 &&
           !memcmp(found, edges, sizeof(found)) &&
           !av_cmp_q(vvi_input_pixel_shape(&input), (AVRational){ 16 * 42, 9 * 50 });
    vvi_input_close(&input);
    return good;
}

int main(int argc, char **argv)
{
    /* top, bottom, left, right */
    static const uint32_t none[] = { 0, 0, 0, 0 }, even[] = { 2, 4, 6, 8 };
    static const uint32_t odd[] = { 3, 5, 7, 9 };
    char path[1024];

    CHECK(argc == 2);
    snprintf(path, sizeof(path), "%s.mkv", argv[1]);
    CHECK(make(path, none, AV_FIELD_PROGRESSIVE) >= 0 && shows(path, 0, 0, WIDTH, HEIGHT));
    CHECK(copy_hides(argv[1], even));
    CHECK(make(path, even, AV_FIELD_PROGRESSIVE) >= 0 && shows(path, 6, 2, 50, 42));
    /* for an encoder that needs them */
    CHECK(reads(path, 1, 0, 0, WIDTH, HEIGHT));
    /* chroma is not cut in two, */
    CHECK(make(path, odd, AV_FIELD_PROGRESSIVE) >= 0 && shows(path, 6, 2, 50, 42));
    /* and the fields stay in order */
    CHECK(make(path, even, AV_FIELD_TT) >= 0 && shows(path, 6, 0, 50, 44));
    return 0;
}
