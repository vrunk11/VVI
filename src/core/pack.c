/*
 * pack.c - between the pixel formats of files and the samples of the chain
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <math.h>

#include <libavutil/common.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "memory.h"
#include "pack.h"
#include "parallel.h"

/* Position of UNIT, see picture.h and, for 16 bits, pack.h */
#define UNIT_BITS(bits) ((bits) == 64 ? 48 : (bits) == 32 ? 30 : 14)

/* One component of a picture in the format of a file */
typedef struct Component {
    uint8_t *data;
    ptrdiff_t stride;
    int step;       /* bytes from a sample to the next */
    int bytes;      /* read and written at once: 1 or 2 */
    int shift;      /* position of the sample in them */
    int depth;
    int others;     /* bits of the same bytes that hold other components */
} Component;

int vvi_packable(enum AVPixelFormat pixels)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);
    const uint64_t unreachable = AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM |
                                 AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_FLOAT |
                                 AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_BE;

    if (!format || (format->flags & unreachable))
        return 0;
    for (int i = 0; i < format->nb_components; i++)
        if (format->comp[i].depth + format->comp[i].shift > 16)
            return 0;
    return 1;
}

int vvi_pixels_depth(enum AVPixelFormat pixels)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);

    return format ? format->comp[0].depth : 0;
}

enum AVPixelFormat vvi_pixels_with_depth(enum AVPixelFormat pixels, int depth)
{
    const uint64_t kind = AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_ALPHA;
    const AVPixFmtDescriptor *from = av_pix_fmt_desc_get(pixels);
    const AVPixFmtDescriptor *to = NULL;

    if (!vvi_packable(pixels))
        return AV_PIX_FMT_NONE;
    if (from->comp[0].depth == depth)
        return pixels;
    while ((to = av_pix_fmt_desc_next(to))) {
        int planar = vvi_packable(av_pix_fmt_desc_get_id(to));

        /* each component alone in its plane, in the low bits */
        for (int i = 0; planar && i < to->nb_components; i++)
            planar = to->comp[i].depth == depth && to->comp[i].shift == 0 &&
                     to->comp[i].step == (depth > 8 ? 2 : 1) && to->comp[i].offset == 0;
        if (planar && to->nb_components == from->nb_components &&
            (to->flags & kind) == (from->flags & kind) &&
            to->log2_chroma_w == from->log2_chroma_w && to->log2_chroma_h == from->log2_chroma_h)
            return av_pix_fmt_desc_get_id(to);
    }
    return AV_PIX_FMT_NONE;
}

static int bytes_of(const AVComponentDescriptor *component)
{
    return component->depth + component->shift > 8 ? 2 : 1;
}

/* Some formats, such as X2RGB10, pack several components in the same bytes */
static int shares_bytes(const AVPixFmtDescriptor *format, int index)
{
    const AVComponentDescriptor *a = &format->comp[index];

    for (int i = 0; i < format->nb_components; i++) {
        const AVComponentDescriptor *b = &format->comp[i];

        if (i != index && a->plane == b->plane && a->offset < b->offset + bytes_of(b) &&
            b->offset < a->offset + bytes_of(a))
            return 1;
    }
    return 0;
}

static Component component_of(const AVFrame *frame, int index)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(frame->format);
    const AVComponentDescriptor *from = &format->comp[index];
    Component component = {
        .data = frame->data[from->plane] + from->offset,
        .stride = frame->linesize[from->plane],
        .step = from->step,
        .bytes = bytes_of(from),
        .shift = from->shift,
        .depth = from->depth,
    };

    if (shares_bytes(format, index))
        component.others = ~(((1 << from->depth) - 1) << from->shift);
    return component;
}

/* The loops over a line, for each size of the samples of the chain and each
   number of bytes in the file. READ and WRITE are the only differences. */
#define UNPACK_LINE(type, READ, mask, step)                                         \
    do {                                                                            \
        type *to = (type *)line;                                                    \
        for (int x = 0; x < width; x++)                                             \
            to[x] = (type)((READ(from + x * (ptrdiff_t)(step)) >> shift) & (mask))  \
                    << up;                                                          \
    } while (0)

