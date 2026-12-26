#!/usr/bin/env bash
#
# build.sh - configure and build into ./build
#
# Usage: ./build.sh [Release|Debug|RelWithDebInfo] [extra cmake arguments...]
#
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 vrunk11

set -euo pipefail
cd "$(dirname "$0")"

build_type=Release
case "${1:-}" in
    Release|Debug|RelWithDebInfo|MinSizeRel)
        build_type="$1"
        shift
        ;;
esac

generator=()
if command -v ninja > /dev/null 2>&1; then
    generator=(-G Ninja)
fi

commit="$(git rev-parse --short HEAD 2> /dev/null || echo unknown)"

cmake -S . -B build ${generator[@]+"${generator[@]}"} \
    -DCMAKE_BUILD_TYPE="$build_type" -DVVI_COMMIT="$commit" "$@"
cmake --build build --parallel
echo "Build complete: the program is in build/bin"
