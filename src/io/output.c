/*
 * output.c - writing the encoded video and the copied streams
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include <libavutil/intreadwrite.h>

#include "container.h"
#include "output.h"

/* Copied packets kept while the first picture is not yet decoded */
#define HELD_MAX 4096

/* Sound that moves with objects is more than its channels */
static int has_objects(const AVCodecParameters *sound)
{
    return (sound->codec_id == AV_CODEC_ID_TRUEHD && sound->profile == AV_PROFILE_TRUEHD_ATMOS) ||
           (sound->codec_id == AV_CODEC_ID_EAC3 && sound->profile == AV_PROFILE_EAC3_DDP_ATMOS) ||
           (sound->codec_id == AV_CODEC_ID_DTS &&
            (sound->profile == AV_PROFILE_DTS_HD_MA_X ||
             sound->profile == AV_PROFILE_DTS_HD_MA_X_IMAX));
}

/* The tag of a sound the container cannot hold. AVI only writes what has a number: this one
   is for formats that never got theirs. */
static unsigned forced_tag(const AVOutputFormat *container)
{
    return !strcmp(container->name, "avi") ? 0xFFFF : 0;
}

/* Does this container take the sound, even if it cannot hold it and players may not read it?
   Tried in memory: what it says beforehand is not always true, MOV refuses TrueHD. */
static int accepts(const AVOutputFormat *container, const AVStream *from)
{
    AVFormatContext *trial = NULL;
    uint8_t *written = NULL;
    AVStream *to;
    int ret = avformat_alloc_output_context2(&trial, container, NULL, NULL);

    if (ret < 0)
        return 0;
    to = avformat_new_stream(trial, NULL);
    ret = to ? avcodec_parameters_copy(to->codecpar, from->codecpar) : AVERROR(ENOMEM);
    if (ret >= 0) {
        to->codecpar->codec_tag = vvi_container_fits(container, from->codecpar->codec_id) ?
                                  0 : forced_tag(container);
        to->time_base = from->time_base;
        ret = avio_open_dyn_buf(&trial->pb);
    }
    if (ret >= 0) {
        const int level = av_log_get_level();

        av_log_set_level(AV_LOG_QUIET);
        ret = avformat_write_header(trial, NULL);
        av_log_set_level(level);
        avio_close_dyn_buf(trial->pb, &written);
        av_free(written);
    }
    avformat_free_context(trial);
    return ret >= 0;
}

/* Can this sound be written as it is? AVI has no timestamps that could be moved. */
static int can_copy_sound(const VviOutput *output, const AVStream *from)
{
    const enum AVCodecID codec = from->codecpar->codec_id;
    const AVOutputFormat *container = output->format->oformat;
    const AVRational stretch = output->input->stretch;

    return vvi_container_fits(container, codec) && accepts(container, from) &&
           (stretch.num == stretch.den || av_get_exact_bits_per_sample(codec) > 0 ||
            strcmp(container->name, "avi") != 0);
}

/* No way of writing this sound keeps all of it: the user decides. Returns as
   choose_sound(). */
