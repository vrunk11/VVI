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
- A step does not clip. One that can make samples brighter than white sets `out->overflow` in
  `open`, and so does one that goes below black; the output then gets one more bit when it can, and
  [rolloff.h](../core/rolloff.h) brings back what is beyond. In 32 bits there is room for twice
  the value of white, and as far below black: a step that could go further stops there.
- The colorimetry follows on its own. A step that changes it, HDR to SDR for example, sets
  `out->color` in `open`. `vvi_picture_new()` makes a picture that keeps everything else.
- Each picture keeps its own timestamp and duration; a step that adds pictures dates them.
- A step that holds pictures back sends them in `finish`.
