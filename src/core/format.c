/*
 * format.c - what the pictures have in common: size, pixels, rate, colorimetry
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/pixdesc.h>

#include "vvi/format.h"
#include "light.h"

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

unsigned vvi_differences(const VviFormat *format, const VviFormat *target)
{
    const uint64_t rgb = AV_PIX_FMT_FLAG_RGB;
    const AVPixFmtDescriptor *a = av_pix_fmt_desc_get(format->pixels);
    const AVPixFmtDescriptor *b = av_pix_fmt_desc_get(target->pixels);
    const VviColor *from = &format->color, *to = &target->color;
    unsigned differences = 0;

    if (a->nb_components != b->nb_components || a->log2_chroma_w != b->log2_chroma_w ||
        a->log2_chroma_h != b->log2_chroma_h || from->chroma_location != to->chroma_location)
        differences |= VVI_LAYOUT;
    if ((a->flags & rgb) != (b->flags & rgb) || from->matrix != to->matrix ||
        from->range != to->range)
        differences |= VVI_MATRIX;
    if (from->primaries != to->primaries || from->transfer != to->transfer)
        differences |= VVI_LIGHT;
    if (target->frame_rate.num > 0 && av_cmp_q(format->frame_rate, target->frame_rate))
        differences |= VVI_RATE;
    return differences;
}

enum AVColorSpace vvi_usual_matrix(const VviFormat *format)
{
    switch (format->color.primaries) {
    case AVCOL_PRI_BT2020:
        return AVCOL_SPC_BT2020_NCL;
    case AVCOL_PRI_BT470BG:
        return AVCOL_SPC_BT470BG;
    case AVCOL_PRI_SMPTE170M:
        return AVCOL_SPC_SMPTE170M;
    case AVCOL_PRI_BT709:
        return AVCOL_SPC_BT709;
    default:
        /* BT.601 for the sizes of PAL and NTSC, BT.709 above, be it only in width: a wide film
           without its black bars has few lines */
        return format->height > 576 || format->width > 1024 ? AVCOL_SPC_BT709 :
               format->height > 486 ? AVCOL_SPC_BT470BG : AVCOL_SPC_SMPTE170M;
    }
}

/* Light itself, and what is left to grade, are not made for a screen */
static int for_screens(enum AVColorTransferCharacteristic transfer)
{
    switch (transfer) {
    case AVCOL_TRC_SMPTE428:
    case AVCOL_TRC_LINEAR:
    case AVCOL_TRC_LOG:
    case AVCOL_TRC_LOG_SQRT:
        return 0;
    default:
        return 1;
    }
}

void vvi_color_complete(VviFormat *format)
{
    const uint64_t rgb = AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL;
    const enum AVColorPrimaries primaries = vvi_light_primaries(format);
    VviColor *color = &format->color;

    /* players would guess it from the primaries */
    if (color->matrix == AVCOL_SPC_UNSPECIFIED)
        color->matrix = av_pix_fmt_desc_get(format->pixels)->flags & rgb ? AVCOL_SPC_RGB :
                                                                           vvi_usual_matrix(format);
    if (color->transfer == AVCOL_TRC_UNSPECIFIED)
        color->transfer = AVCOL_TRC_BT709;
    color->primaries = primaries;
}

int vvi_color_widen(VviFormat *format, enum AVColorPrimaries wide)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(format->pixels);
    const enum AVColorPrimaries own = vvi_light_primaries(format);
    const int hdr = format->color.transfer == AVCOL_TRC_SMPTE2084 ||
                    format->color.transfer == AVCOL_TRC_ARIB_STD_B67;

    /* HDR is seldom in what is usual for SDR: nothing is guessed of it */
    if (hdr && own != format->color.primaries)
        return 0;
    if (!layout || (layout->nb_components < 3 && !(layout->flags & AV_PIX_FMT_FLAG_PAL)) ||
        !for_screens(format->color.transfer) || vvi_wider_primaries(own, wide) == own)
        return 0;
    vvi_color_complete(format);
    format->color.primaries = wide;
    return 1;
}
