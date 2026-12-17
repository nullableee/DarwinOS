#!/usr/bin/env bash
# Host-side smoke test for the Metal software rasterizer.
# No VM, no XNU, no WindowServer, no SDK: just cc + libm + libdl.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
METAL_DIR="$(cd "$HERE/.." && pwd)"
BUILD_DIR="$HERE/build"
FRAMES_DIR="$BUILD_DIR/frames"

mkdir -p "$FRAMES_DIR"

cc -std=gnu11 -w \
  -I"$METAL_DIR/include" -I"$METAL_DIR/src" \
  -o "$BUILD_DIR/test_render" \
  "$HERE/test_render.c" \
  "$METAL_DIR/src/mtl_raster.c" \
  "$METAL_DIR/src/mtl_core.c" \
  "$METAL_DIR/src/mtl_command.c" \
  -lm -ldl

"$BUILD_DIR/test_render" "$FRAMES_DIR" > "$BUILD_DIR/run.log" 2>&1

test -s "$FRAMES_DIR/frame0.ppm"
test -s "$FRAMES_DIR/frame1.ppm"
grep -q 'wrote .*frame0\.ppm' "$BUILD_DIR/run.log"
grep -q 'wrote .*frame1\.ppm' "$BUILD_DIR/run.log"

echo "OK: Metal host smoke passed"
echo "  binary: $BUILD_DIR/test_render"
echo "  frames: $FRAMES_DIR/frame{0,1}.ppm"
echo "  log:    $BUILD_DIR/run.log"
