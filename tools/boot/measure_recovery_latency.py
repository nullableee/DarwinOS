#!/usr/bin/env python3
"""Measure Recovery T-key-to-GOP-pixel latency in a dedicated running QEMU VM."""

import argparse
import json
from pathlib import Path
import re
import socket
import statistics
import sys
import time


READY = "WindowServer: service com.darwinos.WindowServer ready"
MAPPING = re.compile(r"fb_present: zero-copy direct VRAM mapped: phys=(0x[0-9a-fA-F]+)")
GEOMETRY = re.compile(r"WindowServer: vram mapped at 0x[0-9a-fA-F]+ \((\d+)x(\d+), stride (\d+)\)")
COMPOSE = re.compile(r"comp_detail:[^\r\n]*? total=([\d.]+)ms")
TERMINAL_BODY = 0x1E1E1E  # SkyLight Terminal background at default size
POLL_S = .002


def wait_for(predicate, timeout, description):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(POLL_S)
    raise RuntimeError(f"Timed out waiting for {description}")


class Monitor:
    def __init__(self, sock):
        self.sock = sock
        self.command()

    def command(self, command=None):
        if command is not None:
            self.sock.sendall((command + "\n").encode())
        data = bytearray()
        while not data.endswith(b"(qemu) "):
            chunk = self.sock.recv(8192)
            if not chunk:
                raise RuntimeError("QEMU's HMP monitor closed")
            data.extend(chunk)
            if len(data) > 65536:
                raise RuntimeError("Unexpected HMP response; use a dedicated VM")
        if b"unknown command:" in data or b"Error:" in data:
            raise RuntimeError(f"HMP rejected {command}")
        return data.decode("ascii", "replace")

    def pixel(self, address):
        reply = self.command(f"xp /1wx {address:#x}")
        # Ignore the echoed command; the response starts with a physical address.
        match = re.search(r"(?m)^[0-9a-fA-F]+:\s+(0x[0-9a-fA-F]+)", reply)
        if not match:
            raise RuntimeError("HMP could not read the mapped GOP framebuffer")
        return int(match[1], 16) & 0xFFFFFF

    def key(self, key):
        self.command(f"sendkey {key} 20")


def timed_compose(text, key, was_open):
    # Associate the sample with this key, not an earlier unrelated repaint.
    marker = f"char='{key}' (term={int(was_open)})"
    tail = text.partition(marker)[2]
    match = COMPOSE.search(tail.split("WS_KBD:", 1)[0])
    return float(match[1]) if match else None


def stats(values):
    values = [v for v in values if v is not None]
    if not values:
        return None
    return dict(n=len(values), median=statistics.median(values), min=min(values), max=max(values))


