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
    /* The primaries of the output: the wider, the fewer colours are pressed. It says them if the
       source does. */
    enum AVColorPrimaries gamut;
    /* seconds over which colours are pressed and let go, 0 or more than 2: 2 */
    double window;
} VviSdrSettings;

/* From PQ or HLG to SDR, chroma at the size of luma. It refuses SDR pictures.
   Where colours are more saturated than the output can write, the most saturated ones of the whole
   picture are pressed, just enough for all to fit and stay different. That comes and goes as in
   window.h; pictures away from these do not change. */
extern const VviStepType vvi_sdr;

/* The colorimetry it gives to pictures of this one, written in such pixels */
VviColor vvi_sdr_color(const VviSdrSettings *settings, const VviColor *source,
                       enum AVPixelFormat pixels);

#endif
