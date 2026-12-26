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
    const char *video_codec;  /* encoder name; NULL: like the source */
    const char *preset;       /* NULL: the encoder's default */
    const char *crf;          /* NULL: chosen for each encoder */
    int bits;                 /* of the samples during processing: 32, 64; 0: 32 */
    int depth;                /* of the output; 0: like the source, or the fewest
                                 more that keep what goes beyond black and white */
    int window;               /* seconds over which what goes beyond black and white
                                 is brought back; 0: by the size of the pictures */
    int overwrite;            /* replace an existing output */
    int progress;             /* report the number of pictures on stderr */
} VviOptions;

/* Decodes the video of the input, passes the pictures through the chain,
   encodes them and copies audio, subtitles, chapters and metadata.
   Returns 0 on success; errors are reported on stderr and the unfinished
   output is removed. */
int vvi_transcode(const VviOptions *options);

#endif
