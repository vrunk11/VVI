/*
 * cadence.c - whole rates and their television variants
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/error.h>

#include "cadence.h"
#include "vvi/transcode.h"

/* Beyond this, it is the unit of the timestamps rather than a rate */
#define FASTEST 480

/* Files write 23.976 or 23.98 for 24000/1001: five times closer than the other
   variant is */
static int is_whole(double rate)
{
    const double whole = rint(rate);

    return whole > 0 && fabs(rate / whole - 1) < 1 / 5000.0;
}

int vvi_cadence_valid(const char *variant)
{
    return !strcmp(variant, "integer") || !strcmp(variant, "decimal");
}

int vvi_cadence(const char *variant, AVRational rate, AVRational *stretch)
{
    const int to_integer = !strcmp(variant, "integer");
    double value;
    int integer;

    if (!vvi_cadence_valid(variant) || rate.num <= 0 || rate.den <= 0)
        return AVERROR(EINVAL);
    value = av_q2d(rate);
    integer = is_whole(value);
    if (value > FASTEST || (!integer && !is_whole(value * 1001 / 1000)))
        return AVERROR(EINVAL);
    if (integer == to_integer)
        *stretch = (AVRational){ 1, 1 };
    else
        *stretch = to_integer ? (AVRational){ 1000, 1001 } : (AVRational){ 1001, 1000 };
    return 0;
}
