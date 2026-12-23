#!/usr/bin/env bash
set -euo pipefail

if [[ $# < 1 || $# > 2 ]]; then
    printf 'Usage: %s OUTPUT.img [PREPARED_VM_DIR]\n' "$0" >&2
    exit 2
fi

if [[ ${DARWINOS_VIRGL_DIRECT:-0} == 1 &&
      ( ${DARWINOS_VIRGL_SKYLIGHT:-0} != 1 || ${DARWINOS_VIRGL_TEST:-0} == 1 ) ]]; then
    printf 'DARWINOS_VIRGL_DIRECT=1 requires DARWINOS_VIRGL_SKYLIGHT=1 and no synthetic VirGL test.\n' >&2
    exit 2
fi

direct_test_fail_after=${DARWINOS_VIRGL_DIRECT_TEST_FAIL_AFTER:-}
if [[ -n $direct_test_fail_after ]]; then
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

output=$1
if [[ -e $output || -L $output ]]; then
    printf 'Output already exists: %s\n' "$output" >&2
    exit 1
fi
boot_dir=
if [[ $# == 2 ]]; then
    boot_dir=$2/esp/EFI/BOOT
    for file in BOOTX64.EFI kernel; do
        if [[ ! -s $boot_dir/$file ]]; then
            printf 'Missing %s/%s. Run qemu.sh prepare first.\n' "$boot_dir" "$file" >&2
            exit 1
        fi
    done
fi

work=$(mktemp -d -- "$(dirname -- "$output")/.darwinos-test-disk.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
esp_start=1
esp_size=128
hfs_start=$((esp_start + esp_size))
hfs_size=1024
sectors_per_mib=2048

truncate -s "$((hfs_start + hfs_size + 1))M" "$work/disk.img"
sfdisk --no-reread --no-tell-kernel "$work/disk.img" <<GPT
label: gpt
start=$((esp_start * sectors_per_mib)), size=$((esp_size * sectors_per_mib)), type=uefi, name="EFI System"
start=$((hfs_start * sectors_per_mib)), size=$((hfs_size * sectors_per_mib)), type=48465300-0000-11AA-AA11-00306543ECAC, name="DarwinOS Test"
GPT

truncate -s "${esp_size}M" "$work/esp.fat"
mformat -i "$work/esp.fat" -F -v DARWIN_EFI ::
if [[ -n $boot_dir ]]; then
    uuid=$(sfdisk --part-uuid "$work/disk.img" 2)
    guest_init=${DARWINOS_INIT:-/System/Library/CoreServices/WindowServer.app/Contents/MacOS/WindowServer}
    # The virtio tablet is PCI-autodetected; select it when launching QEMU, not in this image.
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
        > "$work/boot-args.txt"
    mmd -i "$work/esp.fat" ::/EFI ::/EFI/BOOT
    mcopy -i "$work/esp.fat" "$boot_dir/BOOTX64.EFI" "$boot_dir/kernel" "$work/boot-args.txt" ::/EFI/BOOT/
fi

truncate -s "${hfs_size}M" "$work/data.hfs"
"${MKFS_HFSPLUS:-mkfs.hfsplus}" -v "DarwinOS Test" "$work/data.hfs"
dd if="$work/esp.fat" of="$work/disk.img" bs=1M seek="$esp_start" conv=notrunc,sparse status=none
dd if="$work/data.hfs" of="$work/disk.img" bs=1M seek="$hfs_start" conv=notrunc,sparse status=none
sfdisk --verify "$work/disk.img"
ln -T -- "$work/disk.img" "$output"
printf 'Created %s\n' "$output"
