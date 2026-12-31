/*
 * fields.c - taking the two fields of an interlaced picture apart, and weaving them again
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/error.h>
#include <libavutil/fifo.h>
#include <libavutil/mem.h>

#include "fields.h"
#include "parallel.h"

struct VviWeaver {
    AVFifo *waiting;        /* pictures, all of the same field */
    enum VviField field;    /* which one */
};

VviFormat vvi_field_format(const VviFormat *whole, enum VviField field)
{
    VviFormat format = *whole;

    format.height = (whole->height + 1) / 2;
    format.field = field;
    return format;
}

static uint8_t *line_of(const VviPicture *picture, int plane, int y)
{
    const VviPlane *from = &picture->planes[plane];

    return (uint8_t *)from->data + y * from->stride * (picture->bits / 8);
}

/* A whole picture and its fields */
typedef struct Apart {
    const VviPicture *whole;
    const VviPicture *fields[2];    /* the top one first */
} Apart;

static void copy_line(const VviPicture *to, int y, const VviPicture *from, int from_y, int plane)
{
    memcpy(line_of(to, plane, y), line_of(from, plane, from_y),
           to->planes[plane].width * (size_t)(to->bits / 8));
}

static void take_line(void *context, int part, int plane, int y)
{
    const Apart *apart = context;
    const int first = !apart->fields[0], height = apart->whole->planes[plane].height;
    int from = 2 * y + first;

    (void)part;
    while (from >= height)
        from -= from > 1 ? 2 : 1;
    copy_line(apart->fields[first], y, apart->whole, from, plane);
}

static void weave_line(void *context, int part, int plane, int y)
{
    const Apart *apart = context;

    (void)part;
    copy_line(apart->whole, y, apart->fields[y % 2], y / 2, plane);
}

VviPicture *vvi_field_take(const VviPicture *picture, const VviFormat *format)
{
    VviPicture *field = vvi_picture_new(format, picture->info);
    Apart apart = { .whole = picture };

    if (!field)
        return NULL;
    apart.fields[format->field == VVI_BOTTOM] = field;
    vvi_parallel_lines(field, take_line, &apart);
    field->info->flags &= ~AV_FRAME_FLAG_INTERLACED;
    return field;
}

VviWeaver *vvi_weaver_new(void)
{
    VviWeaver *weaver = av_mallocz(sizeof(*weaver));

    if (weaver)
        weaver->waiting = av_fifo_alloc2(4, sizeof(VviPicture *), AV_FIFO_FLAG_AUTO_GROW);
    if (weaver && !weaver->waiting)
        av_freep(&weaver);
    return weaver;
}

void vvi_weaver_free(VviWeaver *weaver)
{
    VviPicture *picture;

    if (!weaver)
        return;
    while (av_fifo_read(weaver->waiting, &picture, 1) >= 0)
        vvi_picture_free(picture);
    av_fifo_freep2(&weaver->waiting);
    av_free(weaver);
}

int vvi_weaver_waits(const VviWeaver *weaver)
{
    return weaver && av_fifo_can_read(weaver->waiting) > 0;
}

int vvi_weaver_push(VviWeaver *weaver, enum VviField field, VviPicture *picture,
                    const VviFormat *format, VviPicture **whole)
{
    VviPicture *other, *made;
    Apart apart;

    *whole = NULL;
    if (!vvi_weaver_waits(weaver) || weaver->field == field) {
        const int ret = av_fifo_write(weaver->waiting, &picture, 1);

        if (ret < 0)
            vvi_picture_free(picture);
        weaver->field = field;
        return ret;
    }
    av_fifo_read(weaver->waiting, &other, 1);
    apart.fields[0] = field == VVI_TOP ? picture : other;
    apart.fields[1] = field == VVI_TOP ? other : picture;
    apart.whole = made = vvi_picture_new(format, apart.fields[0]->info);
    if (made) {
        vvi_parallel_lines(made, weave_line, &apart);
        made->info->flags |= AV_FRAME_FLAG_INTERLACED;
    }
    vvi_picture_free(other);
    vvi_picture_free(picture);
    *whole = made;
    return made ? 0 : AVERROR(ENOMEM);
}
