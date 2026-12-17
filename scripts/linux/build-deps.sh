#!/usr/bin/env bash
# Builds the Linux dependency that distributions don't ship new enough:
#   SDL3          windows, input, audio, and the Vulkan loader through it
# into $AM_DEPS (default ~/amdeps/prefix). The game's CMake finds it there.
# The Vulkan headers, volk and glslang are submodules (external/), built with
# the game.
# System packages first (Ubuntu/Debian): see docs/linux.md.
set -euo pipefail
SDL_TAG=release-3.4.22
PREFIX="${AM_DEPS:-$HOME/amdeps/prefix}"
SRC="$(dirname "$PREFIX")/src"
JOBS="${JOBS:-$(nproc)}"
mkdir -p "$PREFIX" "$SRC"

fetch() {   # fetch <url> <tag> <dir>
    if [ -d "$SRC/$3/.git" ]; then git -C "$SRC/$3" fetch -q --depth 1 origin tag "$2" && git -C "$SRC/$3" checkout -q "$2"
    else git clone -q --depth 1 --branch "$2" --recurse-submodules --shallow-submodules "$1" "$SRC/$3"; fi
}

echo "== SDL3 $SDL_TAG"
fetch https://github.com/libsdl-org/SDL.git "$SDL_TAG" SDL
cmake -S "$SRC/SDL" -B "$SRC/SDL/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cmake --build "$SRC/SDL/build" -j "$JOBS"
cmake --install "$SRC/SDL/build"

echo "== done: $PREFIX"
