/*
 * transcode.c - read, process, encode, write
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include <libavutil/avstring.h>
#include <libavutil/avutil.h>
#include <libavutil/mem.h>
#include <libavutil/parseutils.h>
#include <libavutil/pixdesc.h>

#include "vvi/chain.h"
#include "vvi/fifo.h"
#include "vvi/transcode.h"
#include "../filters/hdr/hdr.h"
#include "../filters/boost/boost.h"
#include "../filters/sdr/sdr.h"
#include "../io/container.h"
#include "../io/input.h"
#include "../io/output.h"
#include "../io/platform.h"
#include "convert.h"
#include "light.h"
#include "overshoot.h"
#include "pack.h"
#include "cadence.h"

/* Pictures the queue holds between the decoder and the chain */
#define QUEUE_PICTURES 8

/* input -> queue -> chain -> output */
typedef struct Job {
    VviOptions options;
    VviInput input;
    VviFifo *queue;
    VviFormat format;           /* of the pictures entering the chain */
    VviChain *chain;
    VviHdrSettings hdr;         /* read by the chain, like the next */
    VviSdrSettings sdr;
    VviOvershootSettings overshoot;
    char *mkv;                  /* name of the output when it becomes Matroska */
    int copies_video;           /* its packets go straight to the output */
    const AVCodec *encoder;     /* the one chosen for the pictures */
    enum AVPixelFormat source;  /* what it was chosen for */
    enum AVPixelFormat pixels;  /* what it gets */
    int chain_opened;
    int color_changed;          /* said once */
    int fields_changed;         /* the same */
    int accepts_conversion;     /* the user said yes */
    int goes_beyond;            /* a picture of the source does, seen on a first try */
    int needs_edges;            /* the same for the encoder and the hidden edges */
    VviColor said;              /* by the source; format has what its colours are taken for */
    int gamut_told;             /* the user knows */
    VviOutput output;
    AVPacket *packet;
    AVFrame *frame;
} Job;

static int report(const char *what, const char *name, int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE];

    av_strerror(error, text, sizeof(text));
    fprintf(stderr, "vvi: %s%s%s: %s\n", what, name ? " " : "", name ? name : "", text);
    return error;
}

/* The source uses what limited range leaves beyond black and white, which players clip */
#define ERROR_GOES_BEYOND FFERRTAG('v', 'g', 'b', 'y')
/* The encoder may only take the pictures with the edges that the source hides */
#define ERROR_NEEDS_EDGES FFERRTAG('v', 'e', 'd', 'g')

/* What is written there is gone: nothing can start again */
static int is_pipe(const char *output)
{
    return av_strstart(output, "pipe:", NULL);
}

/* End of the chain */
static int write_picture(void *context, const VviFormat *format, AVFrame *picture)
{
    Job *job = context;
    int ret = vvi_output_picture(&job->output, picture);
    int64_t pictures = job->output.encoder.pictures;

    (void)format;
    if (ret < 0)
        return report("cannot write", job->options.output, ret);
    if (job->options.progress && pictures % 25 == 0)
        fprintf(stderr, "\r%" PRId64 " pictures", pictures);
    return 0;
}

/* PQ spreads its levels over more light than 8 bits can hold without steps */
#define HDR_DEPTH 10
#define HDR_WHITE 400
/* SDR takes more to hold as many levels, and highlights are pressed in it. Wider primaries take
   more too: the same colours use fewer of the levels. */
#define SDR_MORE_BITS 2
#define MOST_BITS 16
/* ITU-R BT.2408: the light of white paper in HDR */
#define SDR_WHITE 203

static const struct {
    const char *name;
    enum AVColorPrimaries primaries;
} gamuts[] = {
    { "p3", AVCOL_PRI_SMPTE432 },
    { "source", AVCOL_PRI_UNSPECIFIED },
    { "bt2020", AVCOL_PRI_BT2020 },
};

/* The first when there is no name, -1 when it is not one of them */
static int find_gamut(const char *name)
{
    for (int i = 0; i < (int)(sizeof(gamuts) / sizeof(*gamuts)); i++)
        if (!name || !strcmp(gamuts[i].name, name))
            return i;
    return -1;
}

int vvi_gamut_valid(const char *name)
{
    return find_gamut(name) >= 0;
}

/* As FFmpeg reads it, 0/1 when it is not one */
static AVRational read_aspect(const char *text)
{
    AVRational aspect;

    if (av_parse_ratio_quiet(&aspect, text, 255) < 0 || aspect.num <= 0 || aspect.den <= 0)
        return (AVRational){ 0, 1 };
    return aspect;
}

int vvi_boost_valid(const char *name)
{
    return !!vvi_boost_profile(name);
}

int vvi_boost_changes(const char *name)
{
    const VviBoostProfile *profile = vvi_boost_profile(name);

    return profile && profile->strength > 0;
}

int vvi_aspect_valid(const char *text)
{
    return read_aspect(text).num > 0;
}

int vvi_range_valid(const char *name)
{
    return !strcmp(name, "limited") || !strcmp(name, "full");
}