static int fall_back(VviOutput *output, const AVStream *from, int index, VviSound **sound)
{
    const AVOutputFormat *container = output->format->oformat;
    const AVRational stretch = output->input->stretch;
    const char *name = avcodec_get_name(from->codecpar->codec_id);
    VviProblem problem = {
        .container = container->name,
        .objects = has_objects(from->codecpar),
    };
    const int writes = accepts(container, from);
    VviSound *lossless = problem.objects ? vvi_sound_new(from, stretch, container, NULL) : NULL;
    VviSound *lossy = vvi_sound_new(from, stretch, container, VVI_SOUND_LOSSY);

    problem.original = writes && vvi_container_fits(container, from->codecpar->codec_id);
    problem.force = writes && !problem.original;
    if (!strcmp(container->name, "matroska") && !problem.original && !problem.force && !lossy) {
        fprintf(stderr, "vvi: warning: stream %d (%s) can neither be copied nor decoded, it is "
                "left out\n", index, name);
        return 0;
    }
    snprintf(problem.track, sizeof(problem.track), "stream %d (%s)", index, name);
    if (lossless)
        problem.lossless = avcodec_get_name(vvi_sound_codec(lossless)->codec_id);
    if (lossy)
        problem.lossy = avcodec_get_name(vvi_sound_codec(lossy)->codec_id);
    /* the answer goes for the next tracks, as long as it means something for them */
    if (!output->asked || (output->answer == VVI_ORIGINAL && !problem.original) ||
        (output->answer == VVI_FORCE && !problem.force) ||
        (output->answer == VVI_LOSSLESS && !lossless) ||
        (output->answer == VVI_LOSSY && !lossy)) {
        output->answer = vvi_fallback(output->options, &problem);
        output->asked = 1;
    }
    if (output->answer == VVI_LOSSLESS)
        FFSWAP(VviSound *, *sound, lossless);
    else if (output->answer == VVI_LOSSY)
        FFSWAP(VviSound *, *sound, lossy);
    vvi_sound_free(lossless);
    vvi_sound_free(lossy);
    if (output->answer == VVI_MKV)
        return VVI_ERROR_USE_MKV;
    if (output->answer == VVI_FORCE) {
        fprintf(stderr, "vvi: warning: stream %d (%s) is written unprocessed in %s, players may "
                "not read it\n", index, name, container->name);
        output->still[index] = !strcmp(container->name, "avi");
        return 1;
    }
    if (output->answer == VVI_ORIGINAL) {
        fprintf(stderr, "vvi: warning: stream %d (%s) does not follow the cadence, it drifts "
                "from the pictures by 3.6 seconds in an hour\n", index, name);
        output->still[index] = 1;
        return 1;
    }
    return *sound ? 1 : AVERROR(EINVAL);
}

/* The track of the source is kept whole wherever it can be. Else it is encoded, without
   loss unless another codec is asked for. What cannot be done as asked is done in the
   same way, and the user only has to choose when something would be lost.
   VLC and ffplay follow timestamps that were moved; Firefox 162 clicks where packets no
   longer touch, and drifts when they overlap.
   Fills *sound when it is encoded; returns 1 to write it, 0 to leave it out, or an
   AVERROR. */
static int choose_sound(VviOutput *output, const AVStream *from, int index, VviSound **sound)
{
    const char *asked = output->options->audio_codec;
    const char *name = avcodec_get_name(from->codecpar->codec_id);
    const int copy = !asked || !strcmp(asked, "copy");

    if (copy && can_copy_sound(output, from))
        return 1;
    if (!copy)
        *sound = vvi_sound_new(from, output->input->stretch, output->format->oformat, asked);
    if (!*sound && asked)
        fprintf(stderr, "vvi: warning: %s cannot hold stream %d (%s) %s\n",
                output->format->oformat->name, index, name,
                copy ? "as it is" : "encoded as asked");
    if (!*sound && !copy && can_copy_sound(output, from)) {
        fprintf(stderr, "vvi: stream %d (%s) is copied instead\n", index, name);
        return 1;
    }
    /* nothing encodes objects: losing them is for the user to decide */
    if (!*sound && !has_objects(from->codecpar))
        *sound = vvi_sound_new(from, output->input->stretch, output->format->oformat, NULL);
    if (!*sound) {
        const int ret = fall_back(output, from, index, sound);

        if (ret <= 0)
            return ret;
        if (!*sound)
            return 1;
    }
    fprintf(stderr, "vvi: stream %d (%s) is encoded again in %s%s\n", index, name,
            avcodec_get_name(vvi_sound_codec(*sound)->codec_id),
            vvi_sound_has_loss(*sound) ? ", with some loss" : "");
    if (has_objects(from->codecpar))
        fprintf(stderr, "vvi: warning: stream %d keeps its channels but not its objects (Atmos, "
                "DTS:X)\n", index);
    return 1;
}

/* Makes sound that is not compressed follow the cadence: it is declared a little slower
   or faster, which leaves no gap. For the others the timestamps of the packets do it, see
   write_copy(). */
static void move_samples(AVCodecParameters *sound, AVRational stretch)
{
    if (av_get_exact_bits_per_sample(sound->codec_id) > 0) {
        sound->sample_rate = (int)av_rescale(sound->sample_rate, stretch.den, stretch.num);
        sound->bit_rate = av_rescale(sound->bit_rate, stretch.den, stretch.num);
    }
}

