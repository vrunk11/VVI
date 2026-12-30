/*
 * rolloff.h - bringing back what processing pushed beyond black and white
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#ifndef VVI_ROLLOFF_H
#define VVI_ROLLOFF_H

/* What white and black give up, as fractions of the distance between them.
   Blacks get less: the eye sees at once a black that turns grey. */
#define VVI_WHITE_ROOM 0.06
#define VVI_BLACK_ROOM 0.02
/* The least slope, at the whole strength: 1/2 and a little more, so that no rounding brings
   two levels together */
#define VVI_LEAST_SLOPE 0.51
/* How far beyond an end a picture must go to need the whole curve, likewise:
   50 values out of 255 */
#define VVI_WHOLE_BEYOND (50.0 / 255)

/* How much of the curve a picture gets at each end, from 0, nothing, to 1.
   Chroma has the same on both sides of grey. */
enum { VVI_BLACKS, VVI_WHITES, VVI_CHROMA, VVI_ENDS };

typedef struct VviStrength {
    double of[VVI_ENDS];
} VviStrength;

/* The same curve for the whole picture. One end of it, seen as going up:

     up to `knee`      nothing changes
     up to `white`     the slope falls gently, from 1 to a little over 1/2 at the
                       whole strength, to less far below it
     up to `end`       it stays there; `end` is the last value the source can
                       have, beyond white in limited range
     further           what processing added, ever flatter: `end` is never
                       passed, however large the value

   With one more bit than the source, a slope over 1/2 leaves more than one code
   to each of its levels: none is lost. The knee is the same at every strength, and
   what a value loses is in proportion to it: a strength that changes evenly
   moves every value evenly. */
typedef struct VviRolloff {
    double knee, white, end;
    double bend;            /* of the first part of the curve */
    double slope;           /* of the second */
    double at_white, at_end;
} VviRolloff;

/* room: what white gives up at the whole strength, in the unit of the values.
   A strength of 0 clips at `end`. */
VviRolloff vvi_rolloff(double white, double end, double room, double strength);
double vvi_rolloff_apply(const VviRolloff *rolloff, double value);

#endif
