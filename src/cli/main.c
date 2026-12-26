/*
 * main.c - the vvi program
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include "vvi/version.h"

enum { EXIT_DONE = 0, EXIT_USAGE = 2 };

static void usage(FILE *out)
{
    fputs("usage: vvi [--help | --version]\n"
          "Video processing is not implemented yet.\n", out);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        usage(stdout);
        return EXIT_DONE;
    }
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        printf("vvi %s (%s), FFmpeg %s\n", vvi_version(), vvi_commit(), vvi_ffmpeg_version());
        return EXIT_DONE;
    }
    usage(stderr);
    return EXIT_USAGE;
}