/* As FFmpeg names them, AV_PIX_FMT_NONE when vvi does not write them. The old "yuvj420p" also says
   the range, which is for -range. */
static enum AVPixelFormat read_pixels(const char *name)
{
    const enum AVPixelFormat pixels = av_get_pix_fmt(name);

    return vvi_packable(pixels) && vvi_convertible(pixels, pixels) &&
           !(av_pix_fmt_desc_get(pixels)->flags & AV_PIX_FMT_FLAG_XYZ) &&
           vvi_pixels_plain(pixels) == pixels ? pixels : AV_PIX_FMT_NONE;
}

int vvi_pixels_valid(const char *name)
{
    return read_pixels(name) != AV_PIX_FMT_NONE;
}

/* The bits per sample that the options ask for, 0 when they do not */
static int depth_asked(const VviOptions *options)
{
    return options->pixels ? vvi_pixels_depth(read_pixels(options->pixels)) : options->depth;
}

/* The closest pixels of this depth: 4:1:1 and 4:1:0 only exist in 8 bits */
static enum AVPixelFormat deeper(enum AVPixelFormat source, int depth)
{
    const AVPixFmtDescriptor *layout = av_pix_fmt_desc_get(source);
    const enum AVPixelFormat pixels = vvi_pixels_with_depth(source, depth);

    return pixels != AV_PIX_FMT_NONE || layout->log2_chroma_w != 2 ? pixels :
           vvi_pixels_with_depth(layout->log2_chroma_h ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_YUV422P,
                                 depth);
}

/* With at least this depth, the fewest bits that exist; the source itself when there are none */
static enum AVPixelFormat at_least(enum AVPixelFormat source, int depth)
{
    enum AVPixelFormat pixels = AV_PIX_FMT_NONE;

    for (; pixels == AV_PIX_FMT_NONE && depth <= MOST_BITS; depth++)
        pixels = deeper(source, depth);
    return pixels == AV_PIX_FMT_NONE ? source : pixels;
}

/* The bits that -hdr, -sdr and -boost need when no depth is asked for */
static enum AVPixelFormat pixels_for_light(const VviOptions *options, enum AVPixelFormat source)
{
    int depth = vvi_pixels_depth(source);

    if (options->sdr || options->boost)
        depth = FFMIN(depth + SDR_MORE_BITS, MOST_BITS);
    return at_least(source, options->hdr ? FFMAX(depth, HDR_DEPTH) : depth);
}

/* What the file says of its video before any picture is decoded */
static VviFormat announced(const Job *job)
{
    const AVCodecParameters *video = job->input.format->streams[job->input.video]->codecpar;

    return (VviFormat){
        .width = video->width,
        .height = video->height,
        .pixels = job->input.decoder->pix_fmt,
        .color = {
            .range = video->color_range,
            .primaries = video->color_primaries,
            .transfer = video->color_trc,
            .matrix = video->color_space,
            .chroma_location = video->chroma_location,
        },
    };
}

/* -boost is for pictures that BT.2020 has more colours than. The others stay as they are. */
static int can_boost(Job *job)
{
    VviFormat format = announced(job);

    /* only the pictures say it, sometimes */
    if (format.pixels == AV_PIX_FMT_NONE || vvi_color_widen(&format, AVCOL_PRI_BT2020))
        return 1;
    if (!job->gamut_told)
        fputs("vvi: -boost changes nothing: the source has no colour, or has primaries as wide "
              "already\n", stderr);
    job->gamut_told = 1;
    job->options.boost = NULL;
    return 0;
}

/* Is there a step that wants pictures between black and white? */
static int changes_light(const VviOptions *options)
{
    return options->boost || options->sdr || options->hdr;
}

/* The steps the options ask for, see src/filters, always in the same order. What goes beyond black
   and white is brought back first, before a conversion clips it. Then the colours of the source are
   boosted, and a conversion makes the same picture in another light: -hdr has nothing left to
   stretch in BT.2020. */
static int add_steps(Job *job)
{
    const VviOptions *options = &job->options;
    const int gamut = find_gamut(options->gamut ? options->gamut : "p3");
    const VviBoostProfile *profile = options->boost ? vvi_boost_profile(options->boost) : NULL;
    int ret;

    if (gamut < 0 || (options->hdr && options->sdr) ||
        (options->boost && (!profile || (options->gamut && vvi_boost_changes(options->boost)))))
        return AVERROR(EINVAL);
    if (options->boost && !vvi_boost_changes(options->boost))
        job->options.boost = NULL;
    if (options->boost)
        can_boost(job);
    if (changes_light(options)) {
        job->overshoot.window = options->window;
        if ((ret = vvi_chain_add(job->chain, &vvi_overshoot, &job->overshoot)) < 0)
            return ret;
    }
    if (options->boost && (ret = vvi_chain_add(job->chain, &vvi_boost, profile)) < 0)
        return ret;
    if (options->sdr) {
        job->sdr.white = options->white ? options->white : SDR_WHITE;
        job->sdr.window = options->window;
        if ((ret = vvi_chain_add(job->chain, &vvi_sdr, &job->sdr)) < 0)
            return ret;
    }
    if (!options->hdr)
        return 0;
    job->hdr.white = options->white ? options->white : HDR_WHITE;
    job->hdr.gamut = gamuts[gamut].primaries;
    if (depth_asked(options) && depth_asked(options) < HDR_DEPTH)
        fprintf(stderr, "vvi: warning: HDR in %d bits shows steps in skies and shadows, and is not "
                "HDR10, which has %d\n", depth_asked(options), HDR_DEPTH);
    return vvi_chain_add(job->chain, &vvi_hdr, &job->hdr);
}

