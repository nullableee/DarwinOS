#!/usr/bin/env bash
# Host-side SDL2 window for the Metal software fallback.
# Opens a real desktop window (Wayland/X11) and presents rendered frames
# through mtl_command_buffer_present() -> mtl_set_present_handler().
#
# Interactive:  ./Frameworks/Metal/tests/host_window_sdl.sh
# Headless CI:  SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
#                 ./Frameworks/Metal/tests/host_window_sdl.sh --frames 3
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
METAL_DIR="$(cd "$HERE/.." && pwd)"
BUILD_DIR="$HERE/build"
BIN="$BUILD_DIR/test_window_sdl"

if command -v sdl2-config >/dev/null 2>&1; then
  SDL_CFLAGS="$(sdl2-config --cflags)"
  SDL_LIBS="$(sdl2-config --libs)"
elif pkg-config --exists sdl2 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl2)"
  SDL_LIBS="$(pkg-config --libs sdl2)"
else
  echo "SDL2 development files not found (install libsdl2-dev / sdl2)" >&2
  exit 1
fi

mkdir -p "$BUILD_DIR"

# shellcheck disable=SC2086
cc -std=gnu11 -w -DUSE_SDL2 $SDL_CFLAGS \
  -I"$METAL_DIR/include" -I"$METAL_DIR/src" \
  -o "$BIN" \
  "$HERE/test_window.c" \
  "$METAL_DIR/src/mtl_raster.c" \
  "$METAL_DIR/src/mtl_core.c" \
  "$METAL_DIR/src/mtl_command.c" \
  $SDL_LIBS -lm -ldl

exec "$BIN" "$@"
