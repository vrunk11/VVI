/*
 * test_timeline.c - timestamps that restart or leap become continuous
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/avutil.h>

#include "../../src/io/timeline.h"
#include "check.h"

#define SECOND ((int64_t)AV_TIME_BASE)

enum { VIDEO, AUDIO, SUBTITLE, STREAMS };

/* Corrected timestamp of a packet that lasts one second */
static int64_t at(VviTimeline *timeline, int stream, int64_t seconds)
{
    int64_t stamp = seconds * SECOND;

    return (stamp + vvi_timeline_correct(timeline, stream, stream != SUBTITLE, stamp, SECOND)) / SECOND;
}

int main(void)
{
    VviTimeline timeline = { 0 };

    /* the source restarts at 0 after 8 seconds; the last sound of the first
       part comes after the first picture of the second, as in transport streams */
    CHECK(vvi_timeline_open(&timeline, STREAMS) == 0);
    for (int i = 0; i < 8; i++) {
        CHECK(at(&timeline, VIDEO, i) == i);
        if (i < 7)
            CHECK(at(&timeline, AUDIO, i) == i);
    }
    CHECK(at(&timeline, VIDEO, 0) == 8);
    CHECK(at(&timeline, AUDIO, 7) == 7);
    CHECK(at(&timeline, AUDIO, 0) == 8);
    CHECK(at(&timeline, SUBTITLE, 1) == 9);
    CHECK(at(&timeline, VIDEO, 1) == 9);
    CHECK(timeline.jumps == 1);
    vvi_timeline_close(&timeline);

    /* a leap of an hour */
    timeline = (VviTimeline){ 0 };
    CHECK(vvi_timeline_open(&timeline, STREAMS) == 0);
    CHECK(at(&timeline, VIDEO, 0) == 0 && at(&timeline, AUDIO, 0) == 0);
    CHECK(at(&timeline, VIDEO, 3600) == 1 && at(&timeline, AUDIO, 3600) == 1);
    CHECK(timeline.jumps == 1);
    vvi_timeline_close(&timeline);

    /* a long silence is not a leap */
    timeline = (VviTimeline){ 0 };
    CHECK(vvi_timeline_open(&timeline, STREAMS) == 0);
    CHECK(at(&timeline, AUDIO, 0) == 0);
    for (int i = 0; i < 30; i++)
        CHECK(at(&timeline, VIDEO, i) == i);
    CHECK(at(&timeline, AUDIO, 30) == 30);
    CHECK(timeline.jumps == 0);
    vvi_timeline_close(&timeline);
    return 0;
}
