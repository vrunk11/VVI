# Building

Needs CMake 3.22+, a C compiler, pkg-config and the FFmpeg development libraries.

| Where | Command |
| --- | --- |
| Nix | `nix develop -c ./build.sh`, or `nix build .#` for the package |
| Linux, macOS | `./build.sh` |
| Windows | `build.bat` (project-local vcpkg; the first run builds FFmpeg) |

The program is in `build/bin/`.
