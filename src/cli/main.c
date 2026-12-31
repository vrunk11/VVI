/*
 * main.c - the vvi program
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#define isatty _isatty
#else
#include <unistd.h>
#endif

#include "vvi/transcode.h"
#include "vvi/version.h"

/* Would the output be shown as text? For Windows, NUL is a terminal too. */
static int output_is_console(void)
{
#ifdef _WIN32
    DWORD mode;

    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
#else
    return isatty(1);
#endif
}

enum { EXIT_DONE = 0, EXIT_FAILED = 1, EXIT_USAGE = 2 };

static void usage(FILE *out)
{
    fputs("usage: vvi [options] input [output]\n"
          "  -i FILE        input\n"
          "  -o FILE        output (default: the input's name with .vvi.mkv); - for a pipe\n"
          "  -f FORMAT      container of the output: mkv, mp4, mov, ts... (default: as the\n"
          "                 name given to the output says, or else mkv)\n"
          "  -c:v NAME      video encoder, or copy (default: copy when nothing changes the\n"
          "                 pictures, else ffv1, lossless, or another lossless one where the\n"
          "                 container cannot take it; for a pipe, H.264 or HEVC without loss,\n"
          "                 that players decode fast; with -crf or -preset, one like the\n"
          "                 source, or better)\n"
          "  -c:a NAME      audio: copy, or flac, alac, ac3, aac to encode it again (default:\n"
          "                 copy, or flac where the container cannot take it; also for\n"
          "                 -cadence: only the times of the packets change, ask for\n"
          "                 flac if a player such as Firefox stumbles on that)\n"
          "  -crf VALUE     quality, lower is better (default: 18 with libx264/libx265)\n"
          "  -preset NAME   encoder speed preset\n"
          "  -depth BITS    bits per sample of the output, 8 to 16 (default: like the source,\n"
          "                 with the fewest more that keep what processing\n"
          "                 puts beyond black and white)\n"
          "  -pix_fmt NAME  pixel format of the output, as in FFmpeg: yuv420p, yuv422p10,\n"
          "                 yuv444p12, gbrp... (default: the chroma subsampling, or the RGB,\n"
          "                 of the source); it says the depth too, so it goes without -depth\n"
          "  -range NAME    limited or full, whatever the source has: the pictures are brought\n"
          "                 to it (default: like the source, or full when that keeps what\n"
          "                 goes beyond black and white)\n"
          "  -aspect SHAPE  shape of the picture on screen, any one: 16:9, 16/9, 1.7778, 2.39;\n"
          "                 the file says it, the pictures stay as they are (default: what\n"
          "                 the source says)\n"
          "  -hdr           make HDR10 of an SDR source, that looks as it does on an SDR\n"
          "                 television; in 10 bits at least; -crf 18 gives the HEVC they play\n"
          "  -sdr           make SDR of an HDR source, as saturated as what is made in SDR;\n"
          "                 with 2 more bits than the source, up to 16\n"
          "  -white NITS    how bright the SDR white is, 1 to 4000: with -hdr, more is\n"
          "                 brighter (default: 400); with -sdr, more is darker and presses\n"
          "                 highlights less (default: 203)\n"
          "  -boost STRENGTH\n"
          "                 more saturated colours: none (default), low, medium or high, or 0\n"
          "                 to 3; the narrower the primaries of the source, the more they\n"
          "                 are pushed; the pictures are written in BT.2020, with 2 more\n"
          "                 bits; -hdr and -sdr come after\n"
          "  -gamut NAME    says other primaries, and the pictures stay as they are: source\n"
          "                 (default), p3 or bt2020, more saturated; with -hdr it is written\n"
          "                 in the pictures (default: p3, as televisions stretch SDR); a\n"
          "                 source with wider primaries always keeps them\n"
          "  -window SECONDS\n"
          "                 length of the smooth change around pictures that go beyond\n"
          "                 black or white, 1 to 60 (default: by picture size, 10 up\n"
          "                 to 1080p, 8 in 4K, 6 in 8K); half of it is held in memory;\n"
          "                 for the colours of -sdr, 2 at most\n"
          "  -cadence VARIANT\n"
          "                 integer (23.976 becomes 24, 59.94 becomes 60) or decimal (24\n"
          "                 becomes 23.976, 60 becomes 59.94), to suit the screen; every\n"
          "                 picture is kept, and sound, subtitles and chapters move with them\n"
          "                 (default: as the source)\n"
          "  -fallback WHAT for a track that cannot be kept whole in this container: stop,\n"
          "                 original (not processed), mkv (the same, in that container if this\n"
          "                 one cannot hold it), force (the sound here anyway, it may be\n"
          "                 broken), lossless (only Atmos or DTS:X objects are lost) or\n"
          "                 lossy (at the highest rate); convert is for an encoder that only\n"
          "                 takes worse colours; default: ask, or stop in a script\n"
          "  -precision BITS\n"
          "                 size of the integers processing uses, 32 or 64 (default: 32)\n"
          "  -y             replace an existing output\n"
          "  --help, --version\n"
          "Audio, subtitles, chapters and metadata are copied.\n", out);
}