static void unpack_line(void *line, int bits, const uint8_t *from, const Component *component,
                        int width)
{
    const int mask = (1 << component->depth) - 1;
    const int shift = component->shift, step = component->step;
    const int up = UNIT_BITS(bits) - component->depth;

    if (bits == 64) {
        if (component->bytes == 1)
            UNPACK_LINE(int64_t, AV_RL8, mask, step);
        else
            UNPACK_LINE(int64_t, AV_RL16, mask, step);
    } else if (bits == 16) {
        if (component->bytes == 1 && step == 1)
            UNPACK_LINE(int16_t, AV_RL8, mask, 1);
        else if (component->bytes == 1)
            UNPACK_LINE(int16_t, AV_RL8, mask, step);
        else if (step == 2)
            UNPACK_LINE(int16_t, AV_RL16, mask, 2);
        else
            UNPACK_LINE(int16_t, AV_RL16, mask, step);
    } else {
        /* the constant steps are the planar formats, which vectorize */
        if (component->bytes == 1 && step == 1)
            UNPACK_LINE(int32_t, AV_RL8, mask, 1);
        else if (component->bytes == 1)
            UNPACK_LINE(int32_t, AV_RL8, mask, step);
        else if (step == 2)
            UNPACK_LINE(int32_t, AV_RL16, mask, 2);
        else
            UNPACK_LINE(int32_t, AV_RL16, mask, step);
    }
}

static uint8_t *line_of(const VviPicture *picture, int plane, int y)
{
    const VviPlane *from = &picture->planes[plane];

    return (uint8_t *)from->data + y * from->stride * (picture->bits / 8);
}

typedef struct Unpacking {
    const VviPicture *to;
    Component from[4];
} Unpacking;

static void unpack_one(void *context, int part, int plane, int y)
{
    const Unpacking *unpacking = context;
    const VviPicture *to = unpacking->to;
    const Component *from = &unpacking->from[plane];

    (void)part;
    unpack_line(line_of(to, plane, y), to->bits, from->data + y * from->stride, from,
                to->planes[plane].width);
}

VviPicture *vvi_unpack(const AVFrame *frame, const VviFormat *format)
{
    VviPicture *picture = vvi_picture_new(format, frame);
    Unpacking unpacking = { .to = picture };

    if (!picture)
        return NULL;
    for (int i = 0; i < picture->count; i++)
        unpacking.from[i] = component_of(frame, i);
    vvi_parallel_lines(picture, unpack_one, &unpacking);
    return picture;
}

/* Nearest value of the output, between 0 and max */
#define ROUND(value) \
    ((int)((FFMIN(FFMAX(value, 0), highest) + half) >> down))

#define PACK_LINE(type, WRITE, step)                                                \
    do {                                                                            \
        const type *from = (const type *)line;                                      \
        const type half = (type)1 << (down - 1);                                    \
        const type highest = (type)max << down;                                     \
        for (int x = 0; x < width; x++)                                             \
            WRITE(to + x * (ptrdiff_t)(step), ROUND(from[x]) << shift);             \
    } while (0)

static void write_sample(uint8_t *to, const Component *component, int value)
{
    value <<= component->shift;
    if (component->bytes == 1)
        *to = (uint8_t)((*to & component->others) | value);
    else
        AV_WL16(to, (uint16_t)((AV_RL16(to) & component->others) | value));
}

static int64_t sample_of(const void *line, int bits, int x)
{
    return bits == 64 ? ((const int64_t *)line)[x] :
           bits == 32 ? ((const int32_t *)line)[x] : ((const int16_t *)line)[x];
}

