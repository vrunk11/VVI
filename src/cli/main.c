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
#include <io.h>
#define isatty _isatty
#else
#include <unistd.h>
#endif

#include "vvi/transcode.h"
#include "vvi/version.h"

enum { EXIT_DONE = 0, EXIT_FAILED = 1, EXIT_USAGE = 2 };

static void usage(FILE *out)
{
    fputs("usage: vvi [options] input [output]\n"
          "  -i FILE        input\n"
          "  -o FILE        output (default: the input's name with .vvi.mkv)\n"
          "  -c:v NAME      video encoder (default: like the source, or better)\n"
          "  -crf VALUE     quality, lower is better (default: 18 with libx264/libx265)\n"
          "  -preset NAME   encoder speed preset\n"
          "  -depth BITS    bits per sample of the output, 8 to 16 (default: like the source,\n"
          "                 with the fewest more that keep what processing\n"
          "                 puts beyond black and white)\n"
          "  -window SECONDS\n"
          "                 length of the smooth change around pictures that go beyond\n"
          "                 black or white, 1 to 60 (default: by picture size, 10 up\n"
          "                 to 1080p, 8 in 4K, 6 in 8K); half of it is held in memory\n"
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
    { "-c:v",    offsetof(VviOptions, video_codec) },
    { "-crf",    offsetof(VviOptions, crf) },
    { "-preset", offsetof(VviOptions, preset) },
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
static char *default_output(const char *input)
{
    const char *end = input + strlen(input);
    const char *dot = NULL;
    char *name;

    for (const char *p = end; p > input && p[-1] != '/' && p[-1] != '\\'; p--)
        if (p[-1] == '.') {
            dot = p - 1;
            break;
        }
    if (dot)
        end = dot;
    name = malloc((size_t)(end - input) + sizeof(".vvi.mkv"));
    if (name) {
        memcpy(name, input, (size_t)(end - input));
        strcpy(name + (end - input), ".vvi.mkv");
    }
    return name;
}

static int run(int argc, char **argv)
{
    VviOptions options = { 0 };
    char *made = NULL;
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
    if (!options.output) {
        options.output = made = default_output(options.input);
        if (!made)
            return EXIT_FAILED;
    }
    options.progress = isatty(2);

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