/* Options followed by a value, and where it goes */
static const struct ValueOption {
    const char *name;
    size_t field;
} value_options[] = {
    { "-i",      offsetof(VviOptions, input) },
    { "-o",      offsetof(VviOptions, output) },
    { "-f",      offsetof(VviOptions, container) },
    { "-c:v",    offsetof(VviOptions, video_codec) },
    { "-crf",    offsetof(VviOptions, crf) },
    { "-preset", offsetof(VviOptions, preset) },
    { "-c:a",    offsetof(VviOptions, audio_codec) },
    { "-cadence", offsetof(VviOptions, cadence) },
    { "-fallback", offsetof(VviOptions, fallback) },
    { "-gamut",  offsetof(VviOptions, gamut) },
    { "-boost", offsetof(VviOptions, boost) },
    { "-pix_fmt", offsetof(VviOptions, pixels) },
    { "-range",  offsetof(VviOptions, range) },
    { "-aspect", offsetof(VviOptions, aspect) },
};

/* Field the value of this option goes to, NULL when it is not one of them */
static const char **value_field(VviOptions *options, const char *name)
{
    for (size_t i = 0; i < sizeof(value_options) / sizeof(*value_options); i++)
        if (!strcmp(value_options[i].name, name))
            return (const char **)((char *)options + value_options[i].field);
    return NULL;
}

/* Options followed by a number: among a few, ended by 0, or from 1 to `most` */
static const struct NumberOption {
    const char *name;
    size_t field;
    int allowed[8];
    int most;
} number_options[] = {
    { "-depth",     offsetof(VviOptions, depth), { 8, 9, 10, 12, 14, 16 }, 0 },
    { "-precision", offsetof(VviOptions, bits),  { 32, 64 }, 0 },
    { "-window",    offsetof(VviOptions, window), { 0 }, 60 },
    { "-white",     offsetof(VviOptions, white), { 0 }, 4000 },
};

static const struct NumberOption *number_option(const char *name)
{
    for (size_t i = 0; i < sizeof(number_options) / sizeof(*number_options); i++)
        if (!strcmp(number_options[i].name, name))
            return &number_options[i];
    return NULL;
}

/* The number written in text if the option takes it, 0 otherwise */
static int number_in(const char *text, const struct NumberOption *option)
{
    char *end;
    long number = strtol(text, &end, 10);

    if (*end)
        return 0;
    if (number >= 1 && number <= option->most)
        return (int)number;
    for (const int *allowed = option->allowed; *allowed; allowed++)
        if (*allowed == number)
            return *allowed;
    return 0;
}

static int wrong(const char *what, const char *argument)
{
    fprintf(stderr, "vvi: %s%s\n", what, argument);
    usage(stderr);
    return EXIT_USAGE;
}

/* "dir/film.vob" -> "dir/film.vvi.mkv" */
static char *default_output(const char *input, const char *extension)
{
    const char *end = input + strlen(input);
    const char *dot = NULL;
    size_t length;
    char *name;

    for (const char *p = end; p > input && p[-1] != '/' && p[-1] != '\\'; p--)
        if (p[-1] == '.') {
            dot = p - 1;
            break;
        }
    if (dot)
        end = dot;
    length = (size_t)(end - input) + strlen(".vvi.") + strlen(extension) + 1;
    name = malloc(length);
    if (name)
        snprintf(name, length, "%.*s.vvi.%s", (int)(end - input), input, extension);
    return name;
}

/* Asks on the console; anything but one of the numbers is the first choice, to stop */
static int ask(void *context, const char *problem, const char *const *choices, int count)
{
    char line[32];
    int answer;

    (void)context;
    fprintf(stderr, "vvi: %s\n", problem);
    for (int i = 0; i < count; i++)
        fprintf(stderr, "  %d  %s\n", i + 1, choices[i]);
    fprintf(stderr, "Your choice [1]: ");
    if (!fgets(line, sizeof(line), stdin))
        return 0;
    answer = atoi(line);
    return answer >= 1 && answer <= count ? answer - 1 : 0;
}

