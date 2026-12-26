/*
 * format.c - what the pictures have in common: size, pixels, rate, colorimetry
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include "vvi/format.h"

VviColor vvi_color_of(const AVFrame *picture)
{
    VviColor color = {
        .range = picture->color_range,
        .primaries = picture->color_primaries,
        .transfer = picture->color_trc,
        .matrix = picture->colorspace,
        .chroma_location = picture->chroma_location,
    };
    const AVFrameSideData *data;

    data = av_frame_get_side_data(picture, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    if (data) {
        color.has_mastering = 1;
        color.mastering = *(const AVMasteringDisplayMetadata *)data->data;
    }
    data = av_frame_get_side_data(picture, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (data) {
        color.has_light = 1;
        color.light = *(const AVContentLightMetadata *)data->data;
    }
    return color;
}

void vvi_color_apply(const VviColor *color, AVFrame *picture)
{
    picture->color_range = color->range;
    picture->color_primaries = color->primaries;
    picture->color_trc = color->transfer;
    picture->colorspace = color->matrix;
    picture->chroma_location = color->chroma_location;
    if (!color->has_mastering)
        av_frame_remove_side_data(picture, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    if (!color->has_light)
        av_frame_remove_side_data(picture, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
}

int vvi_color_equal(const VviColor *a, const VviColor *b)
{
    return a->range == b->range && a->primaries == b->primaries &&
           a->transfer == b->transfer && a->matrix == b->matrix &&
           a->chroma_location == b->chroma_location;
}