/* What pictures are said to be in, "source" when nobody asked. -hdr has its own way. */
static int gamut_of(const VviOptions *options)
{
    return find_gamut(options->hdr || !options->gamut ? "source" : options->gamut);
}

/* Can the output say its primaries? When it cannot and these were asked for, the user decides:
   negative. Else 0, and `instead` is said once. */
static int check_primaries(Job *job, enum AVCodecID codec, const char *instead)
{
    const VviOptions *options = &job->options;
    const AVOutputFormat *container = job->output.format->oformat;
    char problem[160];

    if (vvi_says_primaries(container, codec))
        return 1;
    snprintf(problem, sizeof(problem), "%s in %s cannot say how saturated its colours are",
             avcodec_get_name(codec), container->name);
    if (options->gamut || options->boost)
        return vvi_accepts_mkv(options, problem) ? VVI_ERROR_USE_MKV : AVERROR(EINVAL);
    if (!job->gamut_told)
        fprintf(stderr, "vvi: %s, they %s\n", problem, instead);
    job->gamut_told = 1;
    return 0;
}

/* The shape that was asked for has to be told by something */
static int check_aspect(Job *job, enum AVCodecID codec)
{
    const AVOutputFormat *container = job->output.format->oformat;
    char problem[160];

    if (!job->options.aspect || vvi_says_aspect(container, codec, job->input.aspect))
        return 0;
    snprintf(problem, sizeof(problem), "neither %s nor %s can say that the picture is %s",
             avcodec_get_name(codec), container->name, job->options.aspect);
    return vvi_accepts_mkv(&job->options, problem) ? VVI_ERROR_USE_MKV : AVERROR(EINVAL);
}

/* -sdr writes the primaries that the pictures have by now. A file that cannot say them says
   nothing, the pictures are the same. */
static int choose_sdr_primaries(Job *job)
{
    job->sdr.gamut = job->options.boost ? AVCOL_PRI_BT2020 : vvi_light_primaries(&job->format);
    return !job->encoder ? 0 : FFMIN(check_primaries(job, job->encoder->id,
                                                     "are written without saying it"), 0);
}

/* Pictures are taken for what a wider screen shows of the same numbers, if the output can say so.
   Returns 1 when the colours of the format change. */
static int widen(Job *job, VviFormat *format, enum AVCodecID codec)
{
    const VviOptions *options = &job->options;
    const int gamut = gamut_of(options);
    VviFormat wide = *format;
    int ret;

    if (gamut < 0 || gamuts[gamut].primaries == AVCOL_PRI_UNSPECIFIED)
        return 0;
    if (!vvi_color_widen(&wide, gamuts[gamut].primaries)) {
        if (!job->gamut_told) {
            fprintf(stderr, "vvi: -gamut %s changes nothing: the source has no colour, or has "
                    "primaries as wide already\n", options->gamut);
            job->gamut_told = 1;
        }
        return 0;
    }
    if ((ret = check_primaries(job, codec, "stay as in the source")) <= 0)
        return ret;
    if (!job->gamut_told)
        fprintf(stderr, "vvi: the colours are shown as %s, more saturated\n",
                gamuts[gamut].name);
    job->gamut_told = 1;
    *format = wide;
    return 1;
}

/* Chooses the encoder and the pixels it gets: those asked for, or those of the source at the
   depth asked for, or better ones. Worse ones are for the user to accept. */