static int run(int argc, char **argv)
{
    VviOptions options = { 0 };
    char *made = NULL;
    char extension[32] = "mkv";
    int ret;

    for (int i = 1; i < argc; i++) {
        const char *argument = argv[i];
        const char **value = value_field(&options, argument);
        const struct NumberOption *number = number_option(argument);

        if (!strcmp(argument, "--help")) {
            usage(stdout);
            return EXIT_DONE;
        }
        if (!strcmp(argument, "--version")) {
            printf("vvi %s (%s), FFmpeg %s\n",
                   vvi_version(), vvi_commit(), vvi_ffmpeg_version());
            return EXIT_DONE;
        }
        if (!strcmp(argument, "-y")) {
            options.overwrite = 1;
            continue;
        }
        if (!strcmp(argument, "-hdr") || !strcmp(argument, "-sdr")) {
            *(argument[1] == 'h' ? &options.hdr : &options.sdr) = 1;
            continue;
        }
        if (value || number) {
            if (++i == argc)
                return wrong("a value is missing after ", argument);
            if (value) {
                *value = argv[i];
            } else {
                int chosen = number_in(argv[i], number);

                if (!chosen)
                    return wrong("not a possible value: ", argv[i]);
                *(int *)((char *)&options + number->field) = chosen;
            }
        } else if (argument[0] == '-' && argument[1]) {
            return wrong("unknown option ", argument);
        } else if (!options.input) {
            options.input = argument;
        } else if (!options.output) {
            options.output = argument;
        } else {
            return wrong("one argument too many: ", argument);
        }
    }
    if (!options.input)
        return wrong("no input", "");
    if (options.audio_codec && !vvi_audio_codec_valid(options.audio_codec))
        return wrong("not copy, flac, alac, ac3 or aac: ", options.audio_codec);
    if (options.cadence && !vvi_cadence_valid(options.cadence))
        return wrong("neither integer nor decimal: ", options.cadence);
    if (options.fallback && !vvi_fallback_valid(options.fallback))
        return wrong("not stop, original, mkv, force, lossless, lossy or convert: ",
                     options.fallback);
    if (options.pixels && !vvi_pixels_valid(options.pixels))
        return wrong("not a pixel format that vvi writes, such as yuv420p or yuv422p10: ",
                     options.pixels);
    if (options.pixels && options.depth)
        return wrong("-pix_fmt already says the depth, it goes without -depth", "");
    if (options.range && !vvi_range_valid(options.range))
        return wrong("neither limited nor full: ", options.range);
    if (options.aspect && !vvi_aspect_valid(options.aspect))
        return wrong("not a shape such as 16:9 or 1.7778: ", options.aspect);
    if (options.gamut && !vvi_gamut_valid(options.gamut))
        return wrong("not source, p3 or bt2020: ", options.gamut);
    if (options.boost && !vvi_boost_valid(options.boost))
        return wrong("not none, low, medium or high, nor 0 to 3: ", options.boost);
    if (options.boost && vvi_boost_changes(options.boost) && options.gamut)
        return wrong("-boost and -gamut both choose the colours, one goes without the other", "");
    if (options.hdr && options.sdr)
        return wrong("-hdr and -sdr are the opposite of each other", "");
    if (!options.hdr && !options.sdr && options.white)
        return wrong("-white needs -hdr or -sdr", "");
    if (options.container &&
        vvi_container_extension(options.container, extension, sizeof(extension)) < 0)
        return wrong("no such format: ", options.container);
    if (!options.output) {
        options.output = made = default_output(options.input, extension);
        if (!made)
            return EXIT_FAILED;
    }
    if (!strcmp(options.output, "-"))
        options.output = "pipe:1";
    if (!strcmp(options.output, "pipe:1")) {
        if (output_is_console())
            return wrong("a video cannot be shown in the console, give it to a program: ",
                         "vvi film.mkv - | vlc -");
#ifdef _WIN32
        /* as text, each line feed would become two bytes */
        _setmode(1, _O_BINARY);
#endif
    }
    options.progress = isatty(2);
    if (isatty(0) && isatty(2))
        options.ask = ask;

    ret = vvi_transcode(&options);
    free(made);
    return ret < 0 ? EXIT_FAILED : EXIT_DONE;
}

#ifdef _WIN32
/* The command line in UTF-8, so that any file name can be opened */
int main(void)
{
    int argc = 0, ret = EXIT_FAILED;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    char **argv = wide ? calloc((size_t)argc + 1, sizeof(*argv)) : NULL;

    if (!argv)
        return ret;
    SetConsoleOutputCP(CP_UTF8);
    for (int i = 0; i < argc; i++) {
        int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        argv[i] = malloc((size_t)size);
        if (!argv[i])
            return ret;
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, argv[i], size, NULL, NULL);
    }
    ret = run(argc, argv);
    for (int i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
    LocalFree(wide);
    return ret;
}
#else
int main(int argc, char **argv)
{
    return run(argc, argv);
}
#endif
