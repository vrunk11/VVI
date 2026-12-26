/*
 * version.c - versions of libvvi and of the FFmpeg it runs with
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/avutil.h>

#include "vvi/version.h"

const char *vvi_version(void)
{
    return VVI_VERSION;
}

const char *vvi_commit(void)
{
    return VVI_COMMIT;
}

const char *vvi_ffmpeg_version(void)
{
    return av_version_info();
}
