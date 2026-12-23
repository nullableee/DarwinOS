#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
out=${DARWINOS_VM_DIR:-"$repo/build/qemu"}
toolchain=${DARWINOS_TOOLCHAIN:-$(bmake -C "$repo" -V TOOLCHAIN)}
sdk=${DARWINOS_SDKROOT:-$(bmake -C "$repo" -V RAVYN_SDKROOT)}
ld64=${DARWINOS_LD64:-"$toolchain/usr/bin/ld64"}
cxx=$toolchain/usr/bin/clang++
xnu=$repo/Kernel/xnu
extensions=$repo/Kernel/Extensions
src=$extensions/ApplePS2Controller

mkdir -p -- "$out"
exec 9>"$out/.lock"
flock -n 9 || { printf 'VM directory is in use: %s\n' "$out" >&2; exit 1; }
stage=$(mktemp -d -- "$out/ps2.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
bundle=$stage/ApplePS2Controller.kext
mkdir -p -- "$bundle/Contents/MacOS" "$stage/include/IOKit"
ln -s -- "$extensions/IOHIDFamily/IOHIDFamily" "$stage/include/IOKit/hid"
cp -- "$src/Info.plist" "$bundle/Contents/Info.plist"

target=(-target x86_64-apple-macos10.15)
includes=(-I"$xnu/iokit" -I"$xnu/osfmk" -I"$xnu/bsd" -I"$xnu/libkern"
    -I"$xnu/EXPORT_HDRS/osfmk" -I"$extensions/IOGraphics/IOGraphicsFamily"
    -I"$extensions/IOHIDFamily/IOHIDSystem" -I"$stage/include"
    -I"$sdk/usr/local/include" -I"$sdk/usr/local/include/kernel")
objects=()
for unit in ApplePS2Controller ApplePS2KeyboardDevice ApplePS2MouseDevice ApplePS2Keyboard; do
    object=$stage/$unit.o
    "$cxx" "${target[@]}" --sysroot="$sdk" "${includes[@]}" \
        -fapple-kext -std=c++11 -DKERNEL -DKERNEL_PRIVATE -O0 \
        -fno-unwind-tables -fno-asynchronous-unwind-tables -Wno-implicit-int-conversion \
        -c "$src/$unit.cpp" -o "$object"
    objects+=("$object")
done

"$cxx" "${target[@]}" --ld-path="$ld64" -nostdlib \
    -Wl,-bundle,-undefined,dynamic_lookup,-kext,-segalign,0x1000 \
    -o "$bundle/Contents/MacOS/ApplePS2Controller" "${objects[@]}" \
    "$src/kmod_info.o" "$xnu/libkern/kmod/libkmod.a"

destination=$out/ApplePS2Controller.kext
mkdir -p -- "$destination/Contents/MacOS"
mv -- "$bundle/Contents/Info.plist" "$destination/Contents/Info.plist"
mv -- "$bundle/Contents/MacOS/ApplePS2Controller" "$destination/Contents/MacOS/ApplePS2Controller"
