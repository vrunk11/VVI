/*
 * test_cadence.c - what the variant asked for does to the times
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdint.h>

#include "../../src/core/cadence.h"
#include "check.h"
#include "vvi/format.h"
#include "vvi/transcode.h"

static const struct Case {
    const char *variant;
    AVRational rate, stretch;       /* stretch 0/1: refused */
} cases[] = {
    { "integer", { 24000, 1001 }, { 1000, 1001 } },
    { "integer", { 30000, 1001 }, { 1000, 1001 } },
    { "integer", { 60000, 1001 }, { 1000, 1001 } },
    { "integer", { 120000, 1001 }, { 1000, 1001 } },
    { "integer", { 24, 1 }, { 1, 1 } },
    { "integer", { 25, 1 }, { 1, 1 } },
    { "decimal", { 24, 1 }, { 1001, 1000 } },
    { "decimal", { 60, 1 }, { 1001, 1000 } },
    { "decimal", { 120, 1 }, { 1001, 1000 } },
    { "decimal", { 24000, 1001 }, { 1, 1 } },
    /* rates written with few digits */
    { "integer", { 2997, 125 }, { 1000, 1001 } },
    { "decimal", { 2398, 100 }, { 1, 1 } },
    { "decimal", { 11988, 100 }, { 1, 1 } },
    /* neither variant, unknown, the unit of the timestamps */
    { "integer", { 25, 2 }, { 0, 1 } },
    { "integer", { 2701, 100 }, { 0, 1 } },
    { "decimal", { 0, 1 }, { 0, 1 } },
    { "decimal", { 1000, 1 }, { 0, 1 } },
    { "24", { 24, 1 }, { 0, 1 } },
};

int main(void)
{
    /* pictures per second that last a whole number of units */
    static const AVRational exact[] = {
        { 24000, 1001 }, { 24, 1 }, { 25, 1 }, { 30000, 1001 }, { 30, 1 }, { 48000, 1001 },
        { 48, 1 }, { 50, 1 }, { 60000, 1001 }, { 60, 1 }, { 90, 1 }, { 100, 1 },
        { 120000, 1001 }, { 120, 1 }, { 144, 1 }, { 240, 1 }, { 1000, 1 }, { 90000, 1 },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        const struct Case *test = &cases[i];
        AVRational stretch = { 0, 1 };
        const int ret = vvi_cadence(test->variant, test->rate, &stretch);

        if ((ret < 0) != !test->stretch.num || av_cmp_q(stretch, test->stretch)) {
            fprintf(stderr, "%s from %d/%d: %d, times %d/%d\n", test->variant, test->rate.num,
                    test->rate.den, ret, stretch.num, stretch.den);
            return 1;
        }
    }
    CHECK(vvi_cadence_valid("integer") && vvi_cadence_valid("decimal"));
    CHECK(!vvi_cadence_valid("") && !vvi_cadence_valid("119.88"));
    for (size_t i = 0; i < sizeof(exact) / sizeof(*exact); i++)
        CHECK((int64_t)VVI_TICKS * exact[i].den % exact[i].num == 0);
    return 0;
}