static int choose_pixels(Job *job, enum AVPixelFormat source)
{
    const int depth = job->options.depth;
    const enum AVPixelFormat wanted =
        job->options.pixels ? read_pixels(job->options.pixels) :
        depth ? vvi_pixels_with_depth(source, depth) :
        job->options.hdr || job->options.sdr || job->options.boost ?
        pixels_for_light(&job->options, source) : source;
    char from[64], to[64], problem[240];
    VviEncoderChoice choice;

    if (wanted == AV_PIX_FMT_NONE) {
        fprintf(stderr, "vvi: no %d-bit format is like %s\n", depth, av_get_pix_fmt_name(source));
        return AVERROR(ENOSYS);
    }
    if (job->options.pixels && !vvi_convertible(source, wanted)) {
        fprintf(stderr, "vvi: %s cannot become %s\n", av_get_pix_fmt_name(source),
                av_get_pix_fmt_name(wanted));
        return AVERROR(ENOSYS);
    }
    choice = vvi_output_choose(&job->output, wanted);
    job->source = source;
    if (!choice.codec) {
        /* unknown name: opening it says so */
        job->pixels = wanted;
        return 0;
    }
    vvi_pixels_describe(wanted, from, sizeof(from));
    vvi_pixels_describe(choice.match.pixels, to, sizeof(to));
    if (choice.match.loss) {
        snprintf(problem, sizeof(problem), "%s does not take %s, the closest it takes is %s",
                 choice.codec->name, from, to);
        /* no codec was asked for: it is the container that has none, and Matroska has one */
        if (job->options.lossless && strcmp(job->output.format->oformat->name, "matroska"))
            return vvi_accepts_mkv(&job->options, problem) ? VVI_ERROR_USE_MKV : AVERROR(EINVAL);
        if (!job->accepts_conversion && !vvi_accepts_conversion(&job->options, problem))
            return AVERROR(EINVAL);
        job->accepts_conversion = 1;
    } else if (choice.match.gain && !job->goes_beyond) {
        fprintf(stderr, "vvi: %s does not take %s, it gets %s\n", choice.codec->name, from, to);
    } else if (job->options.pixels && choice.match.pixels != wanted && !job->goes_beyond) {
        /* the same samples, laid out in another way */
        fprintf(stderr, "vvi: %s does not take %s, it gets %s, which is the same picture\n",
                choice.codec->name, av_get_pix_fmt_name(wanted),
                av_get_pix_fmt_name(choice.match.pixels));
    }
    job->encoder = choice.codec;
    job->pixels = choice.match.pixels;
    return 0;
}

/* What the encoder gets. The colorimetry only changes with the kind of pixels. */
static VviFormat target_of(const Job *job)
{
    const char *range = job->options.range;
    VviFormat target = job->format;

    target.pixels = job->pixels;
    target.frame_rate = (AVRational){ 0, 1 };
    vvi_pixels_adapt_color(job->format.pixels, &target);
    /* in the order of the steps */
    if (job->options.boost)
        target.color = vvi_boost_color(&target.color, target.pixels);
    if (job->options.sdr)
        target.color = vvi_sdr_color(&job->sdr, &target.color, target.pixels);
    if (job->options.hdr)
        target.color = vvi_hdr_color(&job->hdr, &target.color, target.pixels);
    if (range)
        target.color.range = strcmp(range, "full") ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
    return target;
}

/* Full range that nothing announces is shown wrong. It becomes limited, unless it was asked for:
   then the output has to be able to say it. */
static int check_range(const Job *job, VviFormat *target)
{
    const AVOutputFormat *container = job->output.format->oformat;
    const int rgb = !!(av_pix_fmt_desc_get(target->pixels)->flags & AV_PIX_FMT_FLAG_RGB);
    char problem[160];

    if (rgb && job->options.range) {
        fputs("vvi: -range is for YUV, the output is in RGB\n", stderr);
        return AVERROR(EINVAL);
    }
    if (!rgb && target->color.range == AVCOL_RANGE_JPEG && job->encoder &&
        !vvi_says_full_range(container, job->encoder->id)) {
        snprintf(problem, sizeof(problem), "%s in %s cannot say that the video is in full range",
                 job->encoder->name, container->name);
        if (job->options.range) {
            if (vvi_says_full_range(av_guess_format("matroska", NULL, NULL), job->encoder->id))
                return vvi_accepts_mkv(&job->options, problem) ? VVI_ERROR_USE_MKV :
                                                                 AVERROR(EINVAL);
            fprintf(stderr, "vvi: %s\n", problem);
            return AVERROR(EINVAL);
        }
        fprintf(stderr, "vvi: %s, it becomes limited\n", problem);
        target->color.range = AVCOL_RANGE_MPEG;
    }
    if (vvi_is_limited(target))
        target->pixels = vvi_pixels_plain(target->pixels);
    return 0;
}

/* Opens the chain. When processing goes beyond black and white, the encoder gets the fewest
   more bits it has that lose nothing, or full range when that is enough and can be told. */
