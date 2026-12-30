/*
 * fallback.h - what to do with a track that cannot be kept whole
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_FALLBACK_H
#define VVI_FALLBACK_H

#include "vvi/transcode.h"

typedef enum VviFallback {
    VVI_STOP,
    VVI_ORIGINAL,       /* copy it as it is, without what the options ask for */
    VVI_FORCE,          /* the same, where the container cannot hold it: may be broken */
    VVI_LOSSLESS,       /* encode it: its channels lose nothing, its objects are lost */
    VVI_LOSSY,          /* encode it with loss, as little as possible */
    VVI_MKV,            /* the same, in Matroska since the container cannot hold it */
    VVI_CONVERT,        /* give the encoder worse colours than the source has */
} VviFallback;

/* What functions return to start again with a Matroska output */
#define VVI_ERROR_USE_MKV FFERRTAG('v', 'm', 'k', 'v')

/* A track that no way of writing keeps whole in this container, and what is possible */
typedef struct VviProblem {
    const char *container;
    char track[80];         /* "stream 1 (truehd)" */
    int objects;            /* it has some (Atmos, DTS:X), which encoding loses */
    int original;           /* the container can hold it, but not process it */
    int force;              /* the container cannot hold it, but lets it be written */
    const char *lossless;   /* codecs these answers would use, NULL when there is none */
    const char *lossy;
} VviProblem;

/* The answer in the options, or else the one the user gives: what to do with the track and
   then, when the container cannot hold the original that is to be kept, whether to change
   the container */
VviFallback vvi_fallback(const VviOptions *options, const VviProblem *problem);

/* An encoder only takes something worse than the source: is the conversion accepted? */
int vvi_accepts_conversion(const VviOptions *options, const char *problem);

/* Something would be lost that Matroska holds: does the output become one? */
int vvi_accepts_mkv(const VviOptions *options, const char *problem);

#endif
