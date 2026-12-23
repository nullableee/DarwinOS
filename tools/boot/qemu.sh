#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
out=${DARWINOS_VM_DIR:-"$repo/build/qemu"}
loader_commit=8295cd89c184785896d007d0554b398d22d8e32f
plktool=${PLKTOOL:-plktool}
mkfs_hfs=${MKFS_HFSPLUS:-mkfs.hfsplus}
if [[ ${DARWINOS_VIRGL_TEST:-0} == 1 || ${DARWINOS_VIRGL_SKYLIGHT:-0} == 1 ]]; then
    display=${QEMU_DISPLAY:-egl-headless}
else
    display=${QEMU_DISPLAY:-none}
fi
resolution=${DARWINOS_RESOLUTION:-1280x800}

case ${1:-} in
    prepare) ;;
    run) ;;
    run-target) [[ $# == 2 ]] || { printf 'Usage: %s run-target IMAGE\n' "$0" >&2; exit 2; } ;;
    stop) ;;
    *) printf 'Usage: %s prepare | run | run-target IMAGE | stop\n' "$0" >&2; exit 2 ;;
esac

if [[ $1 == stop ]]; then
    exec python3 - "$out/monitor.sock" <<'PY'
import socket
import sys

try:
    with socket.socket(socket.AF_UNIX) as monitor:
        monitor.connect(sys.argv[1])
        monitor.sendall(b"quit\n")
except OSError as error:
    sys.exit(f"Cannot stop the VM through {sys.argv[1]}: {error.strerror}")
PY
fi

if [[ $1 != prepare && ${DARWINOS_VIRGL_DIRECT:-0} == 1 &&
      ( ${DARWINOS_VIRGL_SKYLIGHT:-0} != 1 || ${DARWINOS_VIRGL_TEST:-0} == 1 ) ]]; then
    printf 'DARWINOS_VIRGL_DIRECT=1 requires DARWINOS_VIRGL_SKYLIGHT=1 and no synthetic VirGL test.\n' >&2
    exit 2
fi

direct_test_fail_after=${DARWINOS_VIRGL_DIRECT_TEST_FAIL_AFTER:-}
if [[ $1 != prepare && -n $direct_test_fail_after ]]; then
    if [[ ${DARWINOS_VIRGL_DIRECT:-0} != 1 || ${DARWINOS_VIRGL_SKYLIGHT:-0} != 1 ]]; then
        printf 'DARWINOS_VIRGL_DIRECT_TEST_FAIL_AFTER requires DARWINOS_VIRGL_SKYLIGHT=1 and DARWINOS_VIRGL_DIRECT=1.\n' >&2
        exit 2
    fi
    if [[ ! $direct_test_fail_after =~ ^0*([1-9][0-9]{0,5}|1000000)$ ]]; then
        printf 'DARWINOS_VIRGL_DIRECT_TEST_FAIL_AFTER must be a decimal integer from 1 to 1000000.\n' >&2
        exit 2
    fi
    direct_test_fail_after=${BASH_REMATCH[1]}  # No octal-looking prefix in guest boot args.
fi

mkdir -p -- "$out"
out=$(cd -- "$out" && pwd)
esp=$out/esp/EFI/BOOT
exec 9>"$out/.lock"
flock -n 9 || { printf 'VM directory is in use: %s\n' "$out" >&2; exit 1; }