static int copy_stream(VviOutput *output, const AVStream *from, int index)
{
    enum AVMediaType type = from->codecpar->codec_type;
    VviSound *sound = NULL;
    AVStream *to;
    int ret;

    if (type != AVMEDIA_TYPE_AUDIO && type != AVMEDIA_TYPE_SUBTITLE &&
        type != AVMEDIA_TYPE_ATTACHMENT)
        return 0;
    if (type == AVMEDIA_TYPE_AUDIO) {
        ret = choose_sound(output, from, index, &sound);
        if (ret <= 0)
            return ret;
        output->sounds[index] = sound;
    } else if (!vvi_container_fits(output->format->oformat, from->codecpar->codec_id)) {
        fprintf(stderr, "vvi: warning: stream %d (%s) is not copied, %s cannot hold it\n",
                index, avcodec_get_name(from->codecpar->codec_id),
                output->format->oformat->name);
        return 0;
    }
    to = avformat_new_stream(output->format, NULL);
    if (!to)
        return AVERROR(ENOMEM);
    ret = sound ? avcodec_parameters_from_context(to->codecpar, vvi_sound_codec(sound)) :
                  avcodec_parameters_copy(to->codecpar, from->codecpar);
    if (ret < 0)
        return ret;
    if (type == AVMEDIA_TYPE_AUDIO && !sound && !output->still[index])
        move_samples(to->codecpar, output->input->stretch);
    to->codecpar->codec_tag = type == AVMEDIA_TYPE_AUDIO && !sound &&
                              !vvi_container_fits(output->format->oformat,
                                                  from->codecpar->codec_id) ?
                              forced_tag(output->format->oformat) : 0;
    to->time_base = sound ? vvi_sound_codec(sound)->time_base : from->time_base;
    to->disposition = from->disposition;
    av_dict_copy(&to->metadata, from->metadata, 0);
    output->map[index] = to->index;
    return 0;
}

static int copy_chapters(VviOutput *output, const VviInput *input)
{
    const AVFormatContext *from = input->format;
    AVFormatContext *to = output->format;

    if (!from->nb_chapters)
        return 0;
    to->chapters = av_calloc(from->nb_chapters, sizeof(*to->chapters));
    if (!to->chapters)
        return AVERROR(ENOMEM);
    for (unsigned i = 0; i < from->nb_chapters; i++) {
        const AVChapter *source = from->chapters[i];
        AVChapter *chapter = av_mallocz(sizeof(*chapter));
        const int64_t shift = av_rescale_q(input->start, AV_TIME_BASE_Q, source->time_base);
        const AVRational unit = av_mul_q(source->time_base, input->stretch);

        if (!chapter)
            return AVERROR(ENOMEM);
        chapter->id = source->id;
        chapter->time_base = AV_TIME_BASE_Q;
        chapter->start = av_rescale_q(source->start - shift, unit, AV_TIME_BASE_Q);
        chapter->end = av_rescale_q(source->end - shift, unit, AV_TIME_BASE_Q);
        av_dict_copy(&chapter->metadata, source->metadata, 0);
        to->chapters[to->nb_chapters++] = chapter;
    }
    return 0;
}

int vvi_output_open(VviOutput *output, const VviInput *input, const VviOptions *options)
{
    const AVFormatContext *from = input->format;
    const AVOutputFormat *container = vvi_container(options);
    int ret;

    if (!container)
        return AVERROR_MUXER_NOT_FOUND;
    output->input = input;
    output->options = options;
    ret = avformat_alloc_output_context2(&output->format, container, NULL, options->output);
    if (ret < 0)
        return ret;

    /* TrueHD in MP4 is standard, but libavformat still calls it experimental */
    output->format->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;

    output->map_size = from->nb_streams;
    output->map = av_malloc_array(output->map_size, sizeof(*output->map));
    output->sounds = av_calloc(output->map_size, sizeof(*output->sounds));
    output->still = av_calloc(output->map_size, sizeof(*output->still));
    output->held = av_calloc(HELD_MAX, sizeof(*output->held));
    output->packet = av_packet_alloc();
    if (!output->map || !output->sounds || !output->still || !output->held || !output->packet)
        return AVERROR(ENOMEM);

    for (int i = 0; i < output->map_size; i++) {
        output->map[i] = -1;
        if (i == input->video) {
            output->video = avformat_new_stream(output->format, NULL);
            if (!output->video)
                return AVERROR(ENOMEM);
            output->map[i] = output->video->index;
        } else if ((ret = copy_stream(output, from->streams[i], i)) < 0) {
            return ret;
        }
    }
    output->last_dts = av_malloc_array(output->format->nb_streams, sizeof(*output->last_dts));
    if (!output->last_dts)
        return AVERROR(ENOMEM);
    for (unsigned i = 0; i < output->format->nb_streams; i++)
        output->last_dts[i] = AV_NOPTS_VALUE;

    av_dict_copy(&output->format->metadata, from->metadata, 0);
    return copy_chapters(output, input);
}

