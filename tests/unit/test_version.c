/*
 * test_version.c - the library reports its version and reaches FFmpeg
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>

#include "vvi/version.h"

int main(void)
{
    if (!vvi_version()[0] || !vvi_ffmpeg_version()[0]) {
        fputs("empty version string\n", stderr);
        return 1;
    }
    return 0;
}
