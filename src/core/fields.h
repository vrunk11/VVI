/*
 * fields.h - taking the two fields of an interlaced picture apart, and weaving them again
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_FIELDS_H
#define VVI_FIELDS_H

#include "vvi/picture.h"

/* The format of one field, VVI_TOP or VVI_BOTTOM, of such pictures: half of the lines. With an
   odd number of them both have the same height, the last one of the bottom field is repeated. */
VviFormat vvi_field_format(const VviFormat *whole, enum VviField field);

/* A copy of one field, which is no longer marked as interlaced. `format` is its own, from the
   function above. NULL when there is no memory. */
VviPicture *vvi_field_take(const VviPicture *picture, const VviFormat *format);

/* Fields that wait for the other one */
typedef struct VviWeaver VviWeaver;

VviWeaver *vvi_weaver_new(void);
void vvi_weaver_free(VviWeaver *weaver);
/* Is a field left alone? */
int vvi_weaver_waits(const VviWeaver *weaver);
/* Takes a field, even when it fails. *whole is the picture it completes, in this format and
   marked as interlaced, or NULL. The fields of each kind come in order, one kind may be
   ahead of the other. Returns 0 or a negative AVERROR. */
int vvi_weaver_push(VviWeaver *weaver, enum VviField field, VviPicture *picture,
                    const VviFormat *format, VviPicture **whole);

#endif
