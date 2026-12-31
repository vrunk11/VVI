/*
 * codec_thread.h - encoding while the next pictures are made
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CODEC_THREAD_H
#define VVI_CODEC_THREAD_H

#include <libavcodec/avcodec.h>

/* An open encoder with a thread of its own, which alone uses it until it is freed */
typedef struct VviCodecThread VviCodecThread;

VviCodecThread *vvi_codec_thread_new(AVCodecContext *codec);
void vvi_codec_thread_free(VviCodecThread *thread);

/* As avcodec_send_frame() and avcodec_receive_packet(). The first waits when the encoder is
   late, and an error of the encoder may come with a later picture. */
int vvi_codec_thread_send(VviCodecThread *thread, const AVFrame *picture);
int vvi_codec_thread_receive(VviCodecThread *thread, AVPacket *packet);

#endif
