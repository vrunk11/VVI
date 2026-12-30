/*
 * chain.h - processing steps, run one after the other on every picture
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_CHAIN_H
#define VVI_CHAIN_H

#include "vvi/picture.h"

/* Where a step sends the pictures it has finished */
typedef struct VviNext VviNext;

/* Takes the picture, even when it fails: it must not be used again.
   Returns 0 or a negative AVERROR, which the step returns in turn. */
int vvi_next(VviNext *next, VviPicture *picture);

/* A kind of processing. Each use of it in a chain has its own state, zeroed
   before open: a step keeps nothing global. */
typedef struct VviStepType {
    const char *name;
    size_t state_size;

    /* Prepares the state for pictures of format `in`. `out` starts as a copy
       of `in`; the step changes what it changes, the colorimetry included.
       `bits` says the size of the samples, and is not the step's to change.
       A step that can make samples darker than black or brighter than white
       raises out->overflow, one that brings them all back clears it: when it is
       set at the end, the output gets one more bit when it can, or full range
       when that is enough, and the ends of its range are rolled off around the
       pictures that go beyond them, instead of clipped.
       `target` is the format wanted in the end, `in` itself when nobody wants one. For
       each of vvi_differences() between them, the step is free to do the conversion,
       which it announces in `out`, or to pass the pictures on as they are. Optional. */
    int (*open)(void *state, const void *settings, const VviFormat *in,
                const VviFormat *target, VviFormat *out);

    /* Handles one picture of format `in`, which is now the step's: to modify,
       keep, send or free. Calls vvi_next() for each picture of format `out`
       that is ready: none, one or several. A picture sent late keeps its own
       timestamp, and each one starts after the one before, or the program stops.
       A step that changes the rate announces it in out->frame_rate, and sets or
       clears out->variable_rate. The chain writes the colorimetry of `out` on what it sends. */
    int (*process)(void *state, VviPicture *picture, VviNext *next);

    /* The input is over: sends the pictures still held. Optional. */
    int (*finish)(void *state, VviNext *next);

    /* Called once for every step whose open was called, even if it failed.
       Optional. */
    void (*close)(void *state);

    /* Interlaced pictures, marked with AV_FRAME_FLAG_INTERLACED in info->flags, are two
       pictures taken one after the other and woven together. A step gets them apart, as
       pictures of half the height in->field tells which: the chain opens the step once more for
       each field, with a state of its own, and weaves them again afterwards. A step that does
       not send as many pictures for one as for the other stops the program.
       A deinterlacer sets this, and gets them woven. It clears the flag of the pictures it
       sends, which are whole ones from there on, and sets out->field_order to
       AV_FIELD_PROGRESSIVE. */
    int woven;
} VviStepType;

typedef struct VviChain VviChain;

/* Receives what leaves the chain, and may take the contents of picture */
typedef int (*VviReceiver)(void *context, const VviFormat *format, AVFrame *picture);

/* An empty chain that keeps the depth passes the pictures on untouched */
VviChain *vvi_chain_new(VviReceiver receiver, void *context);
void vvi_chain_free(VviChain *chain);

/* Adds a step at the end. settings must exist as long as the chain: it is read when the chain
   opens, and again when the first interlaced picture comes. */
int vvi_chain_add(VviChain *chain, const VviStepType *type, const void *settings);
/* No step: the pictures come out as they went in */
int vvi_chain_is_empty(const VviChain *chain);

/* The format wanted at the end: pixels, colorimetry, and rate or 0/1 for the one that comes
   out. The steps see it when they open. It may be given again once the chain is open, before
   the first picture, with another depth. What no step converted goes to the first of the
   converters below that suits, then to the default conversion of vvi, which changes the
   subsampling of chroma, and what is left to FFmpeg, which does not change rates. */
int vvi_chain_set_target(VviChain *chain, const VviFormat *target);

/* A step that only runs when it is needed, after the others */
typedef struct VviConverter {
    const VviStepType *type;
    const void *settings;       /* must exist as long as the chain */
    /* Is this a case for it? `missing` is vvi_differences(from, target). */
    int (*suits)(const VviFormat *from, const VviFormat *target, unsigned missing);
} VviConverter;

/* The first added is the first asked. The converter must exist until the chain opens. */
int vvi_chain_add_converter(VviChain *chain, const VviConverter *converter);

/* The default conversion between subsamplings of chroma: a sinc cut by a Kaiser window, across,
   down, or both, which makes it a filter in two dimensions */
typedef struct VviChromaSettings {
    int lobes;      /* zeros of the sinc on each side: more is sharper, and rings further */
    double beta;    /* shape of the window: more rings less, and is softer */
} VviChromaSettings;

/* Before the chain opens. NULL: the usual ones. */
void vvi_chain_set_chroma(VviChain *chain, const VviChromaSettings *settings);

/* Opens every step, in order, for pictures of this format, with samples of
   `bits` between them: 32, 64, or 0 for the default, 32 */
int vvi_chain_open(VviChain *chain, const VviFormat *input, int bits);
/* Format of the pictures that leave the chain, once it is open: the target, or else with the
   fewest bits that lose nothing, those of the source unless a step overflows */
const VviFormat *vvi_chain_format(const VviChain *chain);
/* The pixels it would give without a target, to choose the depth of the target */
enum AVPixelFormat vvi_chain_pixels(const VviChain *chain);
/* Does the target take full range to limited, which has fewer levels at the same depth? */
int vvi_chain_narrows(const VviChain *chain);

/* Gives them the depth another part of the program needs. What goes beyond black
   and white is brought back all the same; without more bits than the source,
   some of its levels next to them become one there. Before the first picture. */
int vvi_chain_set_depth(VviChain *chain, int depth);

/* What goes beyond black and white is brought back little by little over a
   window of this many seconds, more than 0, around each picture that needs it.
   The default follows the size of the pictures, as half of it is held in memory:
   10 seconds up to 1080p, 8 in 4K, 6 in 8K, and so on for any size. Once open,
   before the first picture. */
void vvi_chain_set_window(VviChain *chain, double seconds);
double vvi_chain_window(const VviChain *chain);
/* Seconds of pictures held back, by the steps that say so in out->delay, and by the end of
   the chain when something can go beyond black and white */
double vvi_chain_delay(const VviChain *chain);

/* Takes the contents of a picture, which must have the format given to open */
int vvi_chain_push(VviChain *chain, AVFrame *picture);
/* Empties the steps, in order, then the window */
int vvi_chain_finish(VviChain *chain);

#endif
