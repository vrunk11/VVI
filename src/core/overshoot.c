/*
 * overshoot.c - brings back what goes beyond black and white before the steps that follow
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/error.h>

#include "overshoot.h"
#include "pack.h"
#include "window.h"

typedef struct State {
    VviFormat in;
    VviWindow *window;      /* NULL: nothing goes beyond */
    double time;            /* of the last picture */
} State;

static int open_overshoot(void *opaque, const void *opaque_settings, const VviFormat *in,
                          const VviFormat *target, VviFormat *out)
{
    State *state = opaque;
    const VviOvershootSettings *settings = opaque_settings;
    const double seconds = settings->window > 0 ? settings->window :
                                                  vvi_window_usual(in->width, in->height);

    (void)target;
    state->in = *in;
    if (!in->overflow)
        return 0;
    out->overflow = VVI_INSIDE;
    out->delay += seconds / 2;
    state->window = vvi_window_new(seconds);
    return state->window ? 0 : AVERROR(ENOMEM);
}

static int send_ready(State *state, int ended, VviNext *next)
{
    VviPicture *picture;
    VviStrength strength;
    int ret = 0;

    while (ret >= 0 && (picture = vvi_window_pop(state->window, ended, &strength))) {
        vvi_roll_off(picture, &state->in, strength);
        ret = vvi_next(next, picture);
    }
    return ret;
}

static int process_overshoot(void *opaque, VviPicture *picture, VviNext *next)
{
    State *state = opaque;
    VviStrength needed;
    int ret;

    if (!state->window)
        return vvi_next(next, picture);
    needed = vvi_strength_needed(picture, &state->in, state->in.pixels);
    state->time = vvi_window_time(state->time, picture->info, state->in.frame_rate);
    ret = vvi_window_push(state->window, picture, state->time, needed);
    return ret < 0 ? ret : send_ready(state, 0, next);
}

static int finish_overshoot(void *opaque, VviNext *next)
{
    State *state = opaque;

    return state->window ? send_ready(state, 1, next) : 0;
}

static void close_overshoot(void *opaque)
{
    State *state = opaque;

    vvi_window_free(state->window);
}

/* Both fields together: they are shown as one picture, and get the same strength */
const VviStepType vvi_overshoot = {
    "overshoot", sizeof(State), open_overshoot, process_overshoot, finish_overshoot,
    close_overshoot, 1
};
