/*
 * codec_thread.c - encoding while the next pictures are made
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/error.h>
#include <libavutil/fifo.h>
#include <libavutil/mem.h>

#include "vvi/fifo.h"
#include "codec_thread.h"
#include "../core/thread.h"

/* Pictures that wait for the encoder: enough to even out those that take longer */
#define WAITING 3

struct VviCodecThread {
    AVCodecContext *codec;
    VviThread thread;
    int started;
    VviLock lock;               /* of all that follows */
    VviSignal changed;
    VviFifo *pictures;
    AVFifo *packets;            /* AVPacket * */
    int drains;                 /* no picture comes any more */
    int closing;
    int result;                 /* 0 while it works, AVERROR_EOF at the end, or an error */
};

/* Takes what the encoder has ready. AVERROR(EAGAIN): it needs a picture. */
static int collect(VviCodecThread *thread)
{
    int ret = 0;

    while (ret >= 0) {
        AVPacket *packet = av_packet_alloc();

        ret = packet ? avcodec_receive_packet(thread->codec, packet) : AVERROR(ENOMEM);
        if (ret >= 0) {
            vvi_lock(&thread->lock);
            ret = av_fifo_write(thread->packets, &packet, 1);
            vvi_wake(&thread->changed);
            vvi_unlock(&thread->lock);
        }
        if (ret < 0)
            av_packet_free(&packet);
    }
    return ret;
}

/* The next picture. NULL: there is none left, or nobody wants them any more. */
static AVFrame *next_picture(VviCodecThread *thread)
{
    AVFrame *picture = NULL;

    vvi_lock(&thread->lock);
    while (!thread->closing && !(picture = vvi_fifo_pop(thread->pictures)) && !thread->drains)
        vvi_wait(&thread->changed, &thread->lock);
    vvi_wake(&thread->changed);
    vvi_unlock(&thread->lock);
    return picture;
}

static void work(void *context)
{
    VviCodecThread *thread = context;
    int ret = AVERROR(EAGAIN), ended = 0;

    while (ret == AVERROR(EAGAIN) && !ended) {
        AVFrame *picture = next_picture(thread);

        /* closed before the end: what the encoder holds is not wanted */
        vvi_lock(&thread->lock);
        ended = thread->closing;
        vvi_unlock(&thread->lock);
        if (!ended && (ret = avcodec_send_frame(thread->codec, picture)) >= 0)
            ret = collect(thread);
        av_frame_free(&picture);
    }
    vvi_lock(&thread->lock);
    thread->result = ret;
    vvi_wake(&thread->changed);
    vvi_unlock(&thread->lock);
}

VviCodecThread *vvi_codec_thread_new(AVCodecContext *codec)
{
    VviCodecThread *thread = av_mallocz(sizeof(*thread));

    if (!thread)
        return NULL;
    thread->codec = codec;
    thread->lock = (VviLock)VVI_LOCK_INIT;
    thread->changed = (VviSignal)VVI_SIGNAL_INIT;
    thread->pictures = vvi_fifo_new(WAITING);
    thread->packets = av_fifo_alloc2(16, sizeof(AVPacket *), AV_FIFO_FLAG_AUTO_GROW);
    if (thread->pictures && thread->packets)
        thread->started = vvi_thread_start(&thread->thread, work, thread);
    if (!thread->started) {
        vvi_codec_thread_free(thread);
        return NULL;
    }
    return thread;
}

void vvi_codec_thread_free(VviCodecThread *thread)
{
    AVPacket *packet;

    if (!thread)
        return;
    if (thread->started) {
        vvi_lock(&thread->lock);
        thread->closing = 1;
        vvi_wake(&thread->changed);
        vvi_unlock(&thread->lock);
        vvi_thread_join(thread->thread);
    }
    while (thread->packets && av_fifo_read(thread->packets, &packet, 1) >= 0)
        av_packet_free(&packet);
    av_fifo_freep2(&thread->packets);
    vvi_fifo_free(thread->pictures);
    av_free(thread);
}

int vvi_codec_thread_send(VviCodecThread *thread, const AVFrame *picture)
{
    AVFrame *held = picture ? av_frame_clone(picture) : NULL;
    int ret;

    if (picture && !held)
        return AVERROR(ENOMEM);
    vvi_lock(&thread->lock);
    while (held && !thread->result && vvi_fifo_full(thread->pictures))
        vvi_wait(&thread->changed, &thread->lock);
    ret = thread->result;
    if (!ret && held)
        ret = vvi_fifo_push(thread->pictures, held);
    else if (!ret)
        thread->drains = 1;
    vvi_wake(&thread->changed);
    vvi_unlock(&thread->lock);
    av_frame_free(&held);
    return ret;
}

int vvi_codec_thread_receive(VviCodecThread *thread, AVPacket *packet)
{
    AVPacket *made = NULL;
    int ret;

    vvi_lock(&thread->lock);
    while (av_fifo_read(thread->packets, &made, 1) < 0 && thread->drains && !thread->result)
        vvi_wait(&thread->changed, &thread->lock);
    ret = made ? 0 : thread->result ? thread->result : AVERROR(EAGAIN);
    vvi_unlock(&thread->lock);
    if (made)
        av_packet_move_ref(packet, made);
    av_packet_free(&made);
    return ret;
}