static int open_chain(Job *job)
{
    const int source = vvi_pixels_depth(job->format.pixels);
    enum VviOverflow overflow;
    int narrowed;
    VviFormat target;
    int ret;

    /* the decoder may only know now */
    if (job->format.pixels != job->source &&
        (ret = choose_pixels(job, job->format.pixels)) < 0)
        return ret;
    if (job->encoder) {
        job->options.video_codec = job->encoder->name;
        if ((ret = widen(job, &job->format, job->encoder->id)) < 0 ||
            (ret = check_aspect(job, job->encoder->id)) < 0)
            return ret;
    }
    if (job->options.sdr && (ret = choose_sdr_primaries(job)) < 0)
        return ret;
    if (job->options.boost && job->encoder &&
        (ret = check_primaries(job, job->encoder->id, "")) < 0)
        return ret;
    target = target_of(job);
    if ((ret = check_range(job, &target)) < 0 ||
        (ret = vvi_chain_set_target(job->chain, &target)) < 0 ||
        (ret = vvi_chain_open(job->chain, &job->format, job->options.bits)) < 0)
        return ret;
    overflow = vvi_chain_format(job->chain)->overflow;
    narrowed = vvi_chain_narrows(job->chain);
    if (overflow == VVI_NEAR && !job->options.range && job->encoder &&
        vvi_says_full_range(job->output.format->oformat, job->encoder->id)) {
        fputs("vvi: the output is in full range, to keep what goes beyond black and white\n",
              stderr);
        target.color.range = AVCOL_RANGE_JPEG;
        if ((ret = vvi_chain_set_target(job->chain, &target)) < 0)
            return ret;
    } else if (!depth_asked(&job->options) && job->encoder &&
               (narrowed || (overflow && target.color.range != AVCOL_RANGE_JPEG) ||
                overflow == VVI_BEYOND)) {
        /* the bits that a step got already are enough, and the subsampling is the one chosen */
        const int needed = vvi_pixels_depth(vvi_chain_pixels(job->chain)) +
                           (narrowed || overflow == VVI_NEAR);
        const VviMatch match =
            vvi_encoder_match(job->encoder,
                              at_least(job->pixels, FFMAX(needed, vvi_pixels_depth(job->pixels))));

        if (match.pixels != AV_PIX_FMT_NONE && !match.loss)
            target.pixels = match.pixels;
        if (vvi_pixels_depth(target.pixels) > vvi_pixels_depth(job->pixels))
            fprintf(stderr, "vvi: %d bits in the output, to keep every level\n",
                    vvi_pixels_depth(target.pixels));
        if (vvi_pixels_depth(target.pixels) <= source)
            fputs(narrowed ? "vvi: warning: no more bits than in the source: limited range has "
                             "fewer levels, some become one\n" :
                             "vvi: warning: no more bits than in the source: where processing goes "
                             "beyond black and white, some levels next to them become one\n",
                  stderr);
        if ((ret = vvi_chain_set_target(job->chain, &target)) < 0)
            return ret;
    }
    if (job->options.window)
        vvi_chain_set_window(job->chain, job->options.window);
    return 0;
}

/* Woven fields that nothing announces look like whole pictures to whoever reads the file: the
   video says it, or the container, or the output becomes Matroska */
static int check_fields(const Job *job, enum AVFieldOrder order, int said, const char *codec)
{
    const AVOutputFormat *container = job->output.format->oformat;
    char problem[160];

    if (!vvi_interlaced(order) || said || vvi_container_says_fields(container))
        return 0;
    snprintf(problem, sizeof(problem), "neither %s nor %s can say that the video is interlaced",
             codec, container->name);
    return vvi_accepts_mkv(&job->options, problem) ? VVI_ERROR_USE_MKV : AVERROR(EINVAL);
}

/* The file has one order of fields, that of its interlaced pictures */
static void follow_fields(Job *job, AVFrame *picture)
{
    const enum AVFieldOrder order = job->format.field_order;
    const int top = order == AV_FIELD_TT || order == AV_FIELD_TB;

    if (!(picture->flags & AV_FRAME_FLAG_INTERLACED)) {
        /* it has none, but encoders would take the one it gives for its neighbours too */
        if (vvi_interlaced(order))
            picture->flags = top ? picture->flags | AV_FRAME_FLAG_TOP_FIELD_FIRST
                                 : picture->flags & ~AV_FRAME_FLAG_TOP_FIELD_FIRST;
        return;
    }
    if (job->fields_changed ||
        (vvi_interlaced(order) && top == !!(picture->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST)))
        return;
    fputs(vvi_interlaced(order) ?
          "vvi: warning: the first field of the source changes on the way, players may show the "
          "fields in the wrong order\n" :
          "vvi: warning: the source becomes interlaced on the way, the output does not say it\n",
          stderr);
    job->fields_changed = 1;
}

/* Some encoders only take a few sizes: they get the hidden edges when they refuse the pictures
   without them */
static int start_output(Job *job)
{
    const int retry = vvi_input_hides(&job->input) && !job->needs_edges;
    int ret;

    /* what it says of a size is of no use when the other one suits */
    if (retry)
        av_log_set_level(AV_LOG_QUIET);
    ret = vvi_output_start(&job->output, vvi_chain_format(job->chain),
                           vvi_chain_delay(job->chain));
    av_log_set_level(AV_LOG_ERROR);
    if (ret < 0)
        return retry && ret == AVERROR(EINVAL) ? ERROR_NEEDS_EDGES :
               report("cannot write", job->options.output, ret);
    if (job->needs_edges && job->encoder)
        fprintf(stderr, "vvi: %s needs the edges that the source hides, they are kept\n",
                job->encoder->name);
    return 0;
}

