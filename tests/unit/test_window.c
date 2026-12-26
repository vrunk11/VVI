/*
 * test_window.c - the strength rises before a picture that needs it and falls after it
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include <libavutil/pixfmt.h>

#include "../../src/core/window.h"
#include "check.h"

#define PICTURES 750
#define RATE 25
#define HALF 5.0

/* At this second, whites and blacks need this much */
static const struct Peak {
    int second;
    double whites, blacks;
} peaks[] = { { 4, 0.2, 0 }, { 10, 1, 0.5 }, { 12, 0.3, 1 }, { 21, 0.5, 0 }, { 29, 1, 1 } };

#define PEAKS (int)(sizeof(peaks) / sizeof(*peaks))

/* The definition, looked up over the whole film */
static double expected(int picture, int blacks)
{
    double strength = 0;

    for (int i = 0; i < PEAKS; i++) {
        const double needed = blacks ? peaks[i].blacks : peaks[i].whites;
        const double distance = fabs((double)picture / RATE - peaks[i].second);

        strength = fmax(strength, needed - distance / HALF);
    }
    return strength;
}

int main(void)
{
    const VviFormat format = { .width = 16, .height = 16, .bits = 32, .pixels = AV_PIX_FMT_GRAY8 };
    VviWindow *window = vvi_window_new(2 * HALF);
    VviStrength strength;
    VviPicture *picture;
    int left = 0;

    CHECK(window && !vvi_window_pop(window, 1, &strength));
    for (int i = 0; i <= PICTURES; i++) {
        const int ended = i == PICTURES;

        if (!ended) {
            VviStrength needed = { { 0 } };

            for (int k = 0; k < PEAKS; k++)
                if (i == peaks[k].second * RATE) {
                    needed.of[VVI_WHITES] = peaks[k].whites;
                    needed.of[VVI_BLACKS] = peaks[k].blacks;
                }
            CHECK(picture = vvi_picture_new(&format, NULL));
            picture->info->pts = i;
            CHECK(vvi_window_push(window, picture, (double)i / RATE, needed) == 0);
        }
        while ((picture = vvi_window_pop(window, ended, &strength))) {
            CHECK(picture->info->pts == left);
            CHECK(fabs(strength.of[VVI_WHITES] - expected(left, 0)) < 1e-9);
            CHECK(fabs(strength.of[VVI_BLACKS] - expected(left, 1)) < 1e-9);
            CHECK(strength.of[VVI_CHROMA] == 0);
            vvi_picture_free(picture);
            left++;
        }
        /* half of the window in memory, and the picture that completes it */
        CHECK(ended || i + 1 - left <= HALF * RATE + 1);
    }
    CHECK(left == PICTURES);
    vvi_window_free(window);

    /* pictures still held are freed */
    CHECK(window = vvi_window_new(10));
    CHECK(vvi_window_push(window, vvi_picture_new(&format, NULL), 0, (VviStrength){ { 0 } }) == 0);
    vvi_window_free(window);
    return 0;
}
