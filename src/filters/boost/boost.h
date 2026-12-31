/*
 * boost.h - pictures in BT.2020, more saturated, in a colour profile of our own
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_BOOST_H
#define VVI_BOOST_H

#include "vvi/chain.h"

/* How far the colours of a source are pushed: a part of the way from its own primaries to those of
   BT.2020, 0 to 1. The narrower the source, the further it goes. */
typedef struct VviBoostProfile {
    const char *name;
    double strength;
} VviBoostProfile;

/* "none", which has no strength, "low", "medium" or "high", or their numbers, "0" to "3". NULL for
   another name. */
const VviBoostProfile *vvi_boost_profile(const char *name);

/* Takes the numbers of the source for what a screen with the pushed primaries shows of them, and
   writes that in BT.2020. Colours that are saturated already are pushed less. SDR stays
   SDR, and HDR stays the HDR it was. The settings are a profile.
   Chroma gets the size of luma. */
extern const VviStepType vvi_boost;

/* The colorimetry it gives to pictures of this one, written in such pixels */
VviColor vvi_boost_color(const VviColor *source, enum AVPixelFormat pixels);

#endif
