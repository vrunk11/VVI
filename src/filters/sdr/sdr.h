/*
 * sdr.h - HDR pictures in SDR, as saturated as what is made in SDR
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_SDR_H
#define VVI_SDR_H

#include "vvi/chain.h"

typedef struct VviSdrSettings {
    /* The light, in cd/m2, that the brightest SDR signal stands for. Most of what is darker
       keeps its light on a screen with this white, and highlights are pressed under it. */
    double white;
    /* What the numbers of BT.709 are written for. AVCOL_PRI_UNSPECIFIED: BT.709 itself, as all
       SDR; televisions stretch it in the same way. A wider one gives duller numbers, for a
       screen that is known to stretch: it undoes vvi_hdr. */
    enum AVColorPrimaries gamut;
    /* seconds over which colours are pressed and let go, 0 or more than 2: 2 */
    double window;
} VviSdrSettings;

/* From PQ or HLG to BT.709, chroma at the size of luma. It refuses SDR pictures.
   Where colours are more saturated than BT.709 can write, the most saturated ones of the whole
   picture are pressed, just enough for all to fit and stay different. That comes and goes as in
   window.h; pictures away from these do not change. */
extern const VviStepType vvi_sdr;

/* The colorimetry it gives to pictures of this one, written in such pixels */
VviColor vvi_sdr_color(const VviColor *source, enum AVPixelFormat pixels);

#endif
