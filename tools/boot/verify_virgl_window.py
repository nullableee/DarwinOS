#!/usr/bin/env python3
"""Exercise the actual SkyLight Recovery Terminal as a separate VirGL layer."""

import argparse
from pathlib import Path
import re
import socket
import sys
import tempfile
import time

from verify_virgl_live import Monitor, capture, rgb_error, visible_change, last_frame


def marker(log, number):
    """Match the exact captured frame, not an earlier successful GPU draw."""
    prefix = f"SkyLight VirGL frame {number} readback "
    for line in reversed(log.read_text(errors="replace").splitlines()):
        if prefix not in line:
            continue
        if line.endswith(" window=none"):
            return None
        match = re.search(r" window=terminal layer_rect=(-?\d+),(-?\d+) (\d+)x(\d+)$", line)
        if match:
            return tuple(map(int, match.groups()))
        break
    raise ValueError(f"frame {number}: missing terminal GPU submission marker; "
                     "boot the window-layer kernel, not the cursor-only build")


def inside(inner, outer):
    return (outer[0] <= inner[0] < inner[2] <= outer[2] and
            outer[1] <= inner[1] < inner[3] <= outer[3])


def agree_region(label, a, b, box, should_match):
    maximum, errors = rgb_error(a.crop(box), b.crop(box))
    if (errors is None) != should_match:
        raise ValueError(f"{label}: region {box} max RGB delta {maximum}; "
                         f"expected {'restored' if should_match else 'changed'} pixels")


class Pointer:
    """Relative PS/2 input; SkyLight scales raw 0..1279/0..799 into GOP coords."""
    def __init__(self, monitor, size):
        self.monitor, self.size = monitor, size
        for _ in range(24):
            self.step(-64, -64)
        self.x = self.y = 0

    def step(self, dx, dy):
        self.monitor.command(f"mouse_move {dx} {dy}")
        time.sleep(.055)

    def aim(self, x, y):
        width, height = self.size
        if not (0 <= x < width and 0 <= y < height):
            raise ValueError(f"Pointer target {(x, y)} outside {self.size}")
        tx, ty = round(x * 1279 / (width - 1)), round(y * 799 / (height - 1))
        while (self.x, self.y) != (tx, ty):
            dx = max(-64, min(64, tx - self.x))
            dy = max(-64, min(64, ty - self.y))
            self.step(dx, dy)
            self.x += dx
            self.y += dy


