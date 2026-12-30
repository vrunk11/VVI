/*
 * fallback.c - what to do with a track that cannot be kept whole
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include <stdio.h>
#include <string.h>

#include "fallback.h"

static const char *const names[] = {
    [VVI_STOP] = "stop",
    [VVI_ORIGINAL] = "original",
    [VVI_LOSSLESS] = "lossless",
    [VVI_LOSSY] = "lossy",
    [VVI_MKV] = "mkv",
    [VVI_FORCE] = "force",
    [VVI_CONVERT] = "convert",
};

#define COUNT ((int)(sizeof(names) / sizeof(*names)))

static int find(const char *name)
{
    for (int i = 0; i < COUNT; i++)
        if (!strcmp(names[i], name))
            return i;
    return -1;
}

int vvi_fallback_valid(const char *name)
{
    return find(name) >= 0;
}

static int possible(const VviProblem *problem, VviFallback answer)
{
    switch (answer) {
    case VVI_ORIGINAL:
        return problem->original;
    case VVI_FORCE:
        return problem->force;
    case VVI_LOSSLESS:
        return problem->lossless != NULL;
    case VVI_LOSSY:
        return problem->lossy != NULL;
    case VVI_MKV:
        return strcmp(problem->container, "matroska") != 0;
    case VVI_CONVERT:
        return 0;
    default:
        return 1;
    }
}

static void describe(char *text, size_t size, const VviProblem *problem, VviFallback answer)
{
    switch (answer) {
    case VVI_ORIGINAL:
        snprintf(text, size, "keep the original, not processed");
        break;
    case VVI_LOSSLESS:
        snprintf(text, size, "encode it in %s: the same channels, without the objects",
                 problem->lossless);
        break;
    case VVI_LOSSY:
        snprintf(text, size, "encode it in %s at the highest rate, with some loss",
                 problem->lossy);
        break;
    case VVI_MKV:
        snprintf(text, size, "keep the original, not processed, and switch to mkv");
        break;
    case VVI_FORCE:
        snprintf(text, size, "keep the unprocessed audio in %s (may be broken)",
                 problem->container);
        break;
    default:
        snprintf(text, size, "stop");
    }
}

/* First question: what to do with the track. Keeping the original is always one of the
   choices, another container may be able to hold it. */
static VviFallback ask_track(const VviOptions *options, const VviProblem *problem)
{
    char text[COUNT][160];
    const char *choices[COUNT];
    VviFallback meaning[COUNT];
    char question[240];
    int count = 0, answer;

    snprintf(question, sizeof(question), "%s cannot be kept whole in %s%s", problem->track,
             problem->container, problem->objects ?
             "; encoding loses its objects (Atmos, DTS:X)" : "");

    for (int i = VVI_STOP; i < VVI_MKV; i++)
        if (possible(problem, (VviFallback)i) ||
            (i == VVI_ORIGINAL && possible(problem, VVI_MKV))) {
            describe(text[count], sizeof(*text), problem, (VviFallback)i);
            choices[count] = text[count];
            meaning[count++] = (VviFallback)i;
        }
    answer = options->ask(options->ask_context, question, choices, count);
    return answer > 0 && answer < count ? meaning[answer] : VVI_STOP;
}

/* Second question: whether to change the container for the original to fit */
static VviFallback ask_container(const VviOptions *options, const VviProblem *problem)
{
    static const char *const choices[] = { "stop", "switch to mkv, which can" };
    char question[160];

    snprintf(question, sizeof(question), "%s cannot hold %s", problem->container,
             problem->track);
    return options->ask(options->ask_context, question, choices, 2) == 1 ? VVI_MKV : VVI_STOP;
}

VviFallback vvi_fallback(const VviOptions *options, const VviProblem *problem)
{
    char text[160];

    if (options->fallback) {
        const VviFallback wanted = (VviFallback)find(options->fallback);

        if (possible(problem, wanted)) {
            describe(text, sizeof(text), problem, wanted);
            fprintf(stderr, "vvi: %s cannot be kept whole in %s: %s\n", problem->track,
                    problem->container, text);
            return wanted;
        }
    } else if (options->ask) {
        VviFallback answer = VVI_ORIGINAL;

        /* without anything else to do with it, only the container is left to choose */
        if (problem->original || problem->force || problem->lossless || problem->lossy)
            answer = ask_track(options, problem);
        if (answer == VVI_ORIGINAL && !problem->original)
            answer = possible(problem, VVI_MKV) ? ask_container(options, problem) : VVI_STOP;
        return answer;
    }
    fprintf(stderr, "vvi: %s cannot be kept whole in %s\n", problem->track, problem->container);
    for (int i = VVI_STOP + 1; i < COUNT; i++)
        if (possible(problem, (VviFallback)i)) {
            describe(text, sizeof(text), problem, (VviFallback)i);
            fprintf(stderr, "vvi: -fallback %s would %s\n", names[i], text);
        }
    return VVI_STOP;
}

/* Is this the answer to a problem that has only one, besides stopping? */
static int accepts(const VviOptions *options, const char *problem, VviFallback only,
                   const char *text)
{
    const char *const choices[] = { "stop", text };

    if (options->fallback && find(options->fallback) == (int)only) {
        fprintf(stderr, "vvi: %s: %s\n", problem, text);
        return 1;
    }
    if (!options->fallback && options->ask)
        return options->ask(options->ask_context, problem, choices, 2) == 1;
    fprintf(stderr, "vvi: %s\nvvi: -fallback %s would %s\n", problem, names[only], text);
    return 0;
}

int vvi_accepts_conversion(const VviOptions *options, const char *problem)
{
    return accepts(options, problem, VVI_CONVERT, "convert, with some loss");
}

int vvi_accepts_mkv(const VviOptions *options, const char *problem)
{
    return accepts(options, problem, VVI_MKV, "switch to mkv, which can");
}