/* Writes a packet whose timestamps are in the time base `from` */
static int write_packet(VviOutput *output, AVPacket *packet, int stream, AVRational from)
{
    AVStream *to = output->format->streams[stream];
    int step = output->format->oformat->flags & AVFMT_TS_NONSTRICT ? 0 : 1;

    packet->stream_index = stream;
    packet->pos = -1;
    av_packet_rescale_ts(packet, from, to->time_base);

    /* Muxers refuse timestamps that go backwards, as broken sources have. Equal
       ones are fine where the format allows them: TrueHD packets are shorter
       than Matroska's millisecond, pushing each one forward would slow the sound. */
    if (packet->dts == AV_NOPTS_VALUE)
        packet->dts = packet->pts;
    if (packet->dts != AV_NOPTS_VALUE && output->last_dts[stream] != AV_NOPTS_VALUE &&
        packet->dts < output->last_dts[stream] + step) {
        packet->dts = output->last_dts[stream] + step;
        if (packet->pts != AV_NOPTS_VALUE && packet->pts < packet->dts)
            packet->pts = packet->dts;
    }
    output->last_dts[stream] = packet->dts;
    return av_interleaved_write_frame(output->format, packet);
}

/* Sends a packet (NULL: the end) of sound that is encoded again, and writes what
   comes out */
static int write_sound(VviOutput *output, int index, const AVPacket *packet)
{
    VviSound *sound = output->sounds[index];
    int ret = vvi_sound_send(sound, packet);

    while (ret >= 0) {
        ret = vvi_sound_receive(sound, output->packet);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret >= 0)
            ret = write_packet(output, output->packet, output->map[index],
                               vvi_sound_codec(sound)->time_base);
    }
    return ret;
}

/* Completes a packet of the video of the source. Returns 0 when it cannot be shown:
   before the first whole picture there is nothing to build on. */
static int complete_picture(VviOutput *output, AVPacket *packet)
{
    const VviInput *input = output->input;
    const AVStream *stream = input->format->streams[input->video];
    const AVRational rate = vvi_input_rate(input);
    int64_t length = packet->duration;

    if (!output->copied && !(packet->flags & AV_PKT_FLAG_KEY))
        return 0;
    if (length <= 0 && rate.num > 0)
        length = av_rescale_q(1, av_inv_q(rate), stream->time_base);
    /* decoded in another order than shown, the first pictures have no decoding time in
       some files: they come before the first one is shown */
    if (packet->dts == AV_NOPTS_VALUE) {
        if (!output->copied && packet->pts != AV_NOPTS_VALUE)
            output->next_dts = packet->pts - stream->codecpar->video_delay * length;
        packet->dts = packet->pts == AV_NOPTS_VALUE ? output->next_dts :
                                                      FFMIN(output->next_dts, packet->pts);
    }
    if (packet->pts == AV_NOPTS_VALUE)
        packet->pts = packet->dts;
    output->next_dts = packet->dts + length;
    output->copied++;
    return 1;
}

/* A damaged picture that the filter cannot read goes as it is, like without the filter */
static int label_picture(VviOutput *output, AVPacket *packet)
{
    AVPacket *original = av_packet_clone(packet);
    int ret;

    if (!original)
        return AVERROR(ENOMEM);
    if ((ret = av_bsf_send_packet(output->label, packet)) < 0 ||
        (ret = av_bsf_receive_packet(output->label, packet)) < 0) {
        av_bsf_flush(output->label);
        av_packet_unref(packet);
        av_packet_move_ref(packet, original);
    }
    av_packet_free(&original);
    return ret == AVERROR(ENOMEM) ? ret : 0;
}

