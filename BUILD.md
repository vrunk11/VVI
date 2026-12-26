# Building

Needs CMake 3.22+, a C compiler, pkg-config and the FFmpeg development libraries.

| Where | Command |
| --- | --- |
| Nix | `nix develop -c ./build.sh`, or `nix build .#` for the package |
| Linux, macOS | `./build.sh` |
| Windows | `build.bat` (project-local vcpkg; the first run builds FFmpeg) |

The program is in `build/bin/`.

`vcpkg-ports/x265` replaces the x265 of vcpkg, which is 8-bit only, by one with 8, 10 and 12
bits. An FFmpeg from elsewhere needs such an x265 too: the `encoder` test fails without it.