def verify(args):
    vm = args.vm_dir.resolve()
    log = vm / "serial.log"
    artifacts = None
    if args.save:
        artifacts = Path(tempfile.mkdtemp(prefix="verified-window-", dir=vm))
        print(f"PNG output: {artifacts}", flush=True)

    with socket.socket(socket.AF_UNIX) as sock, tempfile.TemporaryDirectory(
        prefix="verify-window-", dir=vm
    ) as directory:
        sock.settimeout(args.timeout)
        sock.connect(str(vm / "monitor.sock"))
        monitor = Monitor(sock)

        def sample(label, after=0, shown=False):
            # Hovering an I-beam can continuously repaint the guest with no
            # 150 ms quiet interval. Let the input settle across several frame
            # intervals, then freeze this dedicated VM for both snapshots.
            # Do not retry on a pixel mismatch or weaken the RGB oracle.
            deadline = time.monotonic() + args.timeout
            while True:
                latest = last_frame(log)
                if latest is not None and latest.number > after:
                    break
                if time.monotonic() >= deadline:
                    raise TimeoutError(f"{label}: no new readback frame after {after}")
                time.sleep(.04)
            time.sleep(.30)
            monitor.command("stop")
            try:
                shot = capture(label, monitor, log, Path(directory), after, args.timeout, artifacts)
            finally:
                monitor.command("cont")
            # The serial port sometimes flushes only a prefix of the current
            # readback line while paused. After resume, wait for that exact
            # frame's marker, never a later frame's.
            deadline = time.monotonic() + min(2, args.timeout)
            while True:
                try:
                    rect = marker(log, shot[0].number)
                    break
                except ValueError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(.025)
            if (rect is not None) != shown:
                raise ValueError(f"{label}: expected {'GPU terminal draw' if shown else 'no window'}, got {rect}")
            if shown:
                x, y, w, h = rect
                width, height = shot[1].size
                if not inside((x, y, x + w, y + h), (0, 0, width, height)) or w < 220 or h < 190:
                    raise ValueError(f"{label}: unexpected window bounds {rect} on {shot[1].size}")
            return shot, rect

        initial, _ = sample("initial")
        width, height = initial[1].size
        if width < 960 or height < 640:
            raise ValueError("Use 1280x800 or 1920x1200 so the entire window can be dragged")
        pointer = Pointer(monitor, (width, height))
        baseline, _ = sample("desktop-before-open")
        monitor.command("sendkey t")
        opened, rect = sample("terminal-open", baseline[0].number, True)
        x, y, w, h = rect
        agree_region("opening", baseline[1], opened[1],
                     (x + 48, y + 85, x + w - 48, y + h - 48), False)

        # Two cursor positions entirely inside the opaque body. If the cursor
        # is drawn below the window, or omitted, full-frame parity will fail.
        bx, by = x + w // 2, y + h // 2
        pointer.aim(bx, by)
        hover, hover_rect = sample("cursor-over-terminal", opened[0].number, True)
        pointer.aim(bx + 32, by + 18)
        moved, moved_rect = sample("cursor-moved-over-terminal", hover[0].number, True)
        visible_change("cursor over terminal", hover, moved)
        body_delta = rgb_error(hover[1], moved[1])[1]
        if (hover_rect != rect or moved_rect != rect or
                not inside(body_delta, (x + 24, y + 28, x + w - 24, y + h - 24))):
            raise ValueError("Mouse movement should change only pixels inside the stationary window")

        # Hit titlebar center, away from resize zones and traffic lights. Keep
        # the image fully onscreen; require a real position change, not a click.
        tx, ty = x + w // 2, y + 28 + 14  # TERM_PAD + half the 28px titlebar
        pointer.aim(tx, ty)
        title, tr = sample("cursor-on-title", moved[0].number, True)
        if tr != rect:
            raise ValueError("Window moved before the titlebar drag")
        dx = min(110, width - x - w - 2)
        dy = min(72, height - y - h - 2)
        if dx < 55 or dy < 24:
            raise ValueError("Not enough space: use a fresh, unzoomed Recovery Terminal")
        monitor.command("mouse_button 1")
        try:
            time.sleep(.15)
            pointer.aim(tx + dx, ty + dy)
            dragged, new = sample("terminal-drag", title[0].number, True)
        finally:
            monitor.command("mouse_button 0")
        nx, ny, nw, nh = new
        if (nw, nh) != (w, h) or abs((nx - x) - dx) > 4 or abs((ny - y) - dy) > 4:
            raise ValueError(f"Drag expected displacement {(dx, dy)}, actual {(nx-x, ny-y)} ({rect} -> {new})")
        # A strip previously inside the opaque window must now exactly reveal
        # the initial desktop. Stay outside both the new shadow and the cursor.
        exposed = (x + 32, y + 130, nx - 2, y + 170)
        for source in (1, 2):  # GPU and independent GOP
            agree_region("vacated strip was covered", opened[source], baseline[source], exposed, False)
            agree_region("vacated strip restored", dragged[source], baseline[source], exposed, True)

        # Confirm live surface updates, not just relocation of a static texture.
        for key in ("e", "x", "i", "t"):
            monitor.command(f"sendkey {key} 35")
            time.sleep(.09)
        typed, typed_rect = sample("terminal-typed", dragged[0].number, True)
        if typed_rect != new:
            raise ValueError("Typing moved or resized the window")
        text_area = (nx + 28, ny + 56, nx + nw - 28, ny + nh - 28)
        agree_region("typed command", typed[1], dragged[1], text_area, False)

        monitor.command("sendkey ret")
        closed, _ = sample("terminal-closed", typed[0].number)
        # The pointer remains on the former titlebar, unlike the baseline
        # pointer at the corner. Keep its full sprite outside the restored ROI.
        restored = (nx + 48, ny + 110, nx + nw - 48, ny + nh - 48)
        for source in (1, 2):
            agree_region("closed window was visible", typed[source], baseline[source], restored, False)
            agree_region("closed window restored", closed[source], baseline[source], restored, True)
    print("PASS: real Terminal GPU draw, cursor overlap, drag, text update and close.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        "Use a fresh dedicated Recovery with no Terminal or other windows opened by "
        "the tester, at 1280x800 or 1920x1200. Requires Pillow, a running HMP monitor, "
        "virgl_skylight=1 and virgl_readback=1. Sends mouse input, opens Terminal, "
        "drags it and types exit. Does not launch or stop a VM."
    ))
    parser.add_argument("vm_dir", type=Path, help="directory containing monitor.sock and serial.log")
    parser.add_argument("--save", action="store_true", help="keep PNGs for each comparison")
    parser.add_argument("--timeout", type=float, default=30, help="per-frame timeout in seconds")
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