static void pack_line(uint8_t *to, const Component *component, const void *line, int bits,
                      int width)
{
    const int max = (1 << component->depth) - 1;
    const int shift = component->shift, step = component->step;
    /* 16-bit samples may have fewer bits than the output: these go through 32 */
    const int up = bits == 16 && component->depth >= UNIT_BITS(16) ? 16 : 0;
    const int down = UNIT_BITS(bits) + up - component->depth;

    if (bits == 16 && !up && !component->others && component->bytes == 1 && step == 1) {
        PACK_LINE(int16_t, AV_WB8, 1);
    } else if (bits == 16 && !up && !component->others && component->bytes == 2 && step == 2) {
        PACK_LINE(int16_t, AV_WL16, 2);
    } else if (bits == 32 && !component->others && component->bytes == 1 && step == 1) {
        PACK_LINE(int32_t, AV_WB8, 1);
    } else if (bits == 32 && !component->others && component->bytes == 2 && step == 2) {
        PACK_LINE(int32_t, AV_WL16, 2);
    } else {
        const int64_t half = (int64_t)1 << (down - 1), highest = (int64_t)max << down;

        for (int x = 0; x < width; x++) {
            const int64_t value = sample_of(line, bits, x) * (1 << up);

            write_sample(to + x * (ptrdiff_t)step, component, ROUND(value));
        }
    }
}

/* What a shift does not do: rolled off at both ends, with all the precision of
   the chain, and only then brought to the depth: value * scale + offset.
   The low end is seen upside down, as the rolloff goes up. */
typedef struct Curve {
    double scale, offset;
    VviRolloff low, high;
} Curve;

/* Samples brought back together */
#define BLOCK 256

/* One end of the curve, as vvi_rolloff_apply() does it for one value. Every part is worked
   out for every value, so that vector instructions do several at once. A float has more than
   the 16 bits of the deepest output. */
static void roll_block(float *values, int count, const VviRolloff *rolloff, float sign)
{
    const float knee = (float)rolloff->knee, white = (float)rolloff->white;
    const float end = (float)rolloff->end, bend = (float)rolloff->bend;
    const float slope = (float)rolloff->slope, at_white = (float)rolloff->at_white;
    const float at_end = (float)rolloff->at_end, left = FFMAX(end - at_end, 0);

    if (rolloff->knee == INFINITY)
        return;
    for (int x = 0; x < count; x++) {
        const float value = sign * values[x];
        const float over = value - knee, beyond = FFMAX(slope * (value - end), 0);
        const float bent = value - bend * over * over;
        const float straight = at_white + slope * (value - white);
        const float flat = at_end + left * beyond / (left + beyond + 1e-9f);
        const float upper = value <= end ? straight : flat;
        const float lower = value <= knee ? value : bent;

        values[x] = sign * (value <= white ? lower : upper);
    }
}

static void read_block(float *values, int count, const void *line, int bits, int start)
{
    if (bits == 16)
        for (int x = 0; x < count; x++)
            values[x] = ((const int16_t *)line)[start + x];
    else if (bits == 32)
        for (int x = 0; x < count; x++)
            values[x] = (float)((const int32_t *)line)[start + x];
    else
        for (int x = 0; x < count; x++)
            values[x] = (float)((const int64_t *)line)[start + x];
}

static void pack_line_curved(uint8_t *to, const Component *component, const void *line, int bits,
                             int width, const Curve *curve)
{
    const float max = (float)((1 << component->depth) - 1);
    const float scale = (float)curve->scale, offset = (float)curve->offset + 0.5f;
    const int planar = !component->others && !component->shift &&
                       component->step == component->bytes;
    float values[BLOCK];
    int codes[BLOCK];

    for (int start = 0; start < width; start += BLOCK) {
        const int count = FFMIN(BLOCK, width - start);
        uint8_t *place = to + start * (ptrdiff_t)component->step;

        read_block(values, count, line, bits, start);
        roll_block(values, count, &curve->high, 1);
        roll_block(values, count, &curve->low, -1);
        for (int x = 0; x < count; x++)
            codes[x] = (int)av_clipf(values[x] * scale + offset, 0, max);

        if (planar && component->bytes == 1)
            for (int x = 0; x < count; x++)
                place[x] = (uint8_t)codes[x];
        else if (planar)
            for (int x = 0; x < count; x++)
                AV_WL16(place + 2 * x, (uint16_t)codes[x]);
        else
            for (int x = 0; x < count; x++)
                write_sample(place + x * (ptrdiff_t)component->step, component, codes[x]);
    }
}

