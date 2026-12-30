# VVI

A video restoration and scaling tool built on the FFmpeg libraries.

Give it a video, get the result: sensible defaults out of the box, and every processing step
stays adjustable so it can fit into your own workflow.

**Status:** early development. It reads a video, re-encodes its picture and copies the rest.
The only processing so far makes HDR10 of SDR, and SDR of HDR.

The output keeps what the source is: size, 8 to 16 bits, 4:2:0, 4:2:2, 4:4:4 or RGB,
range, HDR10 and HLG. The encoder is like the source when there is one, or better.
When none keeps the layout of the colours, the closest better one is used: 4:1:1 and 4:2:0 become
4:2:2. An encoder chosen with `-c:v` keeps its place in the same way. When it only has something
worse, 4:2:0 for 4:2:2 for example, vvi asks whether to convert or stop; `-fallback convert`
accepts beforehand. When no step of vvi converts, the end of the chain does: the subsampling of
chroma by a Kaiser-windowed sinc, across and down, and the rest by FFmpeg.
HDR10+ and Dolby Vision metadata is not written yet.

`-hdr` makes HDR10 of an SDR source, that looks as it does on an SDR television. Televisions stretch
the colours of SDR to those they have, but show HDR as it is written, which looks dull: the stretch
is written in the file. `-gamut` says how far: `source` is faithful, `p3` is the default, `bt2020`
is the most. `-white` is the brightness of white, in nits: 400 by default. Highlights are not
raised above it. The output has 10 bits at least. Televisions play it in HEVC: `-crf 18` gives
that. A source already in HDR is refused.

`-sdr` does the opposite, for PQ and HLG sources: SDR in the range and the primaries of the source,
most often BT.2020, said to be P3 when that is wider. A file that cannot say them says nothing.
Where colours are more saturated than these can hold, the most saturated ones are pressed, just
enough for all to fit: as with overshoots, the same way for the whole picture, and it comes and goes
slowly, over 2 seconds at most (`-window` makes it shorter). Other pictures keep all their
saturation. `-white` is the light of the source that the SDR white stands for, 203 nits by default:
highlights are pressed under it. More keeps more of them, and is darker. The output has 2 more bits
than the source, up to 16. Many televisions cannot read HEVC in 12 bits: `-depth 10` is for them.
Dynamic metadata (HDR10+, Dolby Vision) is not used.

Without either, HDR stays HDR and SDR stays SDR.

SDR is written for BT.709 screens, which show dull colours. vvi says in the output that they are P3,
as most recent screens have: the numbers of the pictures stay the same, players show them more
saturated. A video that is copied stays a copy, only what it says of itself changes. `-gamut bt2020`
goes further, and turns skin to red; `-use-primary` keeps the look of the primaries of the source,
as `-gamut source` does; `-use-primary -gamut p3` or `bt2020` converts the pictures to these
primaries, with 2 more bits, and they look the same. A source whose primaries are wider keeps them,
in HDR as in SDR. Dolby Vision is left alone, and HDR that does not say its primaries. What SDR
does not say, as most DVD, is written too: BT.601 or BT.709, by the size of its pictures. A few
files cannot say any of this, FFV1 in AVI for example, and keep the colours of the source. Players
that ignore what the file says show no difference.

Interlaced pictures stay interlaced, with their two fields woven together. A source is interlaced
as soon as its container or its video says so. Everything that processes it gets the fields apart,
as two pictures of half the height, until something deinterlaces it. MPEG-2 pictures that say that
both fields were taken at once (2:2) are processed whole. When neither the encoder nor the
container can say that the output is interlaced, vvi asks whether to switch to mkv, which can;
`-fallback mkv` accepts beforehand.

Processing works on 32-bit integers (64 with `-precision 64`): samples are shifted up on the way
in and rounded once, on the way out. The output has the depth of the source. When processing can go
beyond black or white, it gets the fewest more bits the encoder takes, and no level of the source
is lost. `-depth` chooses another depth for the output; with no more bits than the source, a few
levels next to black and white become one where processing goes beyond them.

A source in limited range (16 to 235 in 8 bits) may use the room left beyond black and white, which
players clip. When more than 1 % of a picture does, vvi starts again and brings it back: the output
is then in full range, or gets more bits when the file has no way to say so. A video that is copied
is not looked at.

`-range limited` or `-range full` chooses the range of the output: whatever the source has, and
wherever processing went, the pictures are brought to it, black to black and white to white. From
full to limited the output gets one more bit, as limited range has fewer levels. When the file
cannot say full range, vvi asks whether to switch to mkv if that can.

What goes beyond black and white is brought back rather than clipped, by a curve that only bends
the ends of the range. It comes and goes evenly around the pictures that need it, and the others are
left alone. Whites and blacks each have their own. The change takes up to 5 seconds on each side up
to 1080p, 4 in 4K, 3 in 8K, and less when less is needed; `-window` sets both sides together, in
seconds. The pictures of one side are held in memory: about 1.6 GB in 1080p and 5 GB in 4K, at 25
pictures per second in 4:2:0.

```
vvi film.vob                 # writes film.vvi.mkv
vvi film.vob out.mkv -crf 16
vvi film.vob -f mp4          # writes film.vvi.mp4
vvi film.vob -hdr -white 300 # HDR10, a little darker than usual
vvi film.mkv -sdr            # SDR in 12 bits of an HDR10 film
vvi film.vob -cadence decimal # 24 pictures per second become 23.976
```

Rates may vary on the way: every picture keeps its own time. Usual rates come in two variants,
whole (24, 60, 120) and decimal (23.976, 59.94, 119.88), and a screen shows without a
jump those of its own. `-cadence integer` or `-cadence decimal` moves the film to the one you want:
no picture is added or removed, and sound, subtitles and chapters move with them.

What nothing changes is kept: the tracks of the source are copied, and `-cadence` only moves their
times. A track that the container cannot take, or cannot move, is encoded without loss: in its own
codec if that is lossless, else in FFV1 or FLAC, else in another lossless one that fits. A codec
that you ask for and the container cannot hold is replaced in the same way, with a warning. Only
when nothing keeps the whole track, Atmos and DTS:X objects included, vvi asks what to do with it:
stop, keep the original, not processed, keep the unprocessed audio in your container where players
may not read it, encode what can be kept, or encode at the highest rate. If the container cannot
hold the original that you keep, it then asks whether to switch to mkv, which can.
`-fallback` gives the answer beforehand; without it, vvi stops when it runs in a script. A combination
that none of this foresees ends with an error, and no file.
Pictures that are processed, or get another `-depth`, are encoded without loss too, in the first of
these that has the depth: 14 bits are never cut to the 12 of HEVC without asking. The files are
large: `-crf`, `-preset` or `-c:v` ask for an ordinary encoding, and `-c:a` for one of the sound.

Compressed sound that was moved has one millisecond per second to make up for: VLC and ffplay do it,
Firefox clicks or drifts, and `-c:a flac` is for it and for any other player that stumbles.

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
