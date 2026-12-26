/*
 * version.h - versions of libvvi and of the FFmpeg it runs with
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_VERSION_H
#define VVI_VERSION_H

/* "0.1.0" */
const char *vvi_version(void);

/* Short commit the library was built from, or "unknown" */
const char *vvi_commit(void);

/* Version string of the FFmpeg libraries in use */
const char *vvi_ffmpeg_version(void);

#endif
