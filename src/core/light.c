/*
 * light.c - from the numbers of a picture to its colours and back, for steps that change them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>
#include <stdio.h>

#include <libavutil/common.h>
#include <libavutil/csp.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "chroma.h"
#include "light.h"
#include "pack.h"
#include "parallel.h"

/* SMPTE ST 2084 */
#define PQ_M1 (2610.0 / 16384)
#define PQ_M2 (2523.0 / 4096 * 128)
#define PQ_C1 (3424.0 / 4096)
#define PQ_C2 (2413.0 / 4096 * 32)
#define PQ_C3 (2392.0 / 4096 * 32)

/* ITU-R BT.2100 */
#define HLG_A 0.17883277
#define HLG_B 0.28466892
#define HLG_C 0.55991073

/* How numbers become fractions of white: (sample - zero) * scale */
typedef struct Scale {
    double zero, scale;
} Scale;

struct VviLight {
    VviFormat in, out;
    int rgb;
    int count;              /* 3 colours, or grey only */
    VviChroma *chroma;      /* brings U and V to the size of luma, or NULL */
    Scale luma_in, chroma_in, luma_out, chroma_out;
    float red_v, green_u, green_v, blue_u;      /* from YUV to RGB */
    double kr, kb;          /* of the output */
    int parts;
    float *lines[VVI_MOST_THREADS][4];      /* the last one to add up luma */
    /* the picture at work */
    const VviPicture *from;
    VviPicture *to;
    VviLightWork work;
    const void *context;
    VviLightLook look;
    void *learnt;
};

double vvi_to_pq(double light)
{
    const double power = pow(light, PQ_M1);

    return pow((PQ_C1 + PQ_C2 * power) / (1 + PQ_C3 * power), PQ_M2);
}

double vvi_from_pq(double signal)
{
    const double power = pow(signal, 1 / PQ_M2);

    return pow(FFMAX(power - PQ_C1, 0) / (PQ_C2 - PQ_C3 * power), 1 / PQ_M1);
}

double vvi_to_hlg(double light)
{
    return light <= 1 / 12.0 ? sqrt(3 * light) : HLG_A * log(12 * light - HLG_B) + HLG_C;
}

double vvi_from_hlg(double signal)
{
    return signal <= 0.5 ? signal * signal / 3 : (exp((signal - HLG_C) / HLG_A) + HLG_B) / 12;
}

int vvi_table_fill(VviTable *table, int least, int most, int bits,
                   double (*function)(const void *context, double value), const void *context)
{
    table->least = least;
    table->bits = bits;
    table->size = (uint32_t)(most - least) << bits;
    table->start = (float)ldexp(1, least);
    table->values = av_malloc_array(table->size + 1, sizeof(*table->values));
    if (!table->values)
        return AVERROR(ENOMEM);
    for (uint32_t i = 0; i <= table->size; i++) {
        const double place = (double)(i & ((1u << bits) - 1)) / (1u << bits);

        table->values[i] = (float)function(context, ldexp(1 + place, least + (int)(i >> bits)));
    }
    table->slope = table->values[0] / table->start;
    return 0;
}

void vvi_table_free(VviTable *table)
{
    av_freep(&table->values);
}

static void invert(double to[3][3], double from[3][3])
{
    double whole = 0;

    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            to[j][i] = from[(i + 1) % 3][(j + 1) % 3] * from[(i + 2) % 3][(j + 2) % 3] -
                       from[(i + 1) % 3][(j + 2) % 3] * from[(i + 2) % 3][(j + 1) % 3];
    for (int i = 0; i < 3; i++)
        whole += from[0][i] * to[i][0];
    for (int i = 0; i < 9; i++)
        to[i / 3][i % 3] /= whole;
}

/* From these primaries to CIE XYZ. White is D65 for all: it stays white. */
static void to_xyz(double matrix[3][3], const AVPrimaryCoefficients *p)
{
    const AVColorPrimariesDesc *d65 = av_csp_primaries_desc_from_id(AVCOL_PRI_BT709);
    const AVCIExy points[3] = { p->r, p->g, p->b };
    const double x = av_q2d(d65->wp.x), y = av_q2d(d65->wp.y);
    const double white[3] = { x / y, 1, (1 - x - y) / y };
    double back[3][3];

    for (int i = 0; i < 3; i++) {
        matrix[0][i] = av_q2d(points[i].x) / av_q2d(points[i].y);
        matrix[1][i] = 1;
        matrix[2][i] = 1 / av_q2d(points[i].y) - matrix[0][i] - 1;
    }
    /* as much of each as makes white */
    invert(back, matrix);
    for (int i = 0; i < 3; i++) {
        const double part = back[i][0] * white[0] + back[i][1] * white[1] + back[i][2] * white[2];

        for (int row = 0; row < 3; row++)
            matrix[row][i] *= part;
    }
}