static int write_copy(VviOutput *output, AVPacket *packet)
{
    const VviInput *input = output->input;
    const int index = packet->stream_index;
    const AVRational unit = input->format->streams[index]->time_base;
    const int64_t shift = av_rescale_q(input->start, AV_TIME_BASE_Q, unit);

    if (packet->pts != AV_NOPTS_VALUE)
        packet->pts -= shift;
    if (packet->dts != AV_NOPTS_VALUE)
        packet->dts -= shift;
    if (index == input->video) {
        int ret;

        if (!complete_picture(output, packet))
            return 0;
        /* one picture gives one picture */
        if (output->layout && ((ret = av_bsf_send_packet(output->layout, packet)) < 0 ||
                               (ret = av_bsf_receive_packet(output->layout, packet)) < 0))
            return ret;
        if (output->label && (ret = label_picture(output, packet)) < 0)
            return ret;
    }
    if (output->sounds[index])
        return write_sound(output, index, packet);
    /* sound and subtitles follow the cadence: a longer unit makes every time longer */
    return write_packet(output, packet, output->map[index],
                        output->still[index] ? unit : av_mul_q(unit, input->stretch));
}

int vvi_output_copy(VviOutput *output, AVPacket *packet)
{
    /* Some inputs add streams while being read: those are not in the map */
    if (packet->stream_index >= output->map_size || output->map[packet->stream_index] < 0)
        return 0;
    if (output->header_written)
        return write_copy(output, packet);

    if (output->held_count == HELD_MAX) {
        fputs("vvi: no video picture could be decoded\n", stderr);
        return AVERROR_INVALIDDATA;
    }
    output->held[output->held_count] = av_packet_clone(packet);
    if (!output->held[output->held_count])
        return AVERROR(ENOMEM);
    output->held_count++;
    return 0;
}

/* Last resort: every track was accepted, but not all of them together */
static void report_unforeseen(const VviOutput *output)
{
    fprintf(stderr, "vvi: this combination was not foreseen, %s refuses it:",
            output->format->oformat->name);
    for (unsigned i = 0; i < output->format->nb_streams; i++)
        fprintf(stderr, "%s %s", i ? "," : "",
                avcodec_get_name(output->format->streams[i]->codecpar->codec_id));
    fputs("\n", stderr);
}

static int write_header(VviOutput *output)
{
    int ret;

    if (!(output->format->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&output->format->pb, output->options->output, AVIO_FLAG_WRITE);
        if (ret < 0)
            return ret;
        output->created = 1;
    }
    ret = avformat_write_header(output->format, NULL);
    if (ret < 0) {
        report_unforeseen(output);
        return ret;
    }
    output->header_written = 1;

    for (int i = 0; i < output->held_count; i++) {
        ret = write_copy(output, output->held[i]);
        av_packet_free(&output->held[i]);
        if (ret < 0)
            return ret;
    }
    output->held_count = 0;
    return 0;
}

/* How to show the pictures: rotation, 3D, 360 degrees */
static int copy_presentation(AVCodecParameters *to, const AVCodecParameters *from)
{
    static const enum AVPacketSideDataType types[] = {
        AV_PKT_DATA_DISPLAYMATRIX, AV_PKT_DATA_STEREO3D, AV_PKT_DATA_SPHERICAL,
    };

    for (size_t i = 0; i < sizeof(types) / sizeof(*types); i++) {
        const AVPacketSideData *data = av_packet_side_data_get(from->coded_side_data,
                                                               from->nb_coded_side_data, types[i]);
        AVPacketSideData *copy;

        if (!data)
            continue;
        copy = av_packet_side_data_new(&to->coded_side_data, &to->nb_coded_side_data,
                                       types[i], data->size, 0);
        if (!copy)
            return AVERROR(ENOMEM);
        memcpy(copy->data, data->data, data->size);
    }
    return 0;
}

/* Edges that the pictures still have and that are not to be shown */
static int say_hidden(AVCodecParameters *video, const VviInput *input)
{
    AVPacketSideData *data;

    if (!input->keeps_hidden || !vvi_input_hides(input))
        return 0;
    data = av_packet_side_data_new(&video->coded_side_data, &video->nb_coded_side_data,
                                   AV_PKT_DATA_FRAME_CROPPING, sizeof(input->hidden), 0);
    if (!data)
        return AVERROR(ENOMEM);
    for (int i = 0; i < 4; i++)
        AV_WL32(data->data + 4 * i, input->hidden[i]);
    return 0;
}

