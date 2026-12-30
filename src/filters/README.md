# Processing steps

One directory per idea. A step is a `VviStepType` ([chain.h](../../include/vvi/chain.h)): it
receives pictures, and sends on as many as it wants with `vvi_next()`.

To add one:

1. Write `src/filters/<idea>/<idea>.c` and its header, with the settings structure and
   `extern const VviStepType vvi_<idea>;`.
2. Add the file to `libvvi` in `CMakeLists.txt`.
3. Add its settings to `VviOptions`, its options to `src/cli/main.c`, and call
   `vvi_chain_add()` in `prepare()` (`src/core/transcode.c`).
4. Add a unit test in `tests/unit/`; `test_chain.c` has small steps to start from.

Rules:

- Everything a step remembers is in its state: nothing global, so two uses never mix.
- `open` announces in `out` what changes: size, pixel format, rate, field order. A picture of
  another size or pixel format than announced stops the program.
- Samples are 32 or 64-bit signed integers, one component per plane, whatever the source: see
  [picture.h](../../include/vvi/picture.h). A step handles both sizes, and every component layout
  and subsampling. It never needs to know the depth of the source.
- One more than the largest value of the source is `VVI_UNIT32` or `VVI_UNIT64`, and thresholds
  are fractions of it: limited-range black, 16 in 8 bits, is UNIT * 16 / 256. In 32 bits,
  products go through `int64_t`.
- A step does not clip. One that can make samples brighter than white sets `out->overflow` to
  `VVI_BEYOND` in `open`, or `VVI_NEAR` when it stays within what limited range can write, and so
  does one that goes below black; the output then gets one more bit when it can, or full range, and
  [rolloff.h](../core/rolloff.h) brings back what is beyond. In 32 bits there is room for twice
  the value of white, and as far below black: a step that could go further stops there.
- `open` also gets `target`, the format wanted in the end. For each thing that differs from it
  (`vvi_differences()`: layout, matrix, light, rate), a step converts if that is its job or if it
  can do it better on the way, and says so in `out`; else it passes the pictures on, and the next
  one may do it. What nobody did goes to our own converters, `VviConverter`, each with its
  conditions, then to the default conversion of the end of the chain, which is not a filter: it
  takes the pictures as they are written, after the depth is reduced
  ([chroma.h](../core/chroma.h), for the subsampling of chroma). FFmpeg does what is left.
- The colorimetry follows on its own. A step that changes it, HDR to SDR for example, sets
  `out->color` in `open`. `vvi_picture_new()` makes a picture that keeps everything else.
- A step that sends one picture for each one it receives has nothing to do about time. The others:
  - timestamps and durations are in `VVI_TIME_BASE`, exact for every usual rate, and any mix of
    rates may come in: never deduce a time from the rate;
  - `vvi_picture_part()` shares the time of a picture between several, `vvi_picture_extend()` makes
    one last for those it replaces;
  - announce the new rate in `out->frame_rate`, and set `out->variable_rate` when pictures no
    longer follow each other at it. This is what the file says, never what places the pictures;
  - each picture starts after the one before; the program stops and names a step that breaks this.
- Interlaced pictures come apart, field by field, as pictures of half the height, each kind with a
  state of its own; `in->field` tells which. The chain weaves them again. A step has nothing to do
  about it but to send as many pictures for one field as for the other. `open` can be called again
  on the way, when the source goes from interlaced to not: `settings` must still exist.
- A deinterlacer sets `woven` in its `VviStepType`: it gets the pictures whole, clears
  `AV_FRAME_FLAG_INTERLACED` on those it sends, and sets `out->field_order` to
  `AV_FIELD_PROGRESSIVE`. The steps after it get whole pictures.
- A step that holds pictures back sends them in `finish`.
