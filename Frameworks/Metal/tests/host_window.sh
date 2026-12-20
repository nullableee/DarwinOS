#!/usr/bin/env bash
# Host-side window render through the Metal software fallback.
# No VM, no XNU, no WindowServer, no Mach IPC.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
METAL_DIR="$(cd "$HERE/.." && pwd)"
BUILD_DIR="$HERE/build"
OUT="$BUILD_DIR/window.ppm"

mkdir -p "$BUILD_DIR"

cc -std=gnu11 -w \
  -I"$METAL_DIR/include" -I"$METAL_DIR/src" \
  -o "$BUILD_DIR/test_window" \
  "$HERE/test_window.c" \
  "$METAL_DIR/src/mtl_raster.c" \
  "$METAL_DIR/src/mtl_core.c" \
  "$METAL_DIR/src/mtl_command.c" \
  -lm -ldl

"$BUILD_DIR/test_window" "$OUT"

test -s "$OUT"
echo "OK: window fallback render passed"
echo "  image: $OUT"
