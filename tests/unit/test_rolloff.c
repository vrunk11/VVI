/*
 * test_rolloff.c - the curve keeps what is beyond white, in order, and leaves the rest alone
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include "../../src/core/rolloff.h"
#include "check.h"

/* In 8-bit codes: full range, then limited range */
static const double ends[][2] = { { 255, 255 }, { 235, 255 } };

int main(void)
{
    for (int i = 0; i < 2; i++) {
        const double white = ends[i][0], end = ends[i][1], room = 0.06 * white;
        const VviRolloff curve = vvi_rolloff(white, end, room, 1);
        const VviRolloff clip = vvi_rolloff(white, end, room, 0);
        double before = vvi_rolloff_apply(&curve, -50);

        CHECK(curve.knee > white / 2 && curve.knee < white);
        CHECK(vvi_rolloff_apply(&curve, curve.knee) == curve.knee);
        CHECK(vvi_rolloff_apply(&curve, 100) == 100);
        CHECK(fabs(vvi_rolloff_apply(&curve, white) - (white - room)) < 1e-9);
        for (double value = -49.75; value < 2000; value += 0.25) {
            const double after = vvi_rolloff_apply(&curve, value);

            /* always up, without a jump, never past the end */
            CHECK(after > before && after - before <= 0.25 + 1e-9 && after < end);
            /* more than half a code between two levels of the source */
            CHECK(value > end || after - before > 0.125);
            before = after;
        }
        /* strengths that change evenly move the values of the source evenly */
        for (double value = 0; value <= end; value += 0.25)
            for (double strength = 0; strength <= 1; strength += 0.125) {
                const VviRolloff part = vvi_rolloff(white, end, room, strength);
                const double lost = value - vvi_rolloff_apply(&curve, value);

                CHECK(fabs(value - vvi_rolloff_apply(&part, value) - strength * lost) < 1e-9);
            }
        CHECK(vvi_rolloff_apply(&clip, white) == white);
        CHECK(vvi_rolloff_apply(&clip, end) == end && vvi_rolloff_apply(&clip, 1e6) == end);
    }
    return 0;
}