if [[ $1 == prepare ]]; then
    : "${GNU_EFI_DIR:?Set GNU_EFI_DIR to the prefix containing GNU-EFI include/ and lib/}"

    loader=${XNU_LOADER_SRC:-"$out/xnu-loader"}
    if [[ ! -d $loader ]]; then
        git clone https://github.com/PureDarwin/xnu-loader.git "$loader"
    fi
    work=$(mktemp -d -- "$out/staging.XXXXXX")
    trap 'rm -rf -- "$work"' EXIT
    mkdir "$work/loader"
    git -C "$loader" archive "$loader_commit" | tar -xf - -C "$work/loader"
    patch -d "$work/loader" -p1 < "$repo/tools/boot/xnu-loader.patch"
    cmake -S "$work/loader" -B "$work/loader-build" -DGNU_EFI_DIR="$GNU_EFI_DIR"
    cmake --build "$work/loader-build" --parallel

    kernel=$repo/Kernel/xnu/sym
    extensions=$repo/Kernel/Extensions
    # This is the boot set used by Kernel/Extensions/Makefile.
    kexts=(IOACPIFamily/IOACPIFamily AppleAPIC/AppleAPIC
        ApplePS2Controller/ApplePS2Controller IOPCIFamily/IOPCIFamily
        AppleI386PCI/AppleI386PCI corecrypto/corecrypto pthread/pthread
        RavynAHCIPort/RavynAHCIPort IOATAFamily/IOATAFamily
        IOStorageFamily/IOStorageFamily AppleFileSystemDriver/AppleFileSystemDriver
        hfs/hfs_encodings/hfs_encodings hfs/hfs IOGraphics/IOGOPFramebuffer
        IOHIDFamily/IOHIDFamily)
    for i in "${!kexts[@]}"; do
        kexts[i]=$extensions/${kexts[i]}.kext
        if [[ ${kexts[i]} == "$extensions/ApplePS2Controller/ApplePS2Controller.kext" &&
              -d $out/ApplePS2Controller.kext ]]; then
            kexts[i]=$out/ApplePS2Controller.kext
        fi
        test -d "${kexts[i]}"
    done

    kernel_image=${DARWINOS_KERNEL:-"$kernel/kernel"}
    if [[ ${DARWINOS_RECOVERY:-0} == 1 ]]; then
        python3 "$repo/tools/boot/build_recovery.py" "$kernel_image" "$work/kernel-with-recovery"
        kernel_image=$work/kernel-with-recovery
    fi

    if "$plktool" "$work/kernelcache" "$kernel_image" "$kernel/System.kext" \
        "$kernel/System.kext/PlugIns/"*.kext "${kexts[@]}" >"$out/prelink.log" 2>&1; then
        :
    else
        # The released Linux plktool can return 1 after writing a complete cache.
        status=$?
        if [[ $status != 1 || ! -s $work/kernelcache ]]; then
            printf 'plktool failed. See %s/prelink.log\n' "$out" >&2
            exit "$status"
        fi
    fi
    python3 - "$work/kernelcache" "$work/kernel" <<'PY'
from pathlib import Path
from struct import unpack_from
import sys

cache = Path(sys.argv[1]).read_bytes()
if cache.startswith(b"compnull") and len(cache) >= 384:
    uncompressed, stored = unpack_from(">II", cache, 12)
    cache = cache[384:]
    if uncompressed != stored or len(cache) != stored:
        sys.exit("plktool produced a truncated kernelcache")
if not cache.startswith(b"\xcf\xfa\xed\xfe"):
    sys.exit("plktool did not produce an x86-64 Mach-O kernelcache")
Path(sys.argv[2]).write_bytes(cache)
PY

    if [[ ! -e $out/root.img ]]; then
        truncate -s 256M "$work/root.hfs"
        "$mkfs_hfs" -v DarwinOS "$work/root.hfs"
        truncate -s 260M "$work/root.img"
        sfdisk --no-reread --no-tell-kernel "$work/root.img" <<'GPT'
label: gpt
start=2048, size=524288, type=48465300-0000-11AA-AA11-00306543ECAC
GPT
        dd if="$work/root.hfs" of="$work/root.img" bs=1M seek=1 conv=notrunc,sparse status=none
        mv -- "$work/root.img" "$out/root.img"
    fi
    mkdir -p -- "$esp"
    mv -- "$work/kernel" "$esp/kernel"
    mv -- "$work/loader-build/xnu-loader.efi" "$esp/BOOTX64.EFI"
    exit 0