void vvi_light_mix(float mix[3][3], const AVPrimaryCoefficients *from, enum AVColorPrimaries to)
{
    double source[3][3], wanted[3][3], back[3][3];

    to_xyz(source, from);
    to_xyz(wanted, &av_csp_primaries_desc_from_id(to)->prim);
    invert(back, wanted);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double sum = 0;

            for (int k = 0; k < 3; k++)
                sum += back[i][k] * source[k][j];
            mix[i][j] = (float)sum;
        }
}

/* The usual matrix goes by the size of the picture, not of a field */
static enum AVColorSpace matrix_of(const VviFormat *format)
{
    VviFormat whole = *format;

    if (format->field != VVI_WHOLE)
        whole.height *= 2;
    return format->color.matrix == AVCOL_SPC_UNSPECIFIED ? vvi_usual_matrix(&whole) :
                                                           format->color.matrix;
}

enum AVColorPrimaries vvi_light_primaries(const VviFormat *format)
{
    if (av_csp_primaries_desc_from_id(format->color.primaries))
        return format->color.primaries;
    switch (matrix_of(format)) {
    case AVCOL_SPC_BT470BG:
        return AVCOL_PRI_BT470BG;
    case AVCOL_SPC_SMPTE170M:
        return AVCOL_PRI_SMPTE170M;
    case AVCOL_SPC_BT2020_NCL:
        return AVCOL_PRI_BT2020;
    default:
        return AVCOL_PRI_BT709;
    }
}

/* Twice the area of their triangle in CIE xy */
static double extent(enum AVColorPrimaries primaries)
{
    const AVColorPrimariesDesc *known = av_csp_primaries_desc_from_id(primaries);
    double red_x, red_y, green_x, green_y, blue_x, blue_y;

    if (!known)
        return 0;
    red_x = av_q2d(known->prim.r.x), red_y = av_q2d(known->prim.r.y);
    green_x = av_q2d(known->prim.g.x), green_y = av_q2d(known->prim.g.y);
    blue_x = av_q2d(known->prim.b.x), blue_y = av_q2d(known->prim.b.y);
    return fabs((green_x - red_x) * (blue_y - red_y) - (blue_x - red_x) * (green_y - red_y));
}

enum AVColorPrimaries vvi_wider_primaries(enum AVColorPrimaries a, enum AVColorPrimaries b)
{
    return extent(b) > extent(a) ? b : a;
}

static int is_rgb(enum AVPixelFormat pixels)
{
    return !!(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_RGB);
}

static int is_full(const VviFormat *format)
{
    return is_rgb(format->pixels) ? format->color.range != AVCOL_RANGE_MPEG :
                                    format->color.range == AVCOL_RANGE_JPEG;
}

/* depth: of the source, whose largest value is white in full range */
static void make_scales(const VviFormat *format, int depth, Scale *luma, Scale *chroma)
{
    const double unit = format->bits == 64 ? (double)VVI_UNIT64 : (double)VVI_UNIT32;
    const double full = unit * ((1 << depth) - 1) / (1 << depth);

    *luma = is_full(format) ? (Scale){ 0, 1 / full } :
                              (Scale){ unit * 16 / 256, 256 / (unit * 219) };
    *chroma = (Scale){ unit / 2, is_full(format) ? 1 / full : 256 / (unit * 224) };
}

enum AVPixelFormat vvi_light_pixels(enum AVPixelFormat pixels)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(pixels);
    enum AVPixelFormat found = AV_PIX_FMT_NONE;

    if (!layout->log2_chroma_w && !layout->log2_chroma_h)
        return pixels;
    for (int depth = vvi_pixels_depth(pixels); found == AV_PIX_FMT_NONE && depth <= 16; depth++)
        found = vvi_pixels_with_depth(layout->nb_components == 4 ? AV_PIX_FMT_YUVA444P :
                                      AV_PIX_FMT_YUV444P, depth);
    return found;
}

