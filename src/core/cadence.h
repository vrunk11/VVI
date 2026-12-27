/*
 * cadence.h - whole rates and their television variants
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CADENCE_H
#define VVI_CADENCE_H

#include <libavutil/rational.h>

/* Every usual rate exists twice: whole (24, 30, 60, 120) and 1000/1001 of it
   (23.976, 29.97, 59.94, 119.88). A screen shows without a jump the rates of its
   own variant only, repeated pictures included.
   Finds what to multiply every time and duration by, so that a film at `rate`
   moves to the variant asked for, "integer" or "decimal": 1000/1001, 1001/1000,
   or 1/1 when it is already there. The same factor for the whole film leaves the
   rhythm of repeated pictures as it is.
   Returns 0 or AVERROR(EINVAL): unknown variant, or a rate that is in neither. */
int vvi_cadence(const char *variant, AVRational rate, AVRational *stretch);

#endif
