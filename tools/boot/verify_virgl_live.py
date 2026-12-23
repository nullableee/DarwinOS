#!/usr/bin/env python3
"""Compare live VirGL readback against SkyLight's software GOP reference in QEMU."""

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import socket
import sys
import tempfile
import time

from PIL import Image, ImageChops


FRAME = re.compile(
    r"SkyLight VirGL frame (\d+) readback GPA=(0x[0-9a-fA-F]+) bytes=(\d+) "
    r"rect=(\d+),(\d+) (\d+)x(\d+)"
)
READY = "WindowServer: service com.darwinos.WindowServer ready"
MAX_READBACK_BYTES = 4096 * 2160 * 4  # virgl_live_init's supported surface


@dataclass(frozen=True)
class Frame:
    number: int
    address: int
    size: int
    rect: tuple  # x, y, w, h; guest coordinates


def last_frame(log):
    text = log.read_text(errors="replace") if log.exists() else ""
    matches = FRAME.findall(text)
    if READY not in text or not matches:
        return None
    n, addr, size, *rect = matches[-1]
    frame = Frame(int(n), int(addr, 16), int(size), tuple(map(int, rect)))
    if not 0 < frame.size <= MAX_READBACK_BYTES or frame.size % 4:
        raise ValueError(f"Unexpected readback size: {frame.size}")
    return frame


def quote_path(path):
    value = str(path)
    if any(ord(c) < 32 or ord(c) == 127 for c in value):
        raise ValueError("Monitor paths must not contain control characters")
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'


class Monitor:
    def __init__(self, sock):
        self.sock = sock
        self.command()

    def command(self, cmd=None):
        if cmd is not None:
            self.sock.sendall((cmd + "\n").encode())
        data = bytearray()
        while not data.endswith(b"(qemu) "):
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("QEMU monitor closed")
            data.extend(chunk)
            if len(data) > 1024 * 1024:
                raise RuntimeError("Unexpected QEMU monitor response")
        if b"Error:" in data or b"unknown command:" in data:
            raise RuntimeError(data[-600:].decode(errors="replace"))


def rgb_error(a, b):
    if a.size != b.size:
        raise ValueError(f"Different sizes: {a.size} vs {b.size}")
    delta = ImageChops.difference(a, b)
    maximum = max(upper for _, upper in delta.getextrema())
    box = delta.point(lambda v: 255 if v > 1 else 0).getbbox()
    return maximum, box


def capture(label, monitor, log, tmp, after, timeout, artifacts):
    # The kernel logs readback before SkyLight copies to GOP. Wait until the
    # guest is quiet and verify the frame number on both sides of both reads.
    deadline = time.monotonic() + timeout
    raw, ppm = tmp / "frame.bgra", tmp / "gop.ppm"
    while time.monotonic() < deadline:
        frame = last_frame(log)
        if frame is None or frame.number <= after:
            time.sleep(.08)
            continue
        time.sleep(.15)
        if last_frame(log) != frame:
            continue
        raw.unlink(missing_ok=True)
        ppm.unlink(missing_ok=True)
        monitor.command(f"pmemsave {frame.address:#x} {frame.size} {quote_path(raw)}")
        monitor.command(f"screendump {quote_path(ppm)}")
        if last_frame(log) != frame:
            continue
        with Image.open(ppm) as image:
            gop = image.convert("RGB")
        if gop.width * gop.height * 4 != frame.size or raw.stat().st_size != frame.size:
            raise ValueError(f"{label}: readback size does not match GOP {gop.size}")
        gpu = Image.frombytes("RGB", gop.size, raw.read_bytes(), "raw", "BGRX")
        x, y, w, h = frame.rect
        if not (w > 0 and h > 0 and x + w <= gop.width and y + h <= gop.height):
            raise ValueError(f"{label}: invalid damage {frame.rect} for {gop.size}")
        maximum, box = rgb_error(gpu, gop)
        if artifacts:
            gpu.save(artifacts / f"{label}-virgl.png")
            gop.save(artifacts / f"{label}-gop.png")
        print(f"{label}: frame={frame.number} damage={frame.rect} "
              f"max_rgb_error={maximum} error_bbox={box}", flush=True)
        if box is not None:
            raise ValueError(f"{label}: GPU/GOP channel difference exceeds 1")
        return frame, gpu, gop
    raise TimeoutError(f"{label}: no stable new VirGL frame after {after}; "
                       "check serial.log, monitor, input, and virgl_readback=1")


