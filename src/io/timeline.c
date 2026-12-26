/*
 * timeline.c - continuous timestamps from sources that restart or leap
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/avutil.h>
#include <libavutil/common.h>
#include <libavutil/mem.h>

#include "timeline.h"

/* A stream going back by more than this restarted; less is ordinary disorder */
#define JUMP_BACK (AV_TIME_BASE / 10)
/* A stream ahead of every other one by more than this leapt */
#define JUMP_AHEAD (10 * (int64_t)AV_TIME_BASE)

int vvi_timeline_open(VviTimeline *timeline, int streams)
{
    timeline->tracks = av_calloc(streams, sizeof(*timeline->tracks));
    if (!timeline->tracks)
        return AVERROR(ENOMEM);
    timeline->count = streams;
    for (int i = 0; i < streams; i++)
        timeline->tracks[i].end = AV_NOPTS_VALUE;
    return 0;
}

void vvi_timeline_close(VviTimeline *timeline)
{
    av_freep(&timeline->tracks);
    timeline->count = 0;
}

/* Where the most advanced stream ends */
static int64_t latest_end(const VviTimeline *timeline)
{
    int64_t latest = AV_NOPTS_VALUE;

    /* AV_NOPTS_VALUE is the smallest 64-bit value */
    for (int i = 0; i < timeline->count; i++)
        latest = FFMAX(latest, timeline->tracks[i].end);
    return latest;
}

int64_t vvi_timeline_correct(VviTimeline *timeline, int stream, int steady,
                             int64_t stamp, int64_t duration)
{
    int64_t latest = latest_end(timeline);
    VviTrack *track;

    /* Some inputs add streams while being read: those are not followed */
    if (stream >= timeline->count)
        return timeline->offset;
    track = &timeline->tracks[stream];
    if (stamp == AV_NOPTS_VALUE)
        return track->offset;

    /* Streams do not cross a jump at the same packet: each one keeps its
       correction until its own timestamps fit the new one better */
    if (latest != AV_NOPTS_VALUE &&
        FFABS(stamp + timeline->offset - latest) < FFABS(stamp + track->offset - latest))
        track->offset = timeline->offset;
    if (!steady)
        return track->offset;

    if ((track->end != AV_NOPTS_VALUE && stamp + track->offset < track->end - JUMP_BACK) ||
        (latest != AV_NOPTS_VALUE && stamp + track->offset > latest + JUMP_AHEAD)) {
        track->offset = (track->end != AV_NOPTS_VALUE ? track->end : latest) - stamp;
        timeline->offset = track->offset;
        timeline->jumps++;
    }
    track->end = stamp + track->offset + duration;
    return track->offset;
}