static int process(Job *job, AVFrame *picture)
{
    VviColor color;
    int ret;

    if (!job->chain_opened) {
        job->format = vvi_input_format(&job->input, picture);
        job->format.overflow = job->goes_beyond ? VVI_NEAR : VVI_INSIDE;
        job->said = job->format.color;
        ret = open_chain(job);
        if (ret == VVI_ERROR_USE_MKV)
            return ret;
        if (ret < 0)
            return report("cannot process", job->options.input, ret);
        /* an unknown one is reported when it is opened */
        if (job->encoder &&
            (ret = check_fields(job, vvi_chain_format(job->chain)->field_order,
                                vvi_encoder_says_fields(job->encoder), job->encoder->name)) < 0)
            return ret;
        job->chain_opened = 1;
        if ((ret = start_output(job)) < 0)
            return ret;
    }
    /* the encoder cannot change format on the way, and nothing here converts */
    if (picture->width != job->format.width || picture->height != job->format.height ||
        picture->format != (int)job->format.pixels) {
        fprintf(stderr, "vvi: the source goes from %dx%d %s to %dx%d %s after %" PRId64
                " pictures, one output cannot hold both\n",
                job->format.width, job->format.height, av_get_pix_fmt_name(job->format.pixels),
                picture->width, picture->height, av_get_pix_fmt_name(picture->format),
                job->output.encoder.pictures);
        return AVERROR(ENOSYS);
    }
    color = vvi_color_of(picture);
    if (!job->color_changed && !vvi_color_equal(&color, &job->said)) {
        fputs("vvi: warning: the colorimetry of the source changes on the way, "
              "the output keeps the first one\n", stderr);
        job->color_changed = 1;
    }
    /* the range of the file is written at its start, and the steps are open: from there again */
    if (!job->goes_beyond && vvi_goes_beyond(picture, &job->format)) {
        if (!is_pipe(job->options.output))
            return ERROR_GOES_BEYOND;
        fprintf(stderr, "vvi: warning: the source goes beyond black or white, which a pipe learns "
                "too late: %s\n", changes_light(&job->options) ?
                "it may be clipped, a file as output brings it back" :
                "players may clip it, -range full keeps it");
        job->goes_beyond = 1;
    }
    follow_fields(job, picture);
    ret = vvi_chain_push(job->chain, picture);
    if (ret == AVERROR(ENOMEM) && vvi_chain_delay(job->chain) > 0)
        fputs("vvi: no memory left for the pictures held, a shorter -window takes less\n",
              stderr);
    return ret;
}

/* Sends the queued pictures through the chain */
static int drain(Job *job)
{
    AVFrame *picture;
    int ret = 0;

    while (ret >= 0 && (picture = vvi_fifo_pop(job->queue))) {
        ret = process(job, picture);
        av_frame_free(&picture);
    }
    return ret;
}

/* Moves every picture the decoder has ready into the queue */
static int collect(Job *job)
{
    for (;;) {
        int ret = vvi_input_receive(&job->input, job->frame);

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret < 0)
            return report("cannot decode", job->options.input, ret);
        if (vvi_fifo_full(job->queue) && (ret = drain(job)) < 0)
            return ret;
        ret = vvi_fifo_push(job->queue, job->frame);
        if (ret < 0)
            return report("cannot queue a picture", NULL, ret);
    }
}

/* Decodes a video packet (NULL: the end) and processes what comes out */
static int decode(Job *job, const AVPacket *packet)
{
    int ret = vvi_input_send(&job->input, packet);

    if (ret < 0)
        return report("cannot decode", job->options.input, ret);
    ret = collect(job);
    return ret < 0 ? ret : drain(job);
}

/* Reads the input to its end */
static int run(Job *job)
{
    int ret;

    while ((ret = vvi_input_read(&job->input, job->packet)) >= 0) {
        if (job->packet->stream_index == job->input.video && !job->copies_video) {
            ret = decode(job, job->packet);
        } else {
            ret = vvi_output_copy(&job->output, job->packet);
            if (ret < 0)
                report("cannot write", job->options.output, ret);
            else if (job->options.progress && job->copies_video &&
                     job->packet->stream_index == job->input.video &&
                     job->output.copied % 250 == 0)
                fprintf(stderr, "\r%" PRId64 " pictures", job->output.copied);
        }
        av_packet_unref(job->packet);
        if (ret < 0)
            return ret;
    }
    if (ret != AVERROR_EOF)
        return report("cannot read", job->options.input, ret);

    /* end of the input: empty the decoder and the queue, the chain, the encoder */
    ret = job->copies_video ? 0 : decode(job, NULL);
    if (ret < 0)
        return ret;
    if (job->chain_opened && (ret = vvi_chain_finish(job->chain)) < 0)
        return report("cannot process", job->options.input, ret);
    ret = vvi_output_finish(&job->output);
    if (ret < 0)
        return report("cannot finish", job->options.output, ret);
    return 0;
}

/* Finds how the times of the source change to reach the variant asked for */
static int set_cadence(Job *job)
{
    const AVRational rate = vvi_input_rate(&job->input);
    AVRational stretch;

    if (vvi_cadence(job->options.cadence, vvi_input_base_rate(&job->input), &stretch) < 0) {
        fprintf(stderr, "vvi: %s is neither at a whole rate nor at 1000/1001 of one, -cadence "
                "cannot be applied\n", job->options.input);
        return AVERROR(EINVAL);
    }
    if (stretch.num == stretch.den) {
        fprintf(stderr, "vvi: the cadence of the source is already %s\n", job->options.cadence);
        return 0;
    }
    job->input.stretch = stretch;
    fprintf(stderr, "vvi: from %.6g to %.6g pictures per second, sound, subtitles and chapters "
            "follow\n", av_q2d(rate), av_q2d(rate) / av_q2d(stretch));
    return 0;
}

