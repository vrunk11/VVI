/*
 * timeline.h - continuous timestamps from sources that restart or leap
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_TIMELINE_H
#define VVI_TIMELINE_H

#include <stdint.h>

/* Every time here is in AV_TIME_BASE units */
typedef struct VviTrack {
    int64_t end;        /* where the last packet ends, corrected */
    int64_t offset;     /* correction applied to this stream */
} VviTrack;

typedef struct VviTimeline {
    VviTrack *tracks;
    int count;
    int64_t offset;     /* correction since the last jump */
    int64_t jumps;      /* jumps repaired */
} VviTimeline;

int vvi_timeline_open(VviTimeline *timeline, int streams);
void vvi_timeline_close(VviTimeline *timeline);

/* Returns what to add to the timestamps of a packet. stamp may be
   AV_NOPTS_VALUE. steady: the packets of this stream normally follow each
   other, so that it can reveal a jump; not the case of subtitles. */
int64_t vvi_timeline_correct(VviTimeline *timeline, int stream, int steady,
                             int64_t stamp, int64_t duration);

#endif