/* The range of a component, as fractions of UNIT */
typedef struct Range {
    double black, white;    /* the most saturated colours, in chroma */
    double last;            /* largest value of the source, at or beyond white */
} Range;

static Range range_of(int full, int chroma, int source_depth)
{
    const double last = 1 - 1.0 / (1 << source_depth);
    Range range = { full ? 0 : 16 / 256.0, full ? last : 235 / 256.0, last };

    if (chroma) {
        /* the same on both sides of grey, so that hues hold */
        range.white = full ? last : 240 / 256.0;
        range.black = 1 - range.white;
    }
    return range;
}

/* The ends of the range of a component, in samples of the chain */
static void roll_off(Curve *curve, Range range, int chroma, VviStrength strength, double unit)
{
    const double distance = (range.white - range.black) * unit;

    curve->low = vvi_rolloff(-range.black * unit, 0, VVI_BLACK_ROOM * distance,
                             strength.of[chroma ? VVI_CHROMA : VVI_BLACKS]);
    curve->high = vvi_rolloff(range.white * unit, range.last * unit,
                              (chroma ? VVI_BLACK_ROOM : VVI_WHITE_ROOM) * distance,
                              strength.of[chroma ? VVI_CHROMA : VVI_WHITES]);
}

/* Codes of the output for one UNIT. In full range whose depth changes, 255
   becomes 1023, not 1020. */
static double codes_per_unit(int full, int source_depth, int depth)
{
    const double ones = (double)((1 << source_depth) - 1) / (1 << source_depth);

    return full && depth != source_depth ? ((1 << depth) - 1) / ones : 1 << depth;
}

static int depth_of(enum AVPixelFormat pixels, int index)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(pixels);

    return format->comp[index < format->nb_components ? index : 0].depth;
}

static int is_rgb(const VviFormat *format)
{
    return (av_pix_fmt_desc_get(format->pixels)->flags & AV_PIX_FMT_FLAG_RGB) != 0;
}

/* Do the numbers use the whole range, or 16 to 235 on a scale of 256? */
static int full_range(const VviFormat *format)
{
    return is_rgb(format) ? format->color.range != AVCOL_RANGE_MPEG :
                            format->color.range == AVCOL_RANGE_JPEG;
}

/* Alpha is always full range, and never brighter than opaque */
static int is_alpha(const VviPicture *picture, int index)
{
    return index == 3 || (index == 1 && picture->count == 2);
}

/* The least and the most of each component, in the lines of each part */
typedef struct Extremes {
    const VviPicture *picture;
    double low[VVI_MOST_THREADS][4], high[VVI_MOST_THREADS][4];
} Extremes;

#define EXTREMES(type)                                                              \
    do {                                                                            \
        const type *line = (const type *)line_of(picture, plane, y);                \
        type least = line[0], most = line[0];                                       \
        for (int x = 1; x < width; x++) {                                           \
            least = FFMIN(least, line[x]);                                          \
            most = FFMAX(most, line[x]);                                            \
        }                                                                           \
        *low = FFMIN(*low, (double)least);                                          \
        *high = FFMAX(*high, (double)most);                                         \
    } while (0)

static void look_at_line(void *context, int part, int plane, int y)
{
    Extremes *extremes = context;
    const VviPicture *picture = extremes->picture;
    const int width = picture->planes[plane].width;
    double *low = &extremes->low[part][plane], *high = &extremes->high[part][plane];

    if (picture->bits == 64)
        EXTREMES(int64_t);
    else
        EXTREMES(int32_t);
}

