/*
 * picture.c - a picture inside the chain: wide integer samples, whatever the source
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "vvi/picture.h"
#include "memory.h"

/* Lines take a multiple of this many bytes, for vector instructions */
#define ALIGNMENT 64

VviPicture *vvi_picture_new(const VviFormat *format, const AVFrame *from)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(format->pixels);
    const int bytes = format->bits / 8;
    VviPicture *picture = av_mallocz(sizeof(*picture));

    if (!picture)
        return NULL;
    picture->bits = format->bits;
    picture->count = layout->nb_components;
    picture->info = av_frame_alloc();
    if (!picture->info || (from && av_frame_copy_props(picture->info, from) < 0))
        goto fail;
    picture->info->sample_aspect_ratio = format->sample_aspect;
    vvi_color_apply(&format->color, picture->info);

    for (int i = 0; i < picture->count; i++) {
        VviPlane *plane = &picture->planes[i];
        int chroma = i == 1 || i == 2;

        plane->width = AV_CEIL_RSHIFT(format->width, chroma ? layout->log2_chroma_w : 0);
        plane->height = AV_CEIL_RSHIFT(format->height, chroma ? layout->log2_chroma_h : 0);
        plane->stride = FFALIGN((ptrdiff_t)plane->width * bytes, ALIGNMENT) / bytes;
        plane->data = vvi_block_new((size_t)plane->height * plane->stride * bytes);
        if (!plane->data)
            goto fail;
    }
    return picture;

fail:
    vvi_picture_free(picture);
    return NULL;
}

VviPicture *vvi_picture_copy(const VviPicture *picture)
{
    VviPicture *copy = av_mallocz(sizeof(*copy));

    if (!copy)
        return NULL;
    *copy = *picture;
    /* no av_frame_clone(): it refuses a frame without samples */
    copy->info = av_frame_alloc();
    if (copy->info && av_frame_copy_props(copy->info, picture->info) < 0)
        av_frame_free(&copy->info);
    for (int i = 0; i < picture->count; i++) {
        const VviPlane *plane = &picture->planes[i];
        const size_t size = plane->height * plane->stride * (picture->bits / 8);

        if ((copy->planes[i].data = vvi_block_new(size)))
            memcpy(copy->planes[i].data, plane->data, size);
    }
    for (int i = 0; i < copy->count; i++)
        if (!copy->info || !copy->planes[i].data) {
            vvi_picture_free(copy);
            return NULL;
        }
    return copy;
}

void vvi_picture_free(VviPicture *picture)
{
    if (!picture)
        return;
    av_frame_free(&picture->info);
    for (int i = 0; i < picture->count; i++)
        vvi_block_free(picture->planes[i].data);
    av_free(picture);
}

void vvi_picture_part(VviPicture *picture, int part, int parts)
{
    AVFrame *info = picture->info;
    /* both ends are rounded, so that the parts always touch */
    const int64_t start = av_rescale(info->duration, part, parts);
    const int64_t end = av_rescale(info->duration, part + 1, parts);

    info->pts += start;
    info->duration = end - start;
}

void vvi_picture_extend(VviPicture *picture, const VviPicture *replaced)
{
    picture->info->duration = replaced->info->pts + replaced->info->duration - picture->info->pts;
}
