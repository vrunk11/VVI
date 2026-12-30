/*
 * chroma.h - the default conversion between subsamplings of chroma, by a windowed sinc
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CHROMA_H
#define VVI_CHROMA_H

#include "vvi/chain.h"

/* It runs at the very end, on pictures in the format of files, when no step and no converter
   did the work. Chroma goes through 16-bit samples up to 10 bits, through 32 beyond. What the
   sinc puts beyond the range of the format is clipped. Luma and alpha are not touched, nor
   copied when both formats write them in the same way. */
typedef struct VviChroma VviChroma;

/* Is this a case for it: from a YUV layout to another, and nothing else to convert? */
int vvi_chroma_suits(const VviFormat *from, const VviFormat *to);

/* bits: size of the samples it computes with, 0 for the fewest that suit both formats.
   settings: NULL for the usual ones. Returns 0 or a negative AVERROR. */
int vvi_chroma_new(VviChroma **chroma, const VviFormat *from, const VviFormat *to, int bits,
                   const VviChromaSettings *settings);
void vvi_chroma_free(VviChroma *chroma);

/* Replaces the contents of the picture. Interlaced ones are converted field by field. */
int vvi_chroma_convert(VviChroma *chroma, AVFrame *picture);

/* For a step: one component inside the chain, U or V, whose samples have the `bits` given above,
   32 or 64. Nothing is clipped. field: that of the pictures it was made for. */
void vvi_chroma_resample(const VviChroma *chroma, const VviPlane *from, const VviPlane *to,
                         enum VviField field);

#endif
