/*
 * transcode.h - read a video, write a video
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_TRANSCODE_H
#define VVI_TRANSCODE_H

#include "vvi/chain.h"

/* Paths are UTF-8 */
typedef struct VviOptions {
    const char *input;
    const char *output;
    const char *container;    /* "mp4", "mov"...; NULL: as the name of the output
                                 says, or else Matroska */
    const char *video_codec;  /* encoder name, or "copy"; NULL: copied when nothing changes
                                 the pictures, else a lossless one; with crf or preset,
                                 an encoder like the source */
    const char *audio_codec;  /* "copy", or "flac", "alac", "ac3", "aac" to encode it again;
                                 NULL: copied, or encoded without loss where a copy
                                 cannot follow the cadence */
    const char *preset;       /* NULL: the encoder's default */
    const char *crf;          /* NULL: chosen for each encoder */
    const char *cadence;      /* "integer" (24, 60) or "decimal" (23.976, 59.94): moves the
                                 film to this variant of its rate; NULL: as it is */
    int bits;                 /* of the samples during processing: 32, 64; 0: 32 */
    int depth;                /* of the output; 0: like the source, or the fewest
                                 more that keep what goes beyond black and white */
    const char *pixels;       /* pixel format of the output, by its name in FFmpeg: "yuv422p10",
                                 "gbrp"; the pictures are converted to it. NULL: like the
                                 source, or as depth says. Without depth. */
    const char *range;        /* of the output, in YUV: "limited" or "full", the pictures are
                                 brought to it; NULL: like the source, or full when that is
                                 what keeps what goes beyond black and white */
    const char *aspect;       /* shape of the picture on screen, as in FFmpeg: "16:9", "16/9",
                                 "1.7778"; the file says it, and the pictures stay as they are.
                                 NULL: what the source says */
    int hdr;                  /* makes HDR10 of an SDR source, in 10 bits at least */
    int sdr;                  /* makes SDR of an HDR source, with 2 more bits, up to 16 */
    int white;                /* with either: light of the SDR white, in cd/m2; 0: 400 with
                                 hdr, 203 with sdr */
    const char *gamut;        /* what the colours are taken for, "source" (as they are), "p3" or
                                 "bt2020", more saturated: the file says it, and the pictures
                                 stay as they are; with hdr, it is written in them. NULL:
                                 "source", "p3" with hdr. A source with wider primaries always
                                 keeps them. */
    const char *boost;        /* writes the source in BT.2020, more saturated, with 2 more
                                 bits, before hdr and sdr. The strength: "low", "medium"
                                 or "high", or "1" to "3", without gamut; "none" or "0", like
                                 NULL, changes nothing. */
    int window;               /* seconds over which what goes beyond black and white
                                 is brought back; 0: by the size of the pictures */
    int lossless;             /* video_codec loses nothing, where it can */
    int playback;             /* for a player that is waiting: without loss, quick to encode and
                                 to decode; set when the output is a pipe */
    /* A track that can neither be copied nor encoded without losing something: "stop",
       "original" to copy it unprocessed, "mkv" for the same in that container when this
       one cannot hold it, "force" to write the sound in this one anyway, "lossless" to
       keep the channels without the objects (Atmos, DTS:X), or "lossy" at the highest
       rate. NULL: ask() is called, about the track and then about the container if the
       original does not fit, and returns the index of one of the choices; the first is to
       stop. Without it, vvi stops. */
    const char *fallback;
    int (*ask)(void *context, const char *problem, const char *const *choices, int count);
    void *ask_context;
    int overwrite;            /* replace an existing output */
    int progress;             /* report the number of pictures on stderr */
} VviOptions;

/* Copies the video of the input when nothing changes its pictures. Else decodes it,
   passes the pictures through the chain and encodes them. Copies audio, subtitles, chapters and
   metadata. When the cadence changes, their times follow.
   Returns 0 on success; errors are reported on stderr and the unfinished
   output is removed. */
int vvi_transcode(const VviOptions *options);

/* Is this "copy" or one of the codecs above? */
int vvi_audio_codec_valid(const char *name);

/* Is this one of the answers above? */
int vvi_fallback_valid(const char *name);

/* Is this "limited" or "full"? */
int vvi_range_valid(const char *name);

/* Is this a pixel format that vvi writes? */
int vvi_pixels_valid(const char *name);

/* Is this a shape, in one of the ways above? */
int vvi_aspect_valid(const char *text);

/* Is this one of the gamuts above? */
int vvi_gamut_valid(const char *name);
/* The same for the strengths of boost */
int vvi_boost_valid(const char *name);
/* Is it one that changes the colours? */
int vvi_boost_changes(const char *name);

/* Is this "integer" or "decimal"? */
int vvi_cadence_valid(const char *variant);

/* The usual extension, without dot, of the files of a container. Returns 0, or
   a negative AVERROR when there is no such container. */
int vvi_container_extension(const char *name, char *extension, size_t size);

#endif