/* What all the parts found is in the first */
static void find_extremes(Extremes *extremes, const VviPicture *picture)
{
    extremes->picture = picture;
    for (int i = 0; i < VVI_MOST_THREADS * 4; i++) {
        extremes->low[i / 4][i % 4] = INFINITY;
        extremes->high[i / 4][i % 4] = -INFINITY;
    }
    vvi_parallel_lines(picture, look_at_line, extremes);
    for (int i = 4; i < VVI_MOST_THREADS * 4; i++) {
        extremes->low[0][i % 4] = FFMIN(extremes->low[0][i % 4], extremes->low[i / 4][i % 4]);
        extremes->high[0][i % 4] = FFMAX(extremes->high[0][i % 4], extremes->high[i / 4][i % 4]);
    }
}

/* Raises `strength` to what a value this far beyond an end needs. What limited range can
   write needs enough to come back under that end: the curve takes room, then what the slope
   does not keep, from it. */
static void need(double *strength, double beyond, double distance, double room, int near)
{
    const double whole = near ? room * distance + (1 - VVI_LEAST_SLOPE) * FFMAX(beyond, 0) :
                                VVI_WHOLE_BEYOND * distance;

    *strength = FFMAX(*strength, FFMIN(beyond / whole, 1));
}

VviStrength vvi_strength_needed(const VviPicture *picture, const VviFormat *format,
                                enum AVPixelFormat source)
{
    const double unit = (double)(INT64_C(1) << UNIT_BITS(picture->bits));
    const int full = full_range(format), near = format->overflow == VVI_NEAR;
    VviStrength strength = { { 0 } };
    Extremes extremes;

    find_extremes(&extremes, picture);
    for (int i = 0; i < picture->count; i++) {
        const int chroma = !is_rgb(format) && (i == 1 || i == 2);
        const Range range = range_of(full, chroma, depth_of(source, i));
        const double distance = range.white - range.black;
        const double low = extremes.low[0][i], high = extremes.high[0][i];

        if (is_alpha(picture, i))
            continue;
        /* the source reaches 0 in full range, a little further from grey than white */
        need(&strength.of[chroma ? VVI_CHROMA : VVI_BLACKS],
             (full ? 0 : range.black) - low / unit, distance, VVI_BLACK_ROOM, near);
        need(&strength.of[chroma ? VVI_CHROMA : VVI_WHITES],
             high / unit - range.white, distance,
             chroma ? VVI_BLACK_ROOM : VVI_WHITE_ROOM, near);
    }
    return strength;
}

/* To the other range: black goes to black and white to white, or grey to grey for chroma */
static void stretch(Curve *curve, int full, int chroma, int source_depth, int depth, double unit)
{
    const Range from = range_of(full, chroma, source_depth);
    const Range to = range_of(!full, chroma, depth);
    /* the most saturated colours of full range: one code from the end that is the furthest */
    const double wide = full ? from.last : from.white - from.black;
    const double made = full ? to.white - to.black : to.last;

    curve->scale = made * (1 << depth) / (wide * unit);
    curve->offset = chroma ? (1 << (depth - 1)) - unit / 2 * curve->scale :
                             to.black * (1 << depth) - from.black * unit * curve->scale;
}

typedef struct Packing {
    const VviPicture *from;
    Component to[4];
    Curve curves[4];
    int curved[4];
} Packing;

static void pack_one(void *context, int part, int plane, int y)
{
    const Packing *packing = context;
    const VviPicture *from = packing->from;
    const Component *component = &packing->to[plane];
    const int width = from->planes[plane].width;
    const uint8_t *line = line_of(from, plane, y);
    uint8_t *to = component->data + y * component->stride;

    (void)part;
    if (packing->curved[plane])
        pack_line_curved(to, component, line, from->bits, width, &packing->curves[plane]);
    else
        pack_line(to, component, line, from->bits, width);
}

