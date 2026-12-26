/*
 * transcode.h - read a video, write a video
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_TRANSCODE_H
#define VVI_TRANSCODE_H

/* Paths are UTF-8 */
typedef struct VviOptions {
    const char *input;
    const char *output;
    const char *video_codec;  /* encoder name; NULL: libx265 */
    const char *preset;       /* NULL: the encoder's default */
    const char *crf;          /* NULL: 18 with libx264 and libx265 */
    int overwrite;            /* replace an existing output */
    int progress;             /* report the number of pictures on stderr */
} VviOptions;

/* Decodes the video of the input, passes the pictures through the queue,
   encodes them and copies audio, subtitles, chapters and metadata.
   Returns 0 on success; errors are reported on stderr and the unfinished
   output is removed. */
int vvi_transcode(const VviOptions *options);

#endif
