/*
 * main.c - the vvi program
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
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
          "  -c:v NAME      video encoder (default: libx265)\n"
          "  -crf VALUE     quality, lower is better (default: 18 with libx264/libx265)\n"
          "  -preset NAME   encoder speed preset\n"
          "  -y             replace an existing output\n"
          "  --help, --version\n"
          "Audio, subtitles, chapters and metadata are copied.\n", out);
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
        const char **value = NULL;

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
        if (!strcmp(argument, "-i"))
            value = &options.input;
        else if (!strcmp(argument, "-o"))
            value = &options.output;
        else if (!strcmp(argument, "-c:v"))
            value = &options.video_codec;
        else if (!strcmp(argument, "-crf"))
            value = &options.crf;
        else if (!strcmp(argument, "-preset"))
            value = &options.preset;
        else if (argument[0] == '-' && argument[1])
            return wrong("unknown option ", argument);

        if (value) {
            if (++i == argc)
                return wrong("a value is missing after ", argument);
            *value = argv[i];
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
