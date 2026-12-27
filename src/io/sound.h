/*
 * sound.h - sound encoded again to follow a change of cadence
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_SOUND_H
#define VVI_SOUND_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

/* The sound is decoded, made a little longer or shorter, and encoded again. The pitch
   moves by 1/1000, which nobody hears. */
typedef struct VviSound VviSound;

/* Instead of the name of a codec: the one that loses the least among those that do */
#define VVI_SOUND_LOSSY "lossy"

/* stretch: what the times are multiplied by. NULL when this sound cannot be decoded,
   or when no encoder suits this container. codec: "flac"..., see vvi_audio_codec_valid();
   NULL: a lossless one, that of the source if it is. */
VviSound *vvi_sound_new(const AVStream *stream, AVRational stretch,
                        const AVOutputFormat *container, const char *codec);
void vvi_sound_free(VviSound *sound);

/* What the packets received are made by; their timestamps are in its time_base */
const AVCodecContext *vvi_sound_codec(const VviSound *sound);
/* Does encoding lose something? */
int vvi_sound_has_loss(const VviSound *sound);

/* Sends a packet whose timestamps, in the time base of the stream, start with the
   film; NULL ends the sound. Returns 0 or an AVERROR. */
int vvi_sound_send(VviSound *sound, const AVPacket *packet);
/* Next packet. Returns 0, AVERROR(EAGAIN) when it needs more, AVERROR_EOF when the
   sound is over, or another error. */
int vvi_sound_receive(VviSound *sound, AVPacket *packet);

#endif
