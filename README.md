# VVI

A video restoration and scaling tool built on the FFmpeg libraries.

Give it a video, get the result: sensible defaults out of the box, and every processing step
stays adjustable so it can fit into your own workflow.

**Status:** early development. It reads a video, re-encodes its picture (x265 by default) and
copies the rest; no picture processing yet.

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
