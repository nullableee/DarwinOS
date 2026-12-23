#!/usr/bin/env python3
"""Relink the saved x86-64 kernel objects with the current graphics bring-up code."""

import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from build_recovery import REPO, build_setting, payload_offsets


def main(output):
    toolchain = build_setting("DARWINOS_TOOLCHAIN", "TOOLCHAIN")
    sdk = build_setting("DARWINOS_SDKROOT", "RAVYN_SDKROOT")
    linker = Path(os.environ.get("DARWINOS_LD64", toolchain / "usr/bin/ld64"))
    clang = toolchain / "usr/bin/clang"
    xnu = REPO / "Kernel/xnu"
    saved = xnu / "RELEASE_X86_64"
    files = (saved / "link.filelist").read_text()
    old_xnu = files.splitlines()[0].split("/RELEASE_X86_64/", 1)[0]
    cflags = shlex.split((saved / ".CFLAGS").read_text().rstrip("\0\n"))[1:]
    sdk_include = next(flag for flag in cflags if flag.endswith(".sdk/usr/local/include/kernel"))
    old_sdk = sdk_include.removeprefix("-I").removesuffix("/usr/local/include/kernel")
    cflags = [flag.replace(old_xnu, str(xnu)).replace(old_sdk, str(sdk)) for flag in cflags]
    ldflags = shlex.split((saved / ".LDFLAGS").read_text().rstrip("\0\n"))[2:]
    ldflags = [flag.replace(old_xnu, str(xnu)).replace(old_sdk, str(sdk))
               for flag in ldflags if flag != "-lcc_kext"]

    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        work = Path(temp)
        bringup = work / "kern_metal_bringup.o"
        includes = [xnu / name for name in ("bsd", "osfmk", "libkern", "iokit", "pexpert")]
        subprocess.run([clang, *cflags, *[f"-I{path}" for path in includes], "-c",
                        xnu / "bsd/kern/kern_metal_bringup.c", "-o", bringup], cwd=saved, check=True)

        libsystem = REPO / "Libraries/Libsystem"
        firehose = work / "firehose_buffer.o"
        includes = [xnu / "osfmk", xnu / "libkern", xnu / "libkern/firehose", xnu / "bsd",
                    libsystem / "private", sdk / "usr/local/include", sdk / "usr/local/include/kernel"]
        subprocess.run([clang, "-target", "x86_64-apple-macos10.15", f"--sysroot={sdk}",
                        "-mkernel", "-DKERNEL=1", "-DDISPATCH_USE_DTRACE=0",
                        "-DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1",
                        "-DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0", "-Wno-implicit-function-declaration",
                        *[f"-I{path}" for path in includes], "-c",
                        libsystem / "libdispatch/src/firehose/firehose_buffer.c", "-o", firehose], check=True)

        # The saved kernel includes Recovery, but its original archive object is absent.
        stock = xnu / "sym/kernel"
        stock_bytes = stock.read_bytes()
        start, size = payload_offsets(stock, stock_bytes, toolchain / "usr/bin/llvm-nm")
        (work / "payload.tar").write_bytes(stock_bytes[start:start + size])
        (work / "payload.s").write_text(
            '.data\n.p2align 3\n.globl _mtl_tar_payload\n_mtl_tar_payload:\n.incbin "payload.tar"\n'
            f'.p2align 3\n.globl _MTL_TAR_PAYLOAD_LEN\n_MTL_TAR_PAYLOAD_LEN:\n.quad {size}\n\n'
        )
        subprocess.run([clang, "-target", "x86_64-apple-macos10.15", "-c", "payload.s",
                        "-o", "payload.o"], cwd=work, check=True)

        objects = []
        for line in files.splitlines():
            path = Path(line).relative_to(old_xnu)
            objects.append(str(bringup if path.name == bringup.name else xnu / path))
        filelist = work / "link.filelist"
        filelist.write_text("\n".join(objects) + "\n")
        ordered = [saved / name for name in ("version.o", "lastkerneldataconst.o",
                                              "lastkernelconstructor.o", "nonlto.o")]
        result = work / "kernel"
        subprocess.run([clang, f"--ld-path={linker}", *ldflags, "-filelist", filelist, *ordered,
                        firehose, work / "payload.o", "-lcc_kext", "-o", result], check=True)
        result.replace(output)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} OUTPUT_KERNEL")
    main(Path(sys.argv[1]).resolve())