def benchmark(args):
    vm = args.vm_dir.resolve()
    serial = vm / "serial.log"

    def read():
        return serial.read_text(errors="replace") if serial.is_file() else ""

    wait_for(lambda: READY in read(), args.timeout, "Recovery WindowServer; boot the VM first")
    boot = read()
    mappings, sizes = MAPPING.findall(boot), GEOMETRY.findall(boot)
    if not mappings or not sizes:
        raise RuntimeError("This benchmark requires the mapped 32-bit Recovery GOP framebuffer")
    if re.search(r"\bvirgl_readback=(?!0\b)\d+", boot) or "readback GPA=" in boot:
        raise RuntimeError("Disable VirGL readback in the image boot arguments before timing")
    w, h, stride = map(int, sizes[-1])
    x, y = args.probe if args.probe else (w // 2 - 160, 400)
    if not (0 <= x < w and 0 <= y < h and stride >= 4 * w):
        raise ValueError(f"Invalid probe or geometry: ({x},{y}) in {w}x{h}, stride {stride}")
    address = int(mappings[-1], 16) + y * stride + x * 4
    samples, typed = [], []
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(args.timeout)
        sock.connect(str(vm / "monitor.sock"))
        monitor = Monitor(sock)
        time.sleep(.4)
        for i in range(args.repeats + 1):
            # Vary the gap slightly instead of phase locking to the guest's idle loop.
            time.sleep(.19 + .017 * (i % 3))
            if monitor.pixel(address) == TERMINAL_BODY:
                raise RuntimeError("Probe already has Terminal's open color; start closed or choose --probe")
            offset = len(read())
            start = time.monotonic_ns()
            monitor.key("t")
            wait_for(lambda: monitor.pixel(address) == TERMINAL_BODY, args.timeout,
                     "the open Terminal's body pixel")
            host_ms = round((time.monotonic_ns() - start) / 1e6, 3)
            guest_ms = timed_compose(read()[offset:], "t", False)
            samples.append(dict(iteration=i, host_ms=host_ms, guest_comp_ms=guest_ms))
            print(f"{'first' if i == 0 else 'warm'} {i}: host={host_ms:.3f} ms, "
                  f"guest_comp={guest_ms}", flush=True)
            if i < args.repeats:
                time.sleep(.15)
                for key in ("e", "x", "i", "t", "ret"):
                    monitor.key(key)
                    time.sleep(.17)
                wait_for(lambda: monitor.pixel(address) != TERMINAL_BODY, args.timeout,
                         "the closed Terminal")
        if not args.skip_typing:
            for _ in range(5):
                offset = len(read())
                monitor.key("a")
                time.sleep(.35)
                typed.append(timed_compose(read()[offset:], "a", True))
    return dict(
        resolution=[w, h], probe=[x, y], poll_interval_ms=POLL_S * 1000,
        virgl_requested=bool(re.search(r"\bvirgl_skylight=1\b", boot)),
        virgl_ready=bool(re.search(r"SkyLight VirGL [^\r\n]*scanout [^\r\n]*ready", boot)),
        first_open_ms=samples[0]["host_ms"],
        warm_open_host_ms=stats(s["host_ms"] for s in samples[1:]),
        warm_pre_present_guest_ms=stats(s["guest_comp_ms"] for s in samples[1:]),
        a_key_pre_present_guest_ms=stats(typed), samples=samples, a_key_samples=typed,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        "Use an idle, disposable Recovery VM with an empty Terminal prompt and its "
        "window closed. The image must have VirGL readback off. This sends T, exit "
        "and optionally five A keys; Terminal remains open. Time spans host HMP key "
        "injection to observing a Terminal body pixel in the mirrored GOP buffer, "
        "not physical display latency, GPU-only present time or FPS. Guest composition "
        "uses a separate uncalibrated guest clock; missing instrumentation is null."
    ))
    parser.add_argument("vm_dir", type=Path, help="already-running VM directory (serial.log and monitor.sock)")
    parser.add_argument("--repeats", type=int, default=9, help="warm opens after one first open (default: 9)")
    parser.add_argument("--probe", nargs=2, type=int, metavar=("X", "Y"),
                        help="Terminal body pixel; default (width/2-160, 400), verified at 1920x1200")
    parser.add_argument("--timeout", type=float, default=15, help="per-event timeout in seconds (default: 15)")
    parser.add_argument("--skip-typing", action="store_true", help="skip the five A-key guest composition samples")
    parser.add_argument("--json", type=Path, metavar="NEW_FILE", help="also save full samples to a new JSON file")
    args = parser.parse_args()
    if not 1 <= args.repeats <= 200 or not 0 < args.timeout <= 300:
        parser.error("Use 1..200 repeats and a timeout in (0, 300]")
    if args.json and (args.json.exists() or not args.json.parent.is_dir()):
        parser.error("--json must name a new file in an existing directory")
    try:
        result = benchmark(args)
        print(json.dumps({k: v for k, v in result.items() if k not in ("samples", "a_key_samples")}, indent=2))
        if args.json:
            with args.json.open("x") as out:
                json.dump(result, out, indent=2)
                out.write("\n")
    except (OSError, ValueError, RuntimeError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
