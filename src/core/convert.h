/*
 * convert.h - the conversion of last resort, by libswscale
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CONVERT_H
#define VVI_CONVERT_H

#include "vvi/format.h"

/* Changes the pixels and the colorimetry of pictures that keep their size */
typedef struct VviConvert VviConvert;

/* Can it read the first and write the second? */
int vvi_convertible(enum AVPixelFormat from, enum AVPixelFormat to);

/* NULL when there is no memory */
VviConvert *vvi_convert_new(const VviFormat *to);
void vvi_convert_free(VviConvert *convert);

/* Replaces the contents of the picture. Interlaced ones are converted field by field. */
int vvi_convert(VviConvert *convert, AVFrame *picture);

#endif
