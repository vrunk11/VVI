/*
 * memory.h - the memory of pictures, kept from one to the next
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_MEMORY_H
#define VVI_MEMORY_H

#include <stddef.h>

#include <libavutil/frame.h>

/* Asking the system for the memory of a picture takes longer than most of what is done with it.
   Blocks are kept between the first open and the last close; every chain does both. */
void vvi_memory_open(void);
void vvi_memory_close(void);

/* Aligned for vector instructions, contents undefined; NULL when there is no memory */
void *vvi_block_new(size_t size);
void vvi_block_free(void *block);

/* av_frame_get_buffer() with this memory */
int vvi_frame_get_buffer(AVFrame *frame);

#endif
