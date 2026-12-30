/*
 * parallel.h - sharing the lines of a picture between the processors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PARALLEL_H
#define VVI_PARALLEL_H

#define VVI_MOST_THREADS 16

/* Work on part `part` out of `parts`, at the same time as the others */
typedef void (*VviPart)(void *context, int part, int parts);

/* How many parts suit this machine, VVI_MOST_THREADS at most */
int vvi_parallel_parts(void);
/* Returns when all are done. Those that get no thread are done by the caller. */
void vvi_parallel(VviPart work, void *context, int parts);

#endif