/* The weights of red and blue in luma. The matrices that are not simple sums are refused. */
static int weights_of(enum AVColorSpace matrix, double *kr, double *kb)
{
    const AVLumaCoefficients *luma = av_csp_luma_coeffs_from_avcsp(matrix);

    if (!luma || matrix == AVCOL_SPC_RGB || matrix == AVCOL_SPC_YCGCO ||
        matrix == AVCOL_SPC_BT2020_CL) {
        fprintf(stderr, "vvi: nothing here takes light out of the %s matrix\n",
                av_color_space_name(matrix));
        return AVERROR(ENOSYS);
    }
    *kr = av_q2d(luma->cr);
    *kb = av_q2d(luma->cb);
    return 0;
}

int vvi_light_new(VviLight **made, const VviFormat *in, const VviFormat *out)
{
    const int depth = vvi_pixels_depth(in->pixels);
    VviLight *light = *made = av_mallocz(sizeof(*light));
    double kr, kb;
    int ret = 0;

    if (!light)
        return AVERROR(ENOMEM);
    light->in = *in;
    light->out = *out;
    light->rgb = is_rgb(in->pixels);
    light->count = av_pix_fmt_desc_get(in->pixels)->nb_components >= 3 ? 3 : 1;
    make_scales(in, depth, &light->luma_in, &light->chroma_in);
    make_scales(out, depth, &light->luma_out, &light->chroma_out);
    if (light->count == 3 && !light->rgb) {
        if ((ret = weights_of(matrix_of(in), &kr, &kb)) < 0 ||
            (ret = weights_of(matrix_of(out), &light->kr, &light->kb)) < 0)
            return ret;
        light->red_v = (float)(2 * (1 - kr));
        light->blue_u = (float)(2 * (1 - kb));
        light->green_v = (float)(-2 * (1 - kr) * kr / (1 - kr - kb));
        light->green_u = (float)(-2 * (1 - kb) * kb / (1 - kr - kb));
    }
    light->parts = FFMIN(vvi_parallel_parts(), in->height);
    for (int i = 0; i < light->parts * 4; i++)
        if (!(light->lines[i / 4][i % 4] = av_malloc_array(in->width, sizeof(float))))
            return AVERROR(ENOMEM);
    return in->pixels != out->pixels ? vvi_chroma_new(&light->chroma, in, out, in->bits, NULL) : 0;
}

void vvi_light_free(VviLight *light)
{
    if (!light)
        return;
    vvi_chroma_free(light->chroma);
    for (int i = 0; i < VVI_MOST_THREADS * 4; i++)
        av_free(light->lines[i / 4][i % 4]);
    av_free(light);
}

static void read_line(const VviPicture *picture, int plane, int y, Scale scale, float *to)
{
    const int width = picture->planes[plane].width;
    const float zero = (float)(scale.zero * scale.scale), by = (float)scale.scale;

    if (picture->bits == 64) {
        const int64_t *from = vvi_line64(picture, plane, y);

        for (int x = 0; x < width; x++)
            to[x] = (float)from[x] * by - zero;
    } else {
        const int32_t *from = vvi_line32(picture, plane, y);

        for (int x = 0; x < width; x++)
            to[x] = (float)from[x] * by - zero;
    }
}

static void write_line(const VviPicture *picture, int plane, int y, Scale scale, const float *from)
{
    const int width = picture->planes[plane].width;
    const float by = (float)(1 / scale.scale), zero = (float)scale.zero;

    /* never below 0: what is lost to rounding is far under the 16 bits of any output */
    if (picture->bits == 64) {
        int64_t *to = vvi_line64(picture, plane, y);

        for (int x = 0; x < width; x++)
            to[x] = (int64_t)(from[x] * by + zero);
    } else {
        int32_t *to = vvi_line32(picture, plane, y);

        for (int x = 0; x < width; x++)
            to[x] = (int32_t)(from[x] * by + zero);
    }
}

static void to_rgb(const VviLight *light, float *a, float *b, float *c, int width)
{
    for (int x = 0; x < width; x++) {
        const float y = a[x], u = b[x], v = c[x];

        a[x] = y + light->red_v * v;
        b[x] = y + light->green_u * u + light->green_v * v;
        c[x] = y + light->blue_u * u;
    }
}