/* The video cannot be written as it is, or a step changes it: it is encoded without loss, and
   the user only has to choose when this container has nothing for that */
static int encode_whole(Job *job)
{
    VviOptions *options = &job->options;
    const AVOutputFormat *container = job->output.format->oformat;
    const enum AVPixelFormat pixels = job->input.decoder->pix_fmt;
    const VviSource source = vvi_output_source(&job->output);
    VviProblem problem = { .container = container->name };
    VviEncoderChoice choice;

    options->video_codec = options->crf = NULL;
    options->lossless = 1;
    choice = vvi_encoder_choose(options, pixels, &source, container);
    if (choice.codec && !choice.match.loss)
        return 0;
    options->lossless = 0;
    options->video_codec = problem.lossy = vvi_encoder_lossy(pixels, &source, container);
    snprintf(problem.track, sizeof(problem.track), "the video (%s)",
             avcodec_get_name(job->input.decoder->codec_id));
    switch (vvi_fallback(options, &problem)) {
    case VVI_LOSSY:
        options->crf = VVI_CRF_HIGHEST;
        return 0;
    case VVI_MKV:
        options->video_codec = NULL;
        return VVI_ERROR_USE_MKV;
    default:
        return AVERROR(EINVAL);
    }
}

/* Its packets go straight to the output, only what they say of their colours may change */
static int copy_video(Job *job)
{
    const AVCodecParameters *video = job->input.format->streams[job->input.video]->codecpar;
    VviFormat format = announced(job);
    int ret = check_aspect(job, video->codec_id);

    if (ret < 0)
        return ret;
    /* Dolby Vision has colours of its own, that nothing else says */
    if (!av_packet_side_data_get(video->coded_side_data, video->nb_coded_side_data,
                                 AV_PKT_DATA_DOVI_CONF) &&
        (ret = widen(job, &format, video->codec_id)) < 0)
        return ret;
    vvi_input_keep_packets(&job->input);
    ret = vvi_output_start_copy(&job->output, ret ? &format.color : NULL);
    if (ret < 0)
        return report("cannot write", job->options.output, ret);
    job->copies_video = 1;
    return 0;
}

/* Pixels that the source already has change nothing */
static int changes_pixels(const Job *job)
{
    return job->options.pixels &&
           read_pixels(job->options.pixels) != vvi_pixels_plain(job->input.decoder->pix_fmt);
}

/* The video is copied when nothing changes its pictures and the container takes it, else encoded
   without loss, unless an option asks for a codec or for a quality */
static int choose_video(Job *job)
{
    VviOptions *options = &job->options;
    const AVOutputFormat *container = job->output.format->oformat;
    const int copy = options->video_codec && !strcmp(options->video_codec, "copy");
    const AVCodec *encoder = options->video_codec && !copy ?
                             avcodec_find_encoder_by_name(options->video_codec) : NULL;
    const int changed = options->depth || options->range || changes_pixels(job) ||
                        !vvi_chain_is_empty(job->chain);
    int asked, ret;

    if (encoder && !vvi_container_fits(container, encoder->id)) {
        fprintf(stderr, "vvi: warning: %s cannot hold %s, the video is kept without loss "
                "instead\n", container->name, encoder->name);
        options->video_codec = options->crf = options->preset = NULL;
    }
    asked = options->crf || options->preset || (options->video_codec && !copy);
    if (copy && (asked || changed)) {
        fputs("vvi: -c:v copy leaves the pictures as they are, the other options change them\n",
              stderr);
        return AVERROR(EINVAL);
    }
    if (asked)
        return 0;
    if (changed)
        return encode_whole(job);
    if (vvi_output_can_copy_video(&job->output)) {
        const enum AVCodecID codec = job->input.decoder->codec_id;

        if ((ret = check_fields(job, vvi_input_field_order(&job->input),
                                vvi_codec_says_fields(codec), avcodec_get_name(codec))) < 0)
            return ret;
        return copy_video(job);
    }
    if (copy)
        fprintf(stderr, "vvi: warning: %s cannot hold the video as it is, it is encoded again\n",
                container->name);
    return encode_whole(job);
}

/* The output may not be the input, and an existing one is only replaced on demand */
static int check_output(const VviOptions *options)
{
    if (is_pipe(options->output))
        return 0;
    if (vvi_same_file(options->input, options->output)) {
        fputs("vvi: the output is the input file\n", stderr);
        return AVERROR(EINVAL);
    }
    if (!options->overwrite && vvi_file_exists(options->output)) {
        fprintf(stderr, "vvi: %s exists, -y replaces it\n", options->output);
        return AVERROR(EEXIST);
    }
    return 0;
}

/* Gives the output the name and the container of Matroska: "film.mp4" -> "film.mkv" */
static int move_to_mkv(Job *job)
{
    const char *name = job->options.output, *end = name + strlen(name);

    if (is_pipe(name)) {
        vvi_output_close(&job->output);
        job->output = (VviOutput){ 0 };
        job->options.container = "matroska";
        return 0;
    }
    for (const char *p = end; p > name && p[-1] != '/' && p[-1] != '\\'; p--)
        if (p[-1] == '.') {
            end = p - 1;
            break;
        }
    job->mkv = av_asprintf("%.*s.mkv", (int)(end - name), name);
    if (!job->mkv)
        return AVERROR(ENOMEM);
    vvi_output_close(&job->output);
    job->output = (VviOutput){ 0 };
    job->options.output = job->mkv;
    job->options.container = "matroska";
    return check_output(&job->options);
}

