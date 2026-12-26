/*
 * platform.h - files with UTF-8 names on every system
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_PLATFORM_H
#define VVI_PLATFORM_H

int vvi_file_exists(const char *path);
/* Do both names lead to the same existing file? */
int vvi_same_file(const char *a, const char *b);
void vvi_remove_file(const char *path);

#endif
