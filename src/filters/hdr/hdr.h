/*
 * hdr.h - SDR pictures in HDR10, that look as they do on an SDR television
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_HDR_H
#define VVI_HDR_H

#include "vvi/chain.h"

typedef struct VviHdrSettings {
    double white;                   /* light of the white of the source, in cd/m2 */
    /* What the colours of the source are taken for. Televisions stretch SDR to the colours
       they have, but show HDR as it is written: the stretch is written, then.
       AVCOL_PRI_UNSPECIFIED: no stretch, the primaries of the source, which are also kept when
       they are wider. */
    enum AVColorPrimaries gamut;
} VviHdrSettings;

/* From SDR to PQ and BT.2020, chroma at the size of luma. It refuses HDR pictures. */
extern const VviStepType vvi_hdr;

/* The colorimetry it gives to pictures of this one, written in such pixels */
VviColor vvi_hdr_color(const VviHdrSettings *settings, const VviColor *source,
                       enum AVPixelFormat pixels);

#endif
