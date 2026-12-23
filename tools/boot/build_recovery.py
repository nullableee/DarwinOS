#!/usr/bin/env python3
"""Build SkyLight and replace it in a copy of the development kernel payload."""

import io
import os
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile


REPO = Path(__file__).resolve().parents[2]
INSTALLER = "./Applications/Install darwinOS.app"


def build_setting(env, name):
    value = os.environ.get(env)
    if value:
        return Path(value)
    return Path(subprocess.check_output(["bmake", "-V", name], cwd=REPO, text=True).strip())


def payload_offsets(kernel_path, kernel, nm):
    if kernel[:4] != b"\xcf\xfa\xed\xfe":
        raise ValueError("expected a thin 64-bit Mach-O kernel")
    names = {"_mtl_tar_payload", "_MTL_TAR_PAYLOAD_LEN"}
    addresses = {}
    for line in subprocess.check_output([nm, "--defined-only", kernel_path], text=True).splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[2] in names:
            addresses[fields[2]] = int(fields[0], 16)
    if addresses.keys() != names:
        raise ValueError("kernel has no embedded Recovery payload symbols")

    offsets = {}
    offset = 32
    commands, = struct.unpack_from("<I", kernel, 16)
    for _ in range(commands):
        command, size = struct.unpack_from("<II", kernel, offset)
        if command == 0x19:  # LC_SEGMENT_64
            vm, _, file_offset, file_size = struct.unpack_from("<QQQQ", kernel, offset + 24)
            for name, address in addresses.items():
                if vm <= address < vm + file_size:
                    offsets[name] = file_offset + address - vm
        if size < 8:
            raise ValueError("invalid Mach-O load command")
        offset += size
    start = offsets["_mtl_tar_payload"]
    length, = struct.unpack_from("<Q", kernel, offsets["_MTL_TAR_PAYLOAD_LEN"])
    if start + length > len(kernel):
        raise ValueError("truncated embedded Recovery payload")
    return start, length


def build_window_server(toolchain, sdk, linker, archive, directory):
    sysroot = directory / "guest"
    libdir = sysroot / "usr/lib"
    libdir.mkdir(parents=True)
    # Link against the same libSystem and re-exports that dyld sees in the guest.
    for member in archive.getmembers():
        if member.isfile() and member.name.startswith("./usr/lib/"):
            relative = Path(member.name.removeprefix("./"))
            if ".." in relative.parts:
                raise ValueError("invalid library path in embedded Recovery")
            dest = sysroot / relative
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(archive.extractfile(member).read())
    (libdir / "libSystem.dylib").symlink_to("libSystem.B.dylib")

    sky = REPO / "CoreServices/SkyLight"
    metal = REPO / "Frameworks/Metal"
    includes = [metal / "include", metal / "src", REPO / "BSD/sbin/mount_hfs/include",
                REPO / "Kernel/xnu/libsyscall", REPO / "Kernel/xnu/bsd"]
    sources = [sky / name for name in ("WindowServer.c", "disk_utility_view.c", "su_render.c")]
    sources += [metal / "src" / name for name in ("mtl_raster.c", "mtl_core.c", "mtl_command.c")]
    binary = directory / "WindowServer"
    subprocess.run([toolchain / "usr/bin/clang", "-target", "x86_64-apple-macos10.15", "-O2",
                    "-Wno-incompatible-sysroot", f"--sysroot={sdk}",
                    *[f"-I{path}" for path in includes], *sources,
                    f"--ld-path={linker}", f"-L{libdir}", f"-Wl,-syslibroot,{sysroot}",
                    "-o", binary], check=True)
    return binary.read_bytes()


def build_payload(archive, window_server):
    result = io.BytesIO()
    replaced = False
    with tarfile.open(fileobj=result, mode="w", format=tarfile.USTAR_FORMAT) as writer:
        for member in archive.getmembers():
            # The stock installer is a FreeBSD-era development artifact that
            # aborts on this guest. Omit its bundle to fit the fixed-size slot.
            if member.name == INSTALLER or member.name.startswith(INSTALLER + "/"):
                continue
            if member.name == "./mtl_app":
                member.size = len(window_server)
                writer.addfile(member, io.BytesIO(window_server))
                replaced = True
            else:
                writer.addfile(member, archive.extractfile(member) if member.isfile() else None)
    if not replaced:
        raise ValueError("embedded Recovery payload has no WindowServer")
    return result.getvalue()


def main():
    source, output = map(Path, sys.argv[1:])
    toolchain = build_setting("DARWINOS_TOOLCHAIN", "TOOLCHAIN")
    sdk = build_setting("DARWINOS_SDKROOT", "RAVYN_SDKROOT")
    linker = Path(os.environ.get("DARWINOS_LD64", toolchain / "usr/bin/ld64"))
    kernel = bytearray(source.read_bytes())
    start, capacity = payload_offsets(source, kernel, toolchain / "usr/bin/llvm-nm")
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        with tarfile.open(fileobj=io.BytesIO(kernel[start:start + capacity])) as archive:
            binary = build_window_server(toolchain, sdk, linker, archive, Path(temp))
            payload = build_payload(archive, binary)
    if len(payload) > capacity:
        raise ValueError("new Recovery archive exceeds the kernel's embedded payload capacity")
    kernel[start:start + capacity] = payload.ljust(capacity, b"\0")
    output.write_bytes(kernel)


if __name__ == "__main__":
    main()
