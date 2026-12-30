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

VviPicture *vvi_field_take(const VviPicture *picture, const VviFormat *format)
{
    const int first = format->field == VVI_BOTTOM;
    VviPicture *field = vvi_picture_new(format, picture->info);

    for (int i = 0; field && i < field->count; i++) {
        const VviPlane *plane = &field->planes[i];
        const int height = picture->planes[i].height;

        for (int y = 0; y < plane->height; y++) {
            int from = 2 * y + first;

            while (from >= height)
                from -= from > 1 ? 2 : 1;
            memcpy(line_of(field, i, y), line_of(picture, i, from),
                   plane->width * (size_t)(field->bits / 8));
        }
    }
    if (field)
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
    const VviPicture *top, *bottom;

    *whole = NULL;
    if (!vvi_weaver_waits(weaver) || weaver->field == field) {
        const int ret = av_fifo_write(weaver->waiting, &picture, 1);

        if (ret < 0)
            vvi_picture_free(picture);
        weaver->field = field;
        return ret;
    }
    av_fifo_read(weaver->waiting, &other, 1);
    top = field == VVI_TOP ? picture : other;
    bottom = field == VVI_TOP ? other : picture;
    made = vvi_picture_new(format, top->info);
    for (int i = 0; made && i < made->count; i++)
        for (int y = 0; y < made->planes[i].height; y++)
            memcpy(line_of(made, i, y), line_of(y % 2 ? bottom : top, i, y / 2),
                   made->planes[i].width * (size_t)(made->bits / 8));
    if (made)
        made->info->flags |= AV_FRAME_FLAG_INTERLACED;
    vvi_picture_free(other);
    vvi_picture_free(picture);
    *whole = made;
    return made ? 0 : AVERROR(ENOMEM);
}