def visible_change(label, before, after):
    # A missing pointer produces identical GPU screenshots on pointer-only
    # movement. Merely seeing an incrementing frame number isn't enough.
    for source, a, b in zip(("VirGL", "GOP"), before[1:], after[1:]):
        if rgb_error(a, b)[1] is None:
            raise ValueError(f"{label}: no visible {source} change from the previous frame")


def verify(args):
    vm = args.vm_dir.resolve()
    log = vm / "serial.log"
    artifacts = None
    if args.save:
        artifacts = Path(tempfile.mkdtemp(prefix="verified-cursor-", dir=vm))
        print(f"PNG output: {artifacts}", flush=True)
    with socket.socket(socket.AF_UNIX) as sock, tempfile.TemporaryDirectory(
        prefix="verify-cursor-", dir=vm
    ) as directory:
        sock.settimeout(args.timeout)
        sock.connect(str(vm / "monitor.sock"))
        monitor = Monitor(sock)

        def sample(label, after=0):
            return capture(label, monitor, log, Path(directory), after, args.timeout, artifacts)

        previous = sample("initial")
        monitor.command("mouse_move 25 12")
        current = sample("moved", previous[0].number)
        visible_change("moved", previous, current)
        if current[0].rect[2:] == current[1].size:
            raise ValueError("moved: expected a pointer-only partial update on the idle desktop")

        if args.corners:
            for label, dx, dy in (("upper-left", -1, -1), ("upper-right", 1, -1),
                                  ("lower-right", 1, 1), ("lower-left", -1, 1)):
                previous = current
                # PS/2 uses bounded relative packets, in a 1280x800 coordinate
                # space independent of GOP resolution. Avoid a single huge jump.
                for _ in range(24):
                    monitor.command(f"mouse_move {64 * dx} {64 * dy}")
                    time.sleep(.04)
                current = sample(label, previous[0].number)
                visible_change(label, previous, current)
                x, y, w, h = current[0].rect
                width, height = current[1].size
                if (x != 0 if dx < 0 else x + w != width) or (
                    y != 0 if dy < 0 else y + h != height
                ):
                    raise ValueError(f"{label}: expected damage to touch both selected edges")
                # An extreme corner can have few opaque pixels. Also compare
                # the partially clipped sprite a few units back inside.
                previous = current
                monitor.command(f"mouse_move {-5 * dx} {-5 * dy}")
                current = sample(label + "-inset", previous[0].number)
                visible_change(label + "-inset", previous, current)

        previous = current
        monitor.command("sendkey t")
        current = sample("terminal", previous[0].number)
        visible_change("terminal", previous, current)
        if current[0].rect != (0, 0, *current[1].size):
            raise ValueError("terminal: expected a full-screen redraw")
    print("PASS: live VirGL readbacks match GOP (per-channel tolerance 1).")


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        "Run against a dedicated, already-booting/running Recovery VM with an idle "
        "desktop, terminal closed, cursor away from the bottom-right, and both "
        "virgl_skylight=1 and virgl_readback=1. Sends relative mouse input and T; "
        "does not start or stop QEMU. Requires Pillow and the default Unix HMP monitor."
    ))
    parser.add_argument("vm_dir", type=Path, help="directory containing monitor.sock and serial.log")
    parser.add_argument("--corners", action="store_true", help="also move to all four corners and back inward")
    parser.add_argument("--save", action="store_true", help="save compared PNGs to a new directory within VM_DIR")
    parser.add_argument("--timeout", type=float, default=30, help="frame/monitor timeout, seconds (default: 30)")
    args = parser.parse_args()
    if not 0 < args.timeout <= 600:
        parser.error("--timeout must be in (0, 600]")
    try:
        verify(args)
    except (OSError, ValueError, RuntimeError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
