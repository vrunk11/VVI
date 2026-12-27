/*
 * test_pixels.c - the closest format of a list: the same, or better, or the least bad
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <string.h>

#include <libavutil/pixdesc.h>

#include "../../src/io/pixels.h"
#include "check.h"

#define END AV_PIX_FMT_NONE

typedef enum Kind { SAME, BETTER, WORSE } Kind;

static const struct Case {
    enum AVPixelFormat source;
    enum AVPixelFormat list[6];
    enum AVPixelFormat expected;
    Kind kind;
} cases[] = {
    /* the same, even laid out in another way, before anything better */
    { AV_PIX_FMT_YUV420P, { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV420P, END },
      AV_PIX_FMT_YUV420P, SAME },
    { AV_PIX_FMT_UYVY422, { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV422P, END },
      AV_PIX_FMT_YUV422P, SAME },
    { AV_PIX_FMT_BGR24, { AV_PIX_FMT_YUV444P, AV_PIX_FMT_GBRP, END }, AV_PIX_FMT_GBRP, SAME },
    /* better: 4:1:1 has all its lines, 4:2:0 would lose some of them */
    { AV_PIX_FMT_YUV411P, { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV422P, END },
      AV_PIX_FMT_YUV422P, BETTER },
    { AV_PIX_FMT_YUV420P, { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV422P, END },
      AV_PIX_FMT_YUV422P, BETTER },
    { AV_PIX_FMT_YUV420P, { AV_PIX_FMT_YUV422P10, AV_PIX_FMT_YUV444P10, END },
      AV_PIX_FMT_YUV422P10, BETTER },
    { AV_PIX_FMT_YUV440P, { AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV444P, END },
      AV_PIX_FMT_YUV444P, BETTER },
    { AV_PIX_FMT_YUV420P9, { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P12, AV_PIX_FMT_YUV420P10,
      END }, AV_PIX_FMT_YUV420P10, BETTER },
    { AV_PIX_FMT_GRAY8, { AV_PIX_FMT_YUV420P, END }, AV_PIX_FMT_YUV420P, BETTER },
    /* worse */
    { AV_PIX_FMT_YUV422P10, { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10, END },
      AV_PIX_FMT_YUV420P10, WORSE },
    { AV_PIX_FMT_YUV422P10, { AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV420P10, END },
      AV_PIX_FMT_YUV422P, WORSE },
    { AV_PIX_FMT_GBRP, { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV444P, END },
      AV_PIX_FMT_YUV444P, WORSE },
    { AV_PIX_FMT_YUV444P, { AV_PIX_FMT_GBRP, END }, AV_PIX_FMT_GBRP, WORSE },
    { AV_PIX_FMT_YUVA420P, { AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV420P, END },
      AV_PIX_FMT_YUV420P, WORSE },
    /* a name that says full range is only for sources that have it */
    { AV_PIX_FMT_YUV420P, { AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV422P, END },
      AV_PIX_FMT_YUV422P, BETTER },
};

static int check(const struct Case *test)
{
    const VviMatch match = vvi_closest_pixels(test->source, test->list);
    const Kind kind = match.loss ? WORSE : match.gain ? BETTER : SAME;

    if (match.pixels != test->expected || kind != test->kind) {
        const char *name = av_get_pix_fmt_name(match.pixels);

        fprintf(stderr, "%s: %s, loss %d, gain %d\n", av_get_pix_fmt_name(test->source),
                name ? name : "none", match.loss, match.gain);
        return 1;
    }
    return 0;
}

int main(void)
{
    const enum AVPixelFormat special[] = { AV_PIX_FMT_VAAPI, AV_PIX_FMT_BAYER_BGGR8, END };
    VviFormat target = {
        .pixels = AV_PIX_FMT_YUV422P, .height = 576,
        .color = { .range = AVCOL_RANGE_MPEG, .matrix = AVCOL_SPC_BT709,
                   .chroma_location = AVCHROMA_LOC_TOPLEFT },
    };
    char text[64];
    int failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        failures += check(&cases[i]);
    CHECK(!failures);
    CHECK(vvi_closest_pixels(AV_PIX_FMT_YUV420P, special).pixels == AV_PIX_FMT_NONE);

    vvi_pixels_describe(AV_PIX_FMT_YUV411P, text, sizeof(text));
    CHECK(!strcmp(text, "4:1:1, 8 bits"));
    vvi_pixels_describe(AV_PIX_FMT_GBRAP12, text, sizeof(text));
    CHECK(!strcmp(text, "RGB with alpha, 12 bits"));

    /* only the place of chroma changes when both are YUV */
    vvi_pixels_adapt_color(AV_PIX_FMT_YUV420P, &target);
    CHECK(target.color.matrix == AVCOL_SPC_BT709 && target.color.range == AVCOL_RANGE_MPEG);
    CHECK(target.color.chroma_location == AVCHROMA_LOC_LEFT);
    target.pixels = AV_PIX_FMT_GBRP;
    vvi_pixels_adapt_color(AV_PIX_FMT_YUV420P, &target);
    CHECK(target.color.matrix == AVCOL_SPC_RGB && target.color.range == AVCOL_RANGE_JPEG);
    target.pixels = AV_PIX_FMT_YUV444P;
    vvi_pixels_adapt_color(AV_PIX_FMT_GBRP, &target);
    CHECK(target.color.matrix == AVCOL_SPC_BT470BG && target.color.range == AVCOL_RANGE_MPEG);
    return 0;
}