int vvi_pack(const VviPicture *picture, const VviFormat *format, enum AVPixelFormat source,
             VviStrength strength, enum AVColorRange range, AVFrame *frame)
{
    const double unit = (double)(INT64_C(1) << UNIT_BITS(picture->bits));
    const int full = full_range(format);
    const int stretched = range != AVCOL_RANGE_UNSPECIFIED && !is_rgb(format) &&
                          full != (range == AVCOL_RANGE_JPEG);
    Packing packing = { .from = picture };
    int ret;

    frame->width = format->width;
    frame->height = format->height;
    frame->format = format->pixels;
    if ((ret = vvi_frame_get_buffer(frame)) < 0 ||
        (ret = av_frame_copy_props(frame, picture->info)) < 0)
        return ret;

    for (int i = 0; i < picture->count; i++) {
        const Component component = component_of(frame, i);
        const int depth = component.depth, source_depth = depth_of(source, i);
        const int chroma = !is_rgb(format) && (i == 1 || i == 2);
        const int alpha = is_alpha(picture, i);
        const int rolled = format->overflow && !alpha &&
                           (chroma ? strength.of[VVI_CHROMA] > 0 :
                            strength.of[VVI_BLACKS] > 0 || strength.of[VVI_WHITES] > 0);
        const double codes = codes_per_unit(full || alpha, source_depth, depth);
        /* chroma turns around its grey, which is in the middle at every depth */
        Curve curve = {
            .scale = codes / unit, .offset = chroma ? (1 << (depth - 1)) - codes / 2 : 0,
            .low.knee = INFINITY, .high.knee = INFINITY,
        };

        if (stretched && !alpha)
            stretch(&curve, full, chroma, source_depth, depth, unit);
        if (rolled)
            roll_off(&curve, range_of(full, chroma, source_depth), chroma, strength, unit);
        packing.to[i] = component;
        packing.curves[i] = curve;
        packing.curved[i] = rolled || (stretched && !alpha) ||
                            ((full || alpha) && depth != source_depth);
    }
    vvi_parallel_lines(picture, pack_one, &packing);
    return 0;
}

enum AVPixelFormat vvi_pixels_plain(enum AVPixelFormat pixels)
{
    switch (pixels) {
    case AV_PIX_FMT_YUVJ411P: return AV_PIX_FMT_YUV411P;
    case AV_PIX_FMT_YUVJ420P: return AV_PIX_FMT_YUV420P;
    case AV_PIX_FMT_YUVJ422P: return AV_PIX_FMT_YUV422P;
    case AV_PIX_FMT_YUVJ440P: return AV_PIX_FMT_YUV440P;
    case AV_PIX_FMT_YUVJ444P: return AV_PIX_FMT_YUV444P;
    default: return pixels;
    }
}

int vvi_is_limited(const VviFormat *format)
{
    return !is_rgb(format) && !full_range(format);
}

/* Compression spills a few values, on fewer than 0.3 % of the worst pictures measured */
#define SPILL (5 / 256.0)
#define SPILT_SHARE 100     /* one pixel in that many */

int vvi_goes_beyond(const AVFrame *frame, const VviFormat *format)
{
    const Range range = range_of(0, 0, depth_of(format->pixels, 0));
    const int unit = 1 << UNIT_BITS(16);
    const int16_t black = (int16_t)((range.black - SPILL) * unit);
    const int16_t white = (int16_t)((range.white + SPILL) * unit);
    int16_t *line;
    int64_t count = 0;

    if (!vvi_packable(format->pixels) || !vvi_is_limited(format))
        return 0;
    line = av_malloc_array(frame->width, sizeof(*line));
    if (!line)
        return 0;
    for (int y = 0; y < frame->height; y++) {
        vvi_unpack_line(frame, 0, y, line, 16, frame->width);
        for (int x = 0; x < frame->width; x++)
            count += line[x] < black || line[x] > white;
    }
    av_free(line);
    return count > (int64_t)frame->width * frame->height / SPILT_SHARE;
}

void vvi_unpack_line(const AVFrame *frame, int component, int y, void *line, int bits, int width)
{
    const Component from = component_of(frame, component);

    unpack_line(line, bits, from.data + y * from.stride, &from, width);
}

