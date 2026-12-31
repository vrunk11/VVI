/*
 * parallel.h - sharing the lines of a picture between the processors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PARALLEL_H
#define VVI_PARALLEL_H

#include "vvi/picture.h"

#define VVI_MOST_THREADS 16

/* The threads are kept from one work to the next, between the first open and the last close.
   Every chain does both. Without them the caller does all the work. */
void vvi_parallel_open(void);
void vvi_parallel_close(void);

/* Work on part `part` out of `parts`, at the same time as the others */
typedef void (*VviPart)(void *context, int part, int parts);

/* How many parts suit this machine, VVI_MOST_THREADS at most */
int vvi_parallel_parts(void);
/* Returns when all are done */
void vvi_parallel(VviPart work, void *context, int parts);

/* The same for every line of every plane of a picture of this shape. part: the lines that have
   the same one are never done at the same time. */
typedef void (*VviLineWork)(void *context, int part, int plane, int y);
void vvi_parallel_lines(const VviPicture *shape, VviLineWork work, void *context);

/* The first line of a part: it ends where the next one starts */
static inline int vvi_part_start(int height, int part, int parts)
{
    return (int)((int64_t)height * part / parts);
}

#endif
