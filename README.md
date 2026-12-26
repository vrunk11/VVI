# VVI

A video restoration and scaling tool built on the FFmpeg libraries.

Give it a video, get the result: sensible defaults out of the box, and every processing step
stays adjustable so it can fit into your own workflow.

**Status:** early development. It reads a video, re-encodes its picture and copies the rest;
no picture processing yet.

The output keeps what the source is: size, 8 to 16 bits, 4:2:0, 4:2:2, 4:4:4 or RGB,
colorimetry, HDR10 and HLG. The encoder is like the source when there is one, or better.
HDR10+ and Dolby Vision metadata is not written yet.

Processing works on 32-bit integers (64 with `-precision 64`): samples are shifted up on the way
in and rounded once, on the way out. The output has the depth of the source. When processing can go
beyond black or white, it gets the fewest more bits the encoder takes, and no level of the source
is lost. `-depth` chooses another depth for the output; with no more bits than the source, a few
levels next to black and white become one where processing goes beyond them.

What goes beyond black and white is brought back rather than clipped, by a curve that only bends
the ends of the range. It comes and goes evenly around the pictures that need it, and the others are
left alone. Whites and blacks each have their own. The change takes up to 5 seconds on each side up
to 1080p, 4 in 4K, 3 in 8K, and less when less is needed; `-window` sets both sides together, in
seconds. The pictures of one side are held in memory: about 1.6 GB in 1080p and 5 GB in 4K, at 25
pictures per second in 4:2:0.

```
vvi film.vob                 # writes film.vvi.mkv
vvi film.vob out.mkv -crf 16
```

## Build

```
./build.sh      # Linux, macOS
build.bat       # Windows
```

Details in [BUILD.md](BUILD.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

GPL-3.0-or-later, see [LICENSE](LICENSE).