static void to_yuv(const VviLight *light, float *a, float *b, float *c, int width)
{
    const float kr = (float)light->kr, kb = (float)light->kb, kg = 1 - kr - kb;
    const float by_u = 1 / (2 * (1 - kb)), by_v = 1 / (2 * (1 - kr));

    for (int x = 0; x < width; x++) {
        const float y = kr * a[x] + kg * b[x] + kb * c[x];
        const float u = (c[x] - y) * by_u, v = (a[x] - y) * by_v;

        a[x] = y;
        b[x] = u;
        c[x] = v;
    }
}

static void convert_line(const VviLight *light, float *const *lines, int y)
{
    const int width = light->in.width, count = light->count;

    for (int i = 0; i < count; i++)
        read_line(i && light->chroma ? light->to : light->from, i, y,
                  i && !light->rgb ? light->chroma_in : light->luma_in, lines[i]);
    if (count == 3 && !light->rgb)
        to_rgb(light, lines[0], lines[1], lines[2], width);
    light->work(light->context, lines, count, width);
    if (count == 3 && !light->rgb)
        to_yuv(light, lines[0], lines[1], lines[2], width);
    for (int i = 0; i < count; i++)
        write_line(light->to, i, y, i && !light->rgb ? light->chroma_out : light->luma_out,
                   lines[i]);
}

static void convert_part(void *opaque, int part, int parts)
{
    const VviLight *light = opaque;
    const int height = light->in.height;

    for (int y = vvi_part_start(height, part, parts); y < vvi_part_start(height, part + 1, parts);
         y++)
        convert_line(light, light->lines[part], y);
}

static void copy_plane(const VviPicture *from, VviPicture *to, int index)
{
    const VviPlane *a = &from->planes[index], *b = &to->planes[index];
    const size_t size = from->bits / 8;

    for (int y = 0; y < a->height; y++)
        memcpy((uint8_t *)b->data + y * b->stride * size,
               (const uint8_t *)a->data + y * a->stride * size, a->width * size);
}

int vvi_light_process(VviLight *light, VviPicture *picture, VviLightWork work,
                      const void *context, VviNext *next)
{
    VviPicture *made = vvi_picture_new(&light->out, picture->info);

    if (!made) {
        vvi_picture_free(picture);
        return AVERROR(ENOMEM);
    }
    light->from = picture;
    light->to = made;
    light->work = work;
    light->context = context;
    for (int i = 1; light->chroma && i < 3; i++)
        vvi_chroma_resample(light->chroma, &picture->planes[i], &made->planes[i], light->in.field);
    vvi_parallel(convert_part, light, light->parts);
    if (picture->count == 4 || picture->count == 2)
        copy_plane(picture, made, picture->count - 1);
    vvi_picture_free(picture);
    return vvi_next(next, made);
}

/* The mean of the luma over each sample of chroma */
static void read_mean(const VviLight *light, float *const *lines, int y, int across, int down)
{
    const VviPlane *luma = &light->from->planes[0], *chroma = &light->from->planes[1];
    const float by = 1.0f / (float)(across * down);

    memset(lines[0], 0, chroma->width * sizeof(*lines[0]));
    for (int i = 0; i < down; i++) {
        read_line(light->from, 0, FFMIN(y * down + i, luma->height - 1), light->luma_in, lines[3]);
        for (int x = 0; x < chroma->width; x++)
            for (int j = 0; j < across; j++)
                lines[0][x] += lines[3][FFMIN(x * across + j, luma->width - 1)] * by;
    }
}

static void look_part(void *opaque, int part, int parts)
{
    const VviLight *light = opaque;
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(light->in.pixels);
    const VviPlane *size = &light->from->planes[light->count - 1];
    float *const *lines = light->lines[part];

    for (int y = vvi_part_start(size->height, part, parts);
         y < vvi_part_start(size->height, part + 1, parts); y++) {
        if (light->chroma)
            read_mean(light, lines, y, 1 << layout->log2_chroma_w, 1 << layout->log2_chroma_h);
        else
            read_line(light->from, 0, y, light->luma_in, lines[0]);
        for (int i = 1; i < light->count; i++)
            read_line(light->from, i, y, light->rgb ? light->luma_in : light->chroma_in, lines[i]);
        if (light->count == 3 && !light->rgb)
            to_rgb(light, lines[0], lines[1], lines[2], size->width);
        light->look(light->learnt, part, (const float *const *)lines, light->count, size->width);
    }
}

void vvi_light_look(VviLight *light, const VviPicture *picture, VviLightLook look, void *context)
{
    light->from = picture;
    light->look = look;
    light->learnt = context;
    vvi_parallel(look_part, light, light->parts);
}
