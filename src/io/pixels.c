/*
 * pixels.c - which pixel format of an encoder is the closest to that of the source
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <libavutil/common.h>
#include <libavutil/pixdesc.h>

#include "pixels.h"
#include "../core/convert.h"

/* What each difference weighs. One bit is the unit; halving chroma is worse than any depth,
   and so on: a difference never makes up for several of the next kind. */
#define CHROMA 20
#define FAMILY 100      /* between YUV and RGB */
#define ALPHA 200
#define COLOR 400       /* grey for colours */

typedef struct Layout {
    int color, alpha, rgb;
    int chroma_w, chroma_h;     /* log2 of the subsampling */
    int depth;
} Layout;

static Layout layout_of(enum AVPixelFormat pixels)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);
    const int palette = !!(format->flags & AV_PIX_FMT_FLAG_PAL);
    Layout layout = {
        .color = format->nb_components > 2 || palette,
        .alpha = !!(format->flags & AV_PIX_FMT_FLAG_ALPHA),
        .rgb = palette || (format->flags & AV_PIX_FMT_FLAG_RGB),
        .chroma_w = format->log2_chroma_w,
        .chroma_h = format->log2_chroma_h,
        .depth = format->comp[0].depth,
    };

    /* RGB565 has 6 bits of green */
    for (int i = 1; i < format->nb_components; i++)
        layout.depth = FFMIN(layout.depth, format->comp[i].depth);
    return layout;
}

/* Formats that are not pictures in memory, or whose numbers are not whole */
static int is_special(enum AVPixelFormat pixels)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);
    const uint64_t special = AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BAYER |
                             AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_XYZ;

    return !format || (format->flags & special);
}

/* "yuvj420p" is an old name that also says the range, which VviColor does */
static int says_range(enum AVPixelFormat pixels)
{
    return !strncmp(av_get_pix_fmt_name(pixels), "yuvj", 4);
}

static VviMatch compare(enum AVPixelFormat pixels, enum AVPixelFormat candidate)
{
    VviMatch match = { .pixels = candidate };
    Layout from, to;
    int chroma;

    if (candidate == pixels)
        return match;
    if (is_special(pixels) || is_special(candidate) || says_range(candidate) ||
        (av_pix_fmt_desc_get(candidate)->flags & AV_PIX_FMT_FLAG_PAL) ||
        !vvi_convertible(pixels, candidate))
        return (VviMatch){ .pixels = AV_PIX_FMT_NONE };

    from = layout_of(pixels);
    to = layout_of(candidate);
    if (from.color && !to.color)
        match.loss += COLOR;
    if (to.color && !from.color)
        match.gain += COLOR;
    if (from.alpha && !to.alpha)
        match.loss += ALPHA;
    if (to.alpha && !from.alpha)
        match.gain += ALPHA;
    if (from.color ? to.color && from.rgb != to.rgb : to.rgb)
        match.loss += FAMILY;
    if (from.color && to.color)
        for (int i = 0; i < 2; i++) {
            chroma = i ? from.chroma_h - to.chroma_h : from.chroma_w - to.chroma_w;
            match.loss += CHROMA * FFMAX(-chroma, 0);
            match.gain += CHROMA * FFMAX(chroma, 0);
        }
    match.loss += FFMAX(from.depth - to.depth, 0);
    match.gain += FFMAX(to.depth - from.depth, 0);
    return match;
}

int vvi_match_compare(const VviMatch *a, const VviMatch *b)
{
    return a->loss != b->loss ? a->loss - b->loss : a->gain - b->gain;
}

VviMatch vvi_closest_pixels(enum AVPixelFormat pixels, const enum AVPixelFormat *list)
{
    VviMatch best = { .pixels = AV_PIX_FMT_NONE, .loss = INT_MAX };

    for (; *list != AV_PIX_FMT_NONE; list++) {
        const VviMatch match = compare(pixels, *list);

        if (match.pixels == pixels)
            return match;
        if (match.pixels != AV_PIX_FMT_NONE && vvi_match_compare(&match, &best) < 0)
            best = match;
    }
    return best;
}

void vvi_pixels_describe(enum AVPixelFormat pixels, char *text, size_t size)
{
    /* by log2 of the subsampling, across then down */
    static const char *const chroma[3][3] = {
        { "4:4:4", "4:4:0", NULL }, { "4:2:2", "4:2:0", NULL }, { "4:1:1", NULL, "4:1:0" },
    };
    const Layout layout = layout_of(pixels);
    const char *name = NULL;

    if (is_special(pixels))
        name = av_get_pix_fmt_name(pixels);
    else if (!layout.color)
        name = "grey";
    else if (layout.rgb)
        name = "RGB";
    else if (layout.chroma_w < 3 && layout.chroma_h < 3)
        name = chroma[layout.chroma_w][layout.chroma_h];
    snprintf(text, size, "%s%s, %d bits", name ? name : av_get_pix_fmt_name(pixels),
             layout.alpha ? " with alpha" : "", layout.depth);
}

void vvi_pixels_adapt_color(enum AVPixelFormat source, VviFormat *target)
{
    const Layout from = layout_of(source), to = layout_of(target->pixels);
    enum AVChromaLocation *place = &target->color.chroma_location;

    if (from.color && to.color && from.rgb != to.rgb) {
        target->color.matrix = to.rgb ? AVCOL_SPC_RGB : vvi_usual_matrix(target);
        target->color.range = to.rgb ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    }
    if (!to.color || to.rgb || (!to.chroma_w && !to.chroma_h))
        *place = from.chroma_w == to.chroma_w && from.chroma_h == to.chroma_h ?
                 *place : AVCHROMA_LOC_UNSPECIFIED;
    else if (from.chroma_h && !to.chroma_h)
        /* chroma has every line now: only its place across is left to say */
        *place = *place == AVCHROMA_LOC_UNSPECIFIED ? *place :
                 *place == AVCHROMA_LOC_CENTER || *place == AVCHROMA_LOC_TOP ||
                 *place == AVCHROMA_LOC_BOTTOM ? AVCHROMA_LOC_CENTER : AVCHROMA_LOC_LEFT;
}