void vvi_pack_line(const void *line, int bits, const VviFormat *format, enum AVPixelFormat source,
                   AVFrame *frame, int component, int y, int width)
{
    const int components = av_pix_fmt_desc_get(frame->format)->nb_components;
    const int alpha = component == 3 || (component == 1 && components == 2);
    const int chroma = !is_rgb(format) && !alpha && component > 0;
    const Component to = component_of(frame, component);
    const int depth = to.depth, source_depth = depth_of(source, component);

    if ((full_range(format) || alpha) && depth != source_depth) {
        const double codes = codes_per_unit(1, source_depth, depth);
        const Curve curve = {
            .scale = codes / (double)(INT64_C(1) << UNIT_BITS(bits)),
            .offset = chroma ? (1 << (depth - 1)) - codes / 2 : 0,
            .low.knee = INFINITY, .high.knee = INFINITY,
        };

        pack_line_curved(to.data + y * to.stride, &to, line, bits, width, &curve);
    } else {
        pack_line(to.data + y * to.stride, &to, line, bits, width);
    }
}

int vvi_share_component(AVFrame *to, const AVFrame *from, int index)
{
    const Component a = component_of(from, index), b = component_of(to, index);
    const int from_plane = av_pix_fmt_desc_get(from->format)->comp[index].plane;
    const int to_plane = av_pix_fmt_desc_get(to->format)->comp[index].plane;
    const AVBufferRef *buffer = av_frame_get_plane_buffer(from, from_plane);
    int free = 0;

    /* alone in its plane, on both sides, and written in the same way */
    if (!buffer || a.others || b.others || a.step != a.bytes || b.step != b.bytes ||
        a.step != b.step || a.shift != b.shift || a.depth != b.depth)
        return 0;
    while (free < AV_NUM_DATA_POINTERS && to->buf[free])
        free++;
    if (free == AV_NUM_DATA_POINTERS || !(to->buf[free] = av_buffer_ref(buffer)))
        return 0;
    to->data[to_plane] = from->data[from_plane];
    to->linesize[to_plane] = from->linesize[from_plane];
    return 1;
}

typedef struct Rolling {
    const VviPicture *picture;
    Curve curves[4];
    int curved[4];
} Rolling;

static void roll_one(void *context, int part, int plane, int y)
{
    const Rolling *rolling = context;
    const VviPicture *picture = rolling->picture;
    const Curve *curve = &rolling->curves[plane];
    const int width = picture->planes[plane].width;
    void *line = line_of(picture, plane, y);
    float values[BLOCK];

    (void)part;
    for (int start = 0; rolling->curved[plane] && start < width; start += BLOCK) {
        const int count = FFMIN(BLOCK, width - start);

        read_block(values, count, line, picture->bits, start);
        roll_block(values, count, &curve->high, 1);
        roll_block(values, count, &curve->low, -1);
        if (picture->bits == 32)
            for (int x = 0; x < count; x++)
                ((int32_t *)line)[start + x] = (int32_t)values[x];
        else
            for (int x = 0; x < count; x++)
                ((int64_t *)line)[start + x] = (int64_t)values[x];
    }
}

void vvi_roll_off(VviPicture *picture, const VviFormat *format, VviStrength strength)
{
    const double unit = (double)(INT64_C(1) << UNIT_BITS(picture->bits));
    Rolling rolling = { .picture = picture };

    for (int i = 0; i < picture->count; i++) {
        const int chroma = !is_rgb(format) && (i == 1 || i == 2);
        const Range range = range_of(full_range(format), chroma, depth_of(format->pixels, i));

        rolling.curved[i] = !is_alpha(picture, i) &&
                            (chroma ? strength.of[VVI_CHROMA] > 0 :
                             strength.of[VVI_BLACKS] > 0 || strength.of[VVI_WHITES] > 0);
        roll_off(&rolling.curves[i], range, chroma, strength, unit);
    }
    if (rolling.curved[0] || (picture->count > 1 && rolling.curved[1]))
        vvi_parallel_lines(picture, roll_one, &rolling);
}
