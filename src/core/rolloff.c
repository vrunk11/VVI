/*
 * rolloff.c - bringing back what processing pushed beyond black and white
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include "rolloff.h"

/* At the whole strength: 1/2 and a little more, so that no rounding brings two levels together */
#define SLOPE 0.51

VviRolloff vvi_rolloff(double white, double end, double room, double strength)
{
    /* a slope that falls evenly from 1 to SLOPE loses half of the difference */
    const double width = 2 * room / (1 - SLOPE);
    const double slope = 1 - (1 - SLOPE) * strength;

    return (VviRolloff){
        .knee = white - width,
        .white = white,
        .end = end,
        .bend = (1 - slope) / (2 * width),
        .slope = slope,
        .at_white = white - strength * room,
        .at_end = white - strength * room + slope * (end - white),
    };
}

double vvi_rolloff_apply(const VviRolloff *rolloff, double value)
{
    const double left = rolloff->end - rolloff->at_end;
    double beyond;

    if (value <= rolloff->knee)
        return value;
    if (left <= 0)
        return value < rolloff->end ? value : rolloff->end;
    if (value <= rolloff->white)
        return value - rolloff->bend * (value - rolloff->knee) * (value - rolloff->knee);
    if (value <= rolloff->end)
        return rolloff->at_white + rolloff->slope * (value - rolloff->white);
    beyond = rolloff->slope * (value - rolloff->end);
    return rolloff->at_end + left * beyond / (left + beyond);
}
