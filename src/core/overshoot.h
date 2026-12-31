/*
 * overshoot.h - brings back what goes beyond black and white before the steps that follow
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_OVERSHOOT_H
#define VVI_OVERSHOOT_H

#include "vvi/chain.h"

typedef struct VviOvershootSettings {
    double window;      /* as for vvi_chain_set_window(); 0: by the size of the pictures */
} VviOvershootSettings;

/* The end of the chain does this for all the steps, while it rounds. This one is for a step that
   wants pictures between black and white: it goes just before. The curve and the window are the
   same, and nothing is rounded to the depth of the output. When nothing before it goes beyond,
   the pictures go straight through. */
extern const VviStepType vvi_overshoot;

#endif