fi

boot_media=()
if [[ $1 == run-target ]]; then
    # Guest arguments, including virgl_direct=1, come from make_test_disk.sh.
    root_image=$2
    if [[ ! -f $root_image ]]; then
        printf 'Expected a raw target image: %s\n' "$root_image" >&2
        exit 1
    fi
    root_boot_index=1
else
    root_image=$out/root.img
    for path in "$esp/BOOTX64.EFI" "$esp/kernel" "$root_image"; do
        if [[ ! -s $path ]]; then
            printf 'Missing %s. Run prepare first.\n' "$path" >&2
            exit 1
        fi
    done
    uuid=$(sfdisk --part-uuid "$root_image" 1)
    guest_init=${DARWINOS_INIT:-/System/Library/CoreServices/WindowServer.app/Contents/MacOS/WindowServer}
    scanout_arg=
    if [[ ${DARWINOS_VIRGL_TEST:-0} == 1 ]]; then
        scanout_arg=' virgl_test=1'
    elif [[ ${DARWINOS_VIRGL_SKYLIGHT:-0} == 1 ]]; then
        scanout_arg=' virgl_skylight=1'
        if [[ ${DARWINOS_VIRGL_DIRECT:-0} == 1 ]]; then scanout_arg+=' virgl_direct=1'; fi
        if [[ -n $direct_test_fail_after ]]; then
            scanout_arg+=" virgl_direct_test_fail_after=$direct_test_fail_after"
        fi
        if [[ ${DARWINOS_VIRGL_READBACK:-0} == 1 ]]; then scanout_arg+=' virgl_readback=1'; fi
    elif [[ ${DARWINOS_VIRTIO_SKYLIGHT:-0} == 1 ]]; then
        scanout_arg=' virtio_skylight=1'
    elif [[ ${DARWINOS_VIRTIO_SCANOUT:-0} == 1 ]]; then
        scanout_arg=' virtio_scanout=1'
    fi
    printf '%s\n' "-v serial=3 debug=0x8 keepsyms=1 ps2_poll=1 boot-uuid=$uuid mtlinit=$guest_init$scanout_arg" \
        > "$esp/boot-args.txt"
    boot_media=(-drive "if=none,id=esp,format=raw,readonly=on,file=fat:$out/esp"
        -device qemu-xhci -device usb-storage,drive=esp,bootindex=1)
    root_boot_index=2
fi

if [[ -f /usr/share/edk2/x64/OVMF_CODE.4m.fd ]]; then
    default_code=/usr/share/edk2/x64/OVMF_CODE.4m.fd
    default_vars=/usr/share/edk2/x64/OVMF_VARS.4m.fd
else
    default_code=/usr/share/OVMF/OVMF_CODE_4M.fd
    default_vars=/usr/share/OVMF/OVMF_VARS_4M.fd
fi
ovmf_code=${OVMF_CODE:-$default_code}
ovmf_vars=${OVMF_VARS:-$default_vars}
if [[ ! -f $ovmf_code || ! -f $ovmf_vars ]]; then
    printf 'Set OVMF_CODE and OVMF_VARS to the matching OVMF firmware files.\n' >&2
    exit 1
fi
if [[ ! -f $out/OVMF_VARS.fd ]]; then
    cp -- "$ovmf_vars" "$out/OVMF_VARS.fd"
fi