/* What the encoder is chosen after */
static enum AVCodecID source_codec(const VviOutput *output)
{
    const enum AVCodecID source =
        output->input->format->streams[output->input->video]->codecpar->codec_id;

    /* televisions only take HDR10 in HEVC, or in AV1 */
    return output->options->hdr && !vvi_codec_is_lossless(source) ? AV_CODEC_ID_HEVC : source;
}

VviSource vvi_output_source(const VviOutput *output)
{
    const VviInput *input = output->input;
    const AVCodecParameters *video = input->format->streams[input->video]->codecpar;
    uint32_t hidden[4] = { 0 };

    if (!input->keeps_hidden && vvi_input_hides(input))
        memcpy(hidden, input->hidden, sizeof(hidden));
    return (VviSource){
        .codec = source_codec(output),
        .width = video->width - (int)(hidden[2] + hidden[3]),
        .height = video->height - (int)(hidden[0] + hidden[1]),
        .interlaced = vvi_interlaced(vvi_input_field_order(input)),
    };
}

VviEncoderChoice vvi_output_choose(const VviOutput *output, enum AVPixelFormat pixels)
{
    const VviSource source = vvi_output_source(output);

    return vvi_encoder_choose(output->options, pixels, &source, output->format->oformat);
}

/* Players of Apple expect this tag for HEVC in MP4 and MOV */
static void tag_video(AVCodecParameters *video, const char *container)
{
    if (video->codec_id == AV_CODEC_ID_HEVC &&
        (!strcmp(container, "mp4") || !strcmp(container, "mov")))
        video->codec_tag = MKTAG('h', 'v', 'c', '1');
}

/* Opens the encoder and describes what it makes to the container */
static int start_video(VviOutput *output, const VviFormat *format)
{
    const AVOutputFormat *container = output->format->oformat;
    const AVStream *source = output->input->format->streams[output->input->video];
    AVStream *video = output->video;
    const AVCodecContext *codec;
    int ret = vvi_encoder_open(&output->encoder, output->options, format,
                               source_codec(output), container);

    if (ret < 0)
        return ret;
    codec = output->encoder.codec;
    ret = avcodec_parameters_from_context(video->codecpar, codec);
    if (ret < 0)
        return ret;
    video->codecpar->field_order = format->field_order;
    if ((ret = copy_presentation(video->codecpar, source->codecpar)) < 0 ||
        (ret = say_hidden(video->codecpar, output->input)) < 0)
        return ret;
    video->time_base = codec->time_base;
    /* the pictures place themselves: no rate is promised when it varies */
    if (!format->variable_rate)
        video->avg_frame_rate = codec->framerate;
    /* MP4 counts long films in 32 bits with this unit, which suits every usual rate */
    if ((container->flags & AVFMT_VARIABLE_FPS) && codec->time_base.den == VVI_TICKS)
        video->time_base = (AVRational){ 1, VVI_TICKS / 6 };
    video->sample_aspect_ratio = codec->sample_aspect_ratio;
    video->disposition = source->disposition;
    av_dict_copy(&video->metadata, source->metadata, 0);
    tag_video(video->codecpar, container->name);
    return 0;
}

/* Encodes a picture (NULL drains the encoder) and writes what comes out */
static int encode(VviOutput *output, AVFrame *picture)
{
    int ret = vvi_encoder_send(&output->encoder, picture);

    while (ret >= 0) {
        ret = vvi_encoder_receive(&output->encoder, output->packet);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 0;
        if (ret >= 0)
            ret = write_packet(output, output->packet, output->video->index,
                               output->encoder.codec->time_base);
    }
    return ret;
}

int vvi_output_start(VviOutput *output, const VviFormat *format, double delay)
{
    int ret = start_video(output, format);

    /* the muxer waits that much longer for the pictures before it writes the sound */
    output->format->max_interleave_delta += (int64_t)(delay * AV_TIME_BASE);
    return ret < 0 ? ret : write_header(output);
}

int vvi_output_can_copy_video(const VviOutput *output)
{
    const AVStream *source = output->input->format->streams[output->input->video];
    const AVCodecParameters *video = source->codecpar;
    const AVOutputFormat *container = output->format->oformat;

    if (!vvi_container_fits(container, video->codec_id))
        return 0;
    /* AVI shows pictures in the order it holds them, at a fixed rate */
    return (container->flags & AVFMT_VARIABLE_FPS) ||
           (!video->video_delay && !vvi_input_is_variable(output->input));
}

