/*
 * convert.c - the conversion of last resort, by libswscale
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#include "convert.h"
#include "memory.h"

struct VviConvert {
    struct SwsContext *scaler;
    VviFormat to;
};

static int is_rgb(enum AVPixelFormat pixels)
{
    return !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB);
}

int vvi_convertible(enum AVPixelFormat from, enum AVPixelFormat to)
{
    return sws_isSupportedInput(from) && sws_isSupportedOutput(to);
}

VviConvert *vvi_convert_new(const VviFormat *to)
{
    VviConvert *convert = av_mallocz(sizeof(*convert));

    if (!convert)
        return NULL;
    convert->to = *to;
    convert->scaler = sws_alloc_context();
    if (!convert->scaler) {
        vvi_convert_free(convert);
        return NULL;
    }
    /* exact: without the shortcut that repeats the lines of chroma of 4:1:0, and with the
       same result on every processor */
    convert->scaler->flags = SWS_BITEXACT | SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT |
                             SWS_FULL_CHR_H_INP;
    convert->scaler->threads = 0;
    return convert;
}

void vvi_convert_free(VviConvert *convert)
{
    if (!convert)
        return;
    sws_free_context(&convert->scaler);
    av_free(convert);
}

/* When nothing is said, video has its chroma on the left; libswscale would take the middle */
static void place_chroma(AVFrame *frame)
{
    if (frame->chroma_location == AVCHROMA_LOC_UNSPECIFIED)
        frame->chroma_location = AVCHROMA_LOC_LEFT;
}

/* What does not change is not told to libswscale, which refuses values it does not know */
static void hide_equal(AVFrame *a, AVFrame *b)
{
    if (a->color_primaries == b->color_primaries && a->color_trc == b->color_trc) {
        a->color_primaries = b->color_primaries = AVCOL_PRI_UNSPECIFIED;
        a->color_trc = b->color_trc = AVCOL_TRC_UNSPECIFIED;
    }
    if (a->colorspace == b->colorspace)
        a->colorspace = b->colorspace = AVCOL_SPC_UNSPECIFIED;
}

int vvi_convert(VviConvert *convert, AVFrame *picture)
{
    AVFrame *made = av_frame_alloc();
    int ret = made ? av_frame_copy_props(made, picture) : AVERROR(ENOMEM);

    if (ret >= 0) {
        made->format = convert->to.pixels;
        made->width = picture->width;
        made->height = picture->height;
        vvi_color_apply(&convert->to.color, made);
        /* without a matrix, the usual one makes RGB of YUV */
        if (is_rgb(convert->to.pixels) && !is_rgb(picture->format) &&
            picture->colorspace == AVCOL_SPC_UNSPECIFIED)
            picture->colorspace = vvi_usual_matrix(&convert->to);
        hide_equal(made, picture);
        place_chroma(made);
        place_chroma(picture);
        ret = vvi_frame_get_buffer(made);
    }
    if (ret >= 0)
        ret = sws_scale_frame(convert->scaler, made, picture);
    if (ret >= 0) {
        vvi_color_apply(&convert->to.color, made);
        av_frame_unref(picture);
        av_frame_move_ref(picture, made);
    }
    av_frame_free(&made);
    return ret < 0 ? ret : 0;
}