/* Decides how each track is written */
static int open_output(Job *job)
{
    int ret = vvi_output_open(&job->output, &job->input, &job->options);

    if (ret < 0) {
        if (ret != VVI_ERROR_USE_MKV && ret != AVERROR(EINVAL))
            report("cannot prepare", job->options.output, ret);
        return ret;
    }
    if ((ret = choose_video(job)) < 0 || job->copies_video ||
        job->input.decoder->pix_fmt == AV_PIX_FMT_NONE)
        return ret;
    return choose_pixels(job, job->input.decoder->pix_fmt);
}

static int prepare(Job *job)
{
    int ret = vvi_input_open(&job->input, job->options.input);

    if (ret < 0)
        return report("cannot open", job->options.input, ret);
    job->options.playback = is_pipe(job->options.output);
    job->input.keeps_hidden = job->needs_edges;
    if (job->options.aspect) {
        job->input.aspect = read_aspect(job->options.aspect);
        if (!job->input.aspect.num)
            return report("cannot start", NULL, AVERROR(EINVAL));
    }
    if (job->options.cadence && (ret = set_cadence(job)) < 0)
        return ret;

    job->queue = vvi_fifo_new(QUEUE_PICTURES);
    job->packet = av_packet_alloc();
    job->frame = av_frame_alloc();
    job->chain = vvi_chain_new(write_picture, job);
    if (!job->queue || !job->packet || !job->frame || !job->chain)
        return report("cannot start", NULL, AVERROR(ENOMEM));
    if ((ret = add_steps(job)) < 0)
        return report("cannot start", NULL, ret);
    ret = open_output(job);
    /* it holds everything: this does not happen twice */
    if (ret == VVI_ERROR_USE_MKV && (ret = move_to_mkv(job)) >= 0)
        ret = open_output(job);
    return ret;
}

static void summarize(const Job *job)
{
    const char *start = job->options.progress ? "\r" : "";

    if (job->copies_video)
        fprintf(stderr, "%svvi: %" PRId64 " pictures written to %s, copied\n", start,
                job->output.copied, job->options.output);
    else
        fprintf(stderr, "%svvi: %" PRId64 " pictures written to %s with %s\n", start,
                job->output.encoder.pictures, job->options.output,
                job->output.encoder.codec->codec->name);
    if (job->input.damaged)
        fprintf(stderr, "vvi: warning: %" PRId64 " damaged packets skipped\n",
                job->input.damaged);
    if (job->input.timeline.jumps)
        fprintf(stderr, "vvi: warning: %" PRId64 " timestamp jumps in the source made continuous\n",
                job->input.timeline.jumps);
}

static void release(Job *job)
{
    vvi_chain_free(job->chain);
    vvi_fifo_free(job->queue);
    av_frame_free(&job->frame);
    av_packet_free(&job->packet);
    vvi_output_close(&job->output);
    vvi_input_close(&job->input);
}

/* From the start, with what was learnt */
static int start_again(Job *job, const VviOptions *options)
{
    Job again = { .options = *options, .source = AV_PIX_FMT_NONE,
                  .mkv = job->mkv,
                  .accepts_conversion = job->accepts_conversion,
                  .goes_beyond = job->goes_beyond, .needs_edges = job->needs_edges,
                  .gamut_told = job->gamut_told,
                  .output.asked = job->output.asked, .output.answer = job->output.answer };
    int ret;

    again.options.output = job->options.output;
    again.options.container = job->options.container;
    release(job);
    *job = again;
    ret = prepare(job);
    return ret < 0 ? ret : run(job);
}

int vvi_transcode(const VviOptions *options)
{
    Job job = { .options = *options, .source = AV_PIX_FMT_NONE };
    int ret;

    av_log_set_level(AV_LOG_ERROR);

    if ((ret = check_output(options)) < 0)
        return ret;

    ret = prepare(&job);
    if (ret >= 0)
        ret = run(&job);
    /* only the pictures said that the container, the range or their size does not suit */
    while (ret == VVI_ERROR_USE_MKV || ret == ERROR_GOES_BEYOND || ret == ERROR_NEEDS_EDGES) {
        if (ret == ERROR_GOES_BEYOND)
            job.goes_beyond = 1;
        else if (ret == ERROR_NEEDS_EDGES)
            job.needs_edges = 1;
        else if ((ret = move_to_mkv(&job)) < 0)
            break;
        ret = start_again(&job, options);
    }
    if (ret >= 0)
        summarize(&job);
    release(&job);
    /* created stays set once the output is closed */
    if (ret < 0 && job.output.created && !is_pipe(job.options.output))
        vvi_remove_file(job.options.output);
    av_free(job.mkv);
    return ret < 0 ? ret : 0;
}