/* Passes the copied pictures through a filter, whose name may be followed by options */
static int open_filter(VviOutput *output, const char *name, AVRational unit, AVBSFContext **filter)
{
    AVCodecParameters *video = output->video->codecpar;
    int ret = av_bsf_list_parse_str(name, filter);

    if (ret < 0 || (ret = avcodec_parameters_copy((*filter)->par_in, video)) < 0)
        return ret;
    (*filter)->time_base_in = unit;
    if ((ret = av_bsf_init(*filter)) < 0)
        return ret;
    return avcodec_parameters_copy(video, (*filter)->par_out);
}

/* Matroska and MP4 give the length of each part of an H.264 picture, AVI wants a mark
   before it. The parts are the same. */
static int open_layout(VviOutput *output, const AVStream *source)
{
    if (source->codecpar->codec_id != AV_CODEC_ID_H264 ||
        strcmp(output->format->oformat->name, "avi") != 0)
        return 0;
    return open_filter(output, "h264_mp4toannexb", source->time_base, &output->layout);
}

/* Players believe the video before the container: both say it, where the video can */
static const char *metadata_filter(enum AVCodecID codec)
{
    switch (codec) {
    case AV_CODEC_ID_H264:
        return "h264_metadata";
    case AV_CODEC_ID_HEVC:
        return "hevc_metadata";
    case AV_CODEC_ID_MPEG2VIDEO:
        return "mpeg2_metadata";
    case AV_CODEC_ID_AV1:
        return "av1_metadata";
    case AV_CODEC_ID_PRORES:
        return "prores_metadata";
    default:
        return NULL;
    }
}

/* Says other colours in the video */
static void label_colors(AVCodecParameters *video, const VviColor *color, char *options,
                         size_t size)
{
    const char *spelling = "colour_primaries=%d:transfer_characteristics=%d:"
                           "matrix_coefficients=%d";
    enum AVColorSpace matrix = color->matrix;

    if (video->codec_id == AV_CODEC_ID_AV1) {
        spelling = "color_primaries=%d:transfer_characteristics=%d:matrix_coefficients=%d";
    } else if (video->codec_id == AV_CODEC_ID_PRORES) {
        spelling = "color_primaries=%d:color_trc=%d:colorspace=%d";
        /* the same numbers, under the only name it has for them */
        if (matrix == AVCOL_SPC_BT470BG)
            matrix = AVCOL_SPC_SMPTE170M;
    }
    snprintf(options, size, spelling, color->primaries, color->transfer, matrix);
    video->color_primaries = color->primaries;
    video->color_trc = color->transfer;
    video->color_space = matrix;
}

/* Says another shape in the video. The container does it for those that cannot. */
static void label_aspect(const VviOutput *output, char *options, size_t size)
{
    const enum AVCodecID codec = output->video->codecpar->codec_id;
    const AVRational aspect = output->input->aspect;
    const AVRational pixel = vvi_input_pixel_shape(output->input);

    if (aspect.num <= 0)
        return;
    if (codec == AV_CODEC_ID_H264 || codec == AV_CODEC_ID_HEVC)
        snprintf(options, size, "sample_aspect_ratio=%d/%d", pixel.num, pixel.den);
    else if (codec == AV_CODEC_ID_MPEG2VIDEO && vvi_mpeg2_has_aspect(aspect))
        snprintf(options, size, "display_aspect_ratio=%d/%d", aspect.num, aspect.den);
}

/* The container of the source hides edges, and that of the output cannot: the video says it, if it
   can. Else they are shown, as the pictures do not change. */
static void label_edges(const VviOutput *output, char *options, size_t size)
{
    const enum AVCodecID codec = output->video->codecpar->codec_id;
    uint32_t edges[4];

    if (!vvi_input_container_hides(output->input) ||
        vvi_container_hides(output->format->oformat))
        return;
    if ((codec == AV_CODEC_ID_H264 || codec == AV_CODEC_ID_HEVC) &&
        vvi_input_find_hidden(output->input, edges) >= 0)
        snprintf(options, size, "crop_top=%u:crop_bottom=%u:crop_left=%u:crop_right=%u",
                 edges[0], edges[1], edges[2], edges[3]);
    else
        fprintf(stderr, "vvi: %s in %s cannot say that the source hides some edges, they are "
                "shown\n", avcodec_get_name(codec), output->format->oformat->name);
}