if [[ $display != none && -z ${QEMU_MODULE_DIR:-} ]]; then
    local_ui=$repo/build/qemu-ui/root/usr/lib
    if [[ -f $local_ui/qemu/ui-${display%%,*}.so ]]; then
        export QEMU_MODULE_DIR=$local_ui/qemu
        export LD_LIBRARY_PATH=$local_ui${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    fi
fi
if [[ ${display%%,*} == gtk ]]; then
    # GTK cannot recenter a grabbed relative pointer on native Wayland.
    if [[ -n ${WAYLAND_DISPLAY:-} && -n ${DISPLAY:-} && -z ${GDK_BACKEND:-} ]]; then
        export GDK_BACKEND=x11
    fi
    if [[ $display == gtk ]]; then
        display=gtk,grab-on-hover=off,zoom-to-fit=on
    fi
fi
monitor=${QEMU_MONITOR:-"unix:$out/monitor.sock,server=on,wait=off"}

printf 'Serial log: %s/serial.log\n' "$out"
data_disk=()
if [[ -n ${DARWINOS_DATA_DISK:-} ]]; then
    if [[ ! -f $DARWINOS_DATA_DISK ]]; then
        printf 'Expected a raw disk image: %s\n' "$DARWINOS_DATA_DISK" >&2
        exit 1
    fi
    data_disk=(-drive "if=none,id=data,format=raw,file=$DARWINOS_DATA_DISK"
        -device ide-hd,drive=data,bus=ide.1)
fi
if [[ ! $resolution =~ ^([1-9][0-9]*)x([1-9][0-9]*)$ ]]; then
    printf 'Expected DARWINOS_RESOLUTION in WIDTHxHEIGHT format.\n' >&2
    exit 2
fi
vga="VGA,xres=${BASH_REMATCH[1]},yres=${BASH_REMATCH[2]}"
gpu_probe=()
if [[ ${DARWINOS_VIRGL_TEST:-0} == 1 || ${DARWINOS_VIRGL_SKYLIGHT:-0} == 1 ]]; then
    gpu_probe=(-device virtio-gpu-gl-pci,id=darwinos-virtio-gpu)
elif [[ ${DARWINOS_VIRTIO_GPU:-0} == 1 || ${DARWINOS_VIRTIO_SCANOUT:-0} == 1 || ${DARWINOS_VIRTIO_SKYLIGHT:-0} == 1 ]]; then
    gpu_probe=(-device virtio-gpu-pci,id=darwinos-virtio-gpu)
fi
# Opt in at launch (run or run-target), independently of the scanout mode.
# Keep the built-in PS/2 devices available for the keyboard and mouse fallback.
tablet=()
if [[ ${DARWINOS_VIRTIO_TABLET:-0} == 1 ]]; then
    tablet=(-device virtio-tablet-pci,id=darwinos-tablet,disable-legacy=on)
fi
# Opt-in local VNC showing the VirGL scanout. EGL headless keeps the GL
# context independent of GTK/XWayland, which can fail to create a surface.
vnc=()
if [[ -n ${QEMU_VNC_DISPLAY:-} ]]; then
    if [[ ! $QEMU_VNC_DISPLAY =~ ^(0|[1-9][0-9]?)$ ||
          ${display%%,*} != egl-headless ||
          ( ${DARWINOS_VIRGL_SKYLIGHT:-0} != 1 && ${DARWINOS_VIRGL_TEST:-0} != 1 ) ]]; then
        printf 'QEMU_VNC_DISPLAY must be 0..99 with EGL headless and a VirGL mode.\n' >&2
        exit 2
    fi
    vnc=(-vnc "127.0.0.1:$QEMU_VNC_DISPLAY,display=darwinos-virtio-gpu")
fi
umask 077
exec qemu-system-x86_64 -machine q35 -cpu Penryn -accel "${QEMU_ACCEL:-tcg}" -m 4096 \
    -vga none -device "$vga" "${gpu_probe[@]}" "${tablet[@]}" \
    -drive "if=pflash,format=raw,readonly=on,file=$ovmf_code" \
    -drive "if=pflash,format=raw,file=$out/OVMF_VARS.fd" \
    "${boot_media[@]}" \
    -drive "if=none,id=root,format=raw,file=$root_image" \
    -device "ide-hd,drive=root,bus=ide.0,bootindex=$root_boot_index" \
    "${data_disk[@]}" \
    -nic none -serial "file:$out/serial.log" -monitor "$monitor" \
    -display "$display" "${vnc[@]}" -no-reboot
