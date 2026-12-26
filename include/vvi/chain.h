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
       sets out->overflow, one that brings them all back clears it: when it is
       set at the end, the output gets one more bit when it can, and the ends
       of its range are rolled off around the pictures that go beyond them,
       instead of clipped. Optional. */
    int (*open)(void *state, const void *settings, const VviFormat *in, VviFormat *out);

    /* Handles one picture of format `in`, which is now the step's: to modify,
       keep, send or free. Calls vvi_next() for each picture of format `out`
       that is ready: none, one or several. A picture sent late keeps its own
       timestamp. The chain writes the colorimetry of `out` on what it sends. */
    int (*process)(void *state, VviPicture *picture, VviNext *next);

    /* The input is over: sends the pictures still held. Optional. */
    int (*finish)(void *state, VviNext *next);

    /* Called once for every step whose open was called, even if it failed.
       Optional. */
    void (*close)(void *state);
} VviStepType;

typedef struct VviChain VviChain;

/* Receives what leaves the chain, and may take the contents of picture */
typedef int (*VviReceiver)(void *context, const VviFormat *format, AVFrame *picture);

/* An empty chain that keeps the depth passes the pictures on untouched */
VviChain *vvi_chain_new(VviReceiver receiver, void *context);
void vvi_chain_free(VviChain *chain);

/* Adds a step at the end. settings is read when the chain opens and must
   still exist then. */
int vvi_chain_add(VviChain *chain, const VviStepType *type, const void *settings);

/* Opens every step, in order, for pictures of this format, with samples of
   `bits` between them: 32, 64, or 0 for the default, 32 */
int vvi_chain_open(VviChain *chain, const VviFormat *input, int bits);
/* Format of the pictures that leave the chain, once it is open: with the
   fewest bits that lose nothing, those of the source unless a step overflows */
const VviFormat *vvi_chain_format(const VviChain *chain);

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
/* Seconds of pictures the end of the chain holds back; 0 when nothing can go
   beyond black and white */
double vvi_chain_delay(const VviChain *chain);

/* Takes the contents of a picture, which must have the format given to open */
int vvi_chain_push(VviChain *chain, AVFrame *picture);
/* Empties the steps, in order, then the window */
int vvi_chain_finish(VviChain *chain);

#endif