/* Writes in the video what it says of itself, when that changes */
static int open_label(VviOutput *output, const AVStream *source, const VviColor *color)
{
    const char *filter = metadata_filter(output->video->codecpar->codec_id);
    char parts[3][128] = { "", "", "" }, name[480];
    size_t length;

    if (color)
        label_colors(output->video->codecpar, color, parts[0], sizeof(parts[0]));
    label_edges(output, parts[1], sizeof(parts[1]));
    label_aspect(output, parts[2], sizeof(parts[2]));
    if (!filter || (!*parts[0] && !*parts[1] && !*parts[2]))
        return 0;
    length = (size_t)snprintf(name, sizeof(name), "%s", filter);
    for (int i = 0, first = 1; i < 3; i++)
        if (*parts[i]) {
            length += (size_t)snprintf(name + length, sizeof(name) - length, "%c%s",
                                       first ? '=' : ':', parts[i]);
            first = 0;
        }
    return open_filter(output, name, source->time_base, &output->label);
}

int vvi_output_start_copy(VviOutput *output, const VviColor *color)
{
    const VviInput *input = output->input;
    AVStream *source = input->format->streams[input->video];
    const AVOutputFormat *container = output->format->oformat;
    const AVRational rate = vvi_input_rate(input);
    AVStream *video = output->video;
    unsigned tag = 0;
    int ret = avcodec_parameters_copy(video->codecpar, source->codecpar);

    if (ret < 0 || (ret = open_layout(output, source)) < 0 ||
        (ret = open_label(output, source, color)) < 0)
        return ret;
    /* the name of the codec stays if it means the same there */
    if (av_codec_get_id(container->codec_tag, source->codecpar->codec_tag) !=
            source->codecpar->codec_id &&
        !av_codec_get_tag2(container->codec_tag, source->codecpar->codec_id, &tag))
        tag = 0;
    else if (!tag)
        tag = source->codecpar->codec_tag;
    video->codecpar->codec_tag = container->codec_tag ? tag : 0;
    tag_video(video->codecpar, container->name);

    video->time_base = (AVRational){ 1, VVI_TICKS / 6 };
    if (rate.num > 0 && rate.den > 0) {
        const AVRational moved = av_div_q(rate, input->stretch);

        if (!(container->flags & AVFMT_VARIABLE_FPS))
            video->time_base = av_inv_q(moved);
        if (!vvi_input_is_variable(input))
            video->avg_frame_rate = moved;
    }
    video->sample_aspect_ratio = vvi_input_pixel_shape(input);
    video->codecpar->sample_aspect_ratio = video->sample_aspect_ratio;
    video->disposition = source->disposition;
    av_dict_copy(&video->metadata, source->metadata, 0);
    return write_header(output);
}

int vvi_output_picture(VviOutput *output, AVFrame *picture)
{
    return encode(output, picture);
}

int vvi_output_finish(VviOutput *output)
{
    int ret;

    if (!output->header_written) {
        fputs("vvi: no video picture could be decoded\n", stderr);
        return AVERROR_INVALIDDATA;
    }
    ret = output->encoder.codec ? encode(output, NULL) : 0;
    for (int i = 0; ret >= 0 && i < output->map_size; i++)
        if (output->sounds[i])
            ret = write_sound(output, i, NULL);
    if (ret < 0)
        return ret;
    return av_write_trailer(output->format);
}

void vvi_output_close(VviOutput *output)
{
    for (int i = 0; i < output->held_count; i++)
        av_packet_free(&output->held[i]);
    av_freep(&output->held);
    for (int i = 0; output->sounds && i < output->map_size; i++)
        vvi_sound_free(output->sounds[i]);
    av_freep(&output->sounds);
    av_freep(&output->still);
    av_bsf_free(&output->layout);
    av_bsf_free(&output->label);
    av_freep(&output->map);
    av_freep(&output->last_dts);
    av_packet_free(&output->packet);
    vvi_encoder_close(&output->encoder);
    if (output->format) {
        if (!(output->format->oformat->flags & AVFMT_NOFILE))
            avio_closep(&output->format->pb);
        avformat_free_context(output->format);
        output->format = NULL;
    }
}
