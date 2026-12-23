#!/usr/bin/env bash
# Build the BlocksRuntime library needed by cctools/ld64 when the host
# toolchain does not provide one (Linux).  LLVM ships the sources under
# compiler-rt/lib/BlocksRuntime but no CMake target for a host build here.
#
# Usage: build_blocks_runtime.sh <toolchain-dir> [clang] [clang++]
set -euo pipefail

TOOLCHAIN=${1:?usage: $0 <toolchain-dir> [cc] [c++]}
CC=${2:-clang}
CXX=${3:-clang++}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC="$ROOT/Developer/Default.xctoolchain/llvm/compiler-rt/lib/BlocksRuntime"
OUT="$TOOLCHAIN/usr/lib"
TMP=$(mktemp -d /tmp/darwin-blocks.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

cat > "$TMP/config.h" <<'EOF'
#define HAVE_SYNC_BOOL_COMPARE_AND_SWAP_INT 1
#define HAVE_SYNC_BOOL_COMPARE_AND_SWAP_LONG 1
EOF

mkdir -p "$OUT"
"$CC" -O2 -fPIC -I"$TMP" -I"$SRC" -c "$SRC/data.c" -o "$TMP/data.o"
"$CC" -O2 -fPIC -I"$TMP" -I"$SRC" -c "$SRC/runtime.c" -o "$TMP/runtime.o"
ar rcs "$OUT/libBlocksRuntime.a" "$TMP/data.o" "$TMP/runtime.o"
echo "built $OUT/libBlocksRuntime.a"
