/*
 * window.c - pictures held back, so that the rolloff comes and goes unnoticed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>

#include "window.h"

typedef struct Held {
    VviPicture *picture;
    double time;
    VviStrength strength;
} Held;

struct VviWindow {
    double half;        /* seconds */
    Held *held;
    int first, count, size;
    Held last;          /* the latest one received, which may have left */
    int started;
};

double vvi_window_usual(int width, int height)
{
    const double area = (double)width * height / (1920 * 1080);

    return av_clipd(10 - log2(area), 1, 10);
}

double vvi_window_time(double last, const AVFrame *info, AVRational rate)
{
    const double step = rate.num > 0 && rate.den > 0 ? av_q2d(av_inv_q(rate)) : 1 / 25.0;

    return info->pts == AV_NOPTS_VALUE ? last + step : (double)info->pts / VVI_TICKS;
}

VviWindow *vvi_window_new(double seconds)
{
    VviWindow *window = av_mallocz(sizeof(*window));

    if (window)
        window->half = seconds / 2;
    return window;
}

void vvi_window_free(VviWindow *window)
{
    if (!window)
        return;
    for (int i = 0; i < window->count; i++)
        vvi_picture_free(window->held[window->first + i].picture);
    av_free(window->held);
    av_free(window);
}

/* Raises a strength to what a picture this far away asks for. Returns whether
   that changed anything. */
static int raise(VviStrength *strength, const VviStrength *other, double distance)
{
    int raised = 0;

    for (int i = 0; i < VVI_ENDS; i++)
        if (other->of[i] - distance > strength->of[i]) {
            strength->of[i] = other->of[i] - distance;
            raised = 1;
        }
    return raised;
}

/* Room for one more at the end */
static int make_room(VviWindow *window)
{
    if (window->first + window->count < window->size)
        return 0;
    if (window->first > window->size / 2) {
        memmove(window->held, window->held + window->first,
                window->count * sizeof(*window->held));
        window->first = 0;
    } else {
        const int size = window->size ? 2 * window->size : 64;
        Held *held = av_realloc_array(window->held, size, sizeof(*held));

        if (!held)
            return AVERROR(ENOMEM);
        window->held = held;
        window->size = size;
    }
    return 0;
}

int vvi_window_push(VviWindow *window, VviPicture *picture, double time, VviStrength needed)
{
    Held new = { picture, time, needed };
    Held *held;

    if (make_room(window) < 0) {
        vvi_picture_free(picture);
        return AVERROR(ENOMEM);
    }
    if (window->started)
        raise(&new.strength, &window->last.strength, (time - window->last.time) / window->half);
    held = window->held + window->first;
    held[window->count++] = new;
    window->last = new;
    window->started = 1;

    /* the pictures before it prepare for it; one that has enough already has
       prepared those before itself */
    for (int i = window->count - 2; i >= 0; i--)
        if (!raise(&held[i].strength, &new.strength, (time - held[i].time) / window->half))
            break;
    return 0;
}

VviPicture *vvi_window_pop(VviWindow *window, int ended, VviStrength *strength)
{
    const Held *next = window->held + window->first;

    if (!window->count || (!ended && window->last.time - next->time < window->half))
        return NULL;
    window->first++;
    window->count--;
    *strength = next->strength;
    return next->picture;
}
