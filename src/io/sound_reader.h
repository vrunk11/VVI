/*
 * sound_reader.h - decoded sound that stays with its timestamps
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_SOUND_READER_H
#define VVI_SOUND_READER_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

/* Gives the sound of a stream as samples that follow each other without a gap, each
   at the time its packet says. Where the packets are a little too far apart or too
   close, as in a file whose cadence was changed, the sound is made longer or shorter
   evenly, by a resampler. Real holes are filled with silence, and what comes twice
   is dropped. */
typedef struct VviSoundReader VviSoundReader;

/* stretch: what the times are multiplied by, 1/1 to keep them. NULL when this sound
   cannot be decoded. */
VviSoundReader *vvi_sound_reader_new(const AVStream *stream, AVRational stretch);
void vvi_sound_reader_free(VviSoundReader *reader);

/* What the source has: sample_rate, ch_layout, sample_fmt */
const AVCodecContext *vvi_sound_reader_source(const VviSoundReader *reader);
/* What is wanted; call it once, before the first packet. Returns 0 or an AVERROR. */
int vvi_sound_reader_open(VviSoundReader *reader, const AVChannelLayout *layout,
                          enum AVSampleFormat format, int rate);

/* Sends a packet whose timestamps, in the time base of the stream, start with the
   film; NULL ends the sound. A damaged packet is skipped. Returns 0 or an AVERROR. */
int vvi_sound_reader_send(VviSoundReader *reader, const AVPacket *packet);
/* The next `count` samples; frame->pts is counted in samples. The last frame may be
   shorter. Returns 0, AVERROR(EAGAIN) when it needs more packets, AVERROR_EOF when
   the sound is over, or another error. */
int vvi_sound_reader_receive(VviSoundReader *reader, AVFrame *frame, int count);

#endif
