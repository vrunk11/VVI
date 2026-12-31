/*
 * window.h - pictures held back, so that the rolloff comes and goes unnoticed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_WINDOW_H
#define VVI_WINDOW_H

#include "vvi/picture.h"
#include "rolloff.h"

/* A picture that goes beyond black or white needs a rolloff, the others do not.
   Its strength rises in a straight line before that picture and falls likewise
   after it, always at the same speed: from nothing to the whole curve in half of
   the window, in less time when less is needed. Where several pictures ask for
   it, the strongest wins. A picture leaves once half of the window that follows
   it is known. */
typedef struct VviWindow VviWindow;

/* The usual length in seconds. Half of the window is held in memory: the larger the pictures, the
   shorter it is. 10 seconds up to 1080p, then one less each time their area doubles: 8 in 4K, 6 in
   8K, and on for any larger size. */
double vvi_window_usual(int width, int height);
/* The time of a picture in seconds. Without a timestamp, it follows the one before, which was at
   `last`. */
double vvi_window_time(double last, const AVFrame *info, AVRational rate);

/* seconds: the whole window, more than 0 */
VviWindow *vvi_window_new(double seconds);
void vvi_window_free(VviWindow *window);

/* Takes the picture, even when it fails. time: in seconds, never going back.
   needed: what this picture asks for. Returns 0 or a negative AVERROR. */
int vvi_window_push(VviWindow *window, VviPicture *picture, double time, VviStrength needed);

/* The next picture that is ready, now the caller's, and the strength it gets;
   NULL if there is none. ended: nothing follows, all of them are ready. */
VviPicture *vvi_window_pop(VviWindow *window, int ended, VviStrength *strength);

#endif
