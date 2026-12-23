#!/usr/bin/env python3
"""Compare GPU-first VirGL's real RFB scanout to a separate mirrored Recovery run."""
import argparse
import ipaddress
import json
from pathlib import Path
import re
import socket
import sys
import tempfile
import time

from PIL import Image, ImageChops
from measure_recovery_latency import GEOMETRY, Monitor, READY
from verify_absolute_pointer import RFB, TRACE, require
from verify_virgl_live import quote_path, rgb_error

DIRECT = ("IOAccelerator: SkyLight VirGL GPU-first frame ready",
          "IOAccelerator: SkyLight VirGL GPU-first retained base",
          "SkyLight: VirGL direct active (no GOP mirror)")
FAILED = ("IOAccelerator: SkyLight VirGL disabled after a failed frame",
          "IOAccelerator: SkyLight VirGL GPU-first injected test failure",
          "SkyLight: VirGL direct fallback")
LAYER = "IOAccelerator: SkyLight VirGL Terminal layer active"
LABELS = ("startup", "first-terminal", "desktop-a", "desktop-b", "terminal-open", "cursor-in-body-a",
          "cursor-in-body-b", "title", "dragged", "typed", "closed", "restored")


def mode_check(log, direct):
    bad = [tag for tag in FAILED if tag in log]
    require(not bad, f"guest reported a failed or fallback frame: {bad}")
    require(LAYER in log, "no independent VirGL Terminal layer observed")
    missing = [tag for tag in DIRECT if (tag in log) != direct]
    require(not missing, f"mode markers inconsistent with {'direct' if direct else 'mirror'}: {missing}")


def same(a, b, region=None):
    if region is not None:
        a, b = a.crop(region), b.crop(region)
    return rgb_error(a, b)[1] is None


def cursor_moved(a, b, p, q):
    # Both the old and new cursor rectangles must change, and nowhere else.
    diff = ImageChops.difference(a, b)
    for x, y in (p, q):
        box = (x-48, y-48, x+49, y+49)
        if same(a, b, box):
            return False
        diff.paste((0, 0, 0), box)
    return diff.point(lambda v: 255 if v > 1 else 0).getbbox() is None


def verify(args):
    vm = args.vm_dir.resolve()
    logfile = vm / "serial.log"
    log = lambda: logfile.read_text(errors="replace")
    boot = log()
    require(READY in boot and GEOMETRY.search(boot) and "SkyLight VirGL cursor scanout" in boot,
            "boot a fresh VirGL Recovery VM and wait for WindowServer")
    direct = args.compare_reference is not None
    ref = (args.compare_reference or args.save_reference).resolve()
    if direct:
        manifest = json.loads((ref / "reference.json").read_text())
        require(manifest.get("version") == 1 and manifest.get("labels") == list(LABELS),
                "not a complete mirror reference made by this test")
    else:
        require(not ref.exists(), "save-reference must name a new directory")
    with socket.socket(socket.AF_UNIX) as hs, tempfile.TemporaryDirectory(dir=vm) as tmp:
        hs.settimeout(args.timeout)
        hs.connect(str(vm / "monitor.sock"))
        mon = Monitor(hs)
        vnc = mon.command("info vnc")
        require(re.search(rf"(?m)^\s*Server:\s*{re.escape(args.host)}:{args.port}\b", vnc)
                and not re.search(r"(?im)^\s*Client(?:\s*\d+)?\s*:", vnc),
                "VNC endpoint not on this VM or already in use; use a dedicated VM")
        with socket.create_connection((args.host, args.port), args.timeout) as sock:
            r = RFB(sock)
            w, h = r.w, r.h
            require(tuple(map(int, GEOMETRY.findall(boot)[-1][:2])) == (w, h),
                    "RFB head and guest geometry do not agree")
            if direct:
                require(manifest.get("size") == [w, h], "reference has a different resolution")
            else:
                ref.mkdir(parents=False)
            path = Path(tmp)/"gop.ppm"
            labels = []
            max_diff = 0
            pixel_failures = []

            def point(p, mask=0):
                x, y = p
                previous = TRACE.findall(log())
                seq = int(previous[-1][0]) if previous else -1
                r.pointer(x, y, mask)
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    fresh = [tuple(map(int, v)) for v in TRACE.findall(log()) if int(v[0]) > seq]
                    if any((gx,gy,gm) == (x,y,mask) for _,gx,gy,gm in fresh):
                        return
                    time.sleep(.025)
                raise ValueError(f"no fresh exact guest pointer trace for {(x,y,mask)}, got {fresh[-2:]}")

            def shot(label, predicate=lambda im: True):
                nonlocal max_diff
                require(label == LABELS[len(labels)], f"out-of-order sample: {label}")
                # Don't accept the old pre-action frame just because the VNC
                # server sent it twice. Each action supplies a visual oracle.
                # Direct never reads the stale GOP and does not retry failures
                # against the reference: gather our stable frame independently.
                deadline = time.monotonic() + args.timeout
                prev = None
                time.sleep(.22)
                while time.monotonic() < deadline:
                    im = r.frame()
                    if prev is not None and ImageChops.difference(prev, im).getbbox() is None and predicate(im):
                        break
                    prev = im
                    time.sleep(.13)
                else:
                    with tempfile.NamedTemporaryFile(prefix=f"gpu-first-{label}-pending-", suffix=".png",
                                                     dir=vm, delete=False) as file:
                        im.save(file, format="PNG")
                    raise ValueError(f"{label}: no stable scanout showing the expected action; captured={file.name}")
                if direct:
                    with Image.open(ref / f"{label}.png") as file:
                        expected = file.convert("RGB")
                else:
                    mon.command("screendump " + quote_path(path))
                    with Image.open(path) as file:
                        expected = file.convert("RGB")
                maximum, bbox = rgb_error(im, expected)
                max_diff = max(max_diff, maximum)
                count = 0
                if bbox:
                    channels = ImageChops.difference(im, expected).split()
                    histogram = ImageChops.lighter(ImageChops.lighter(channels[0], channels[1]),
                                                   channels[2]).histogram()
                    count = sum(histogram[2:])  # pixels, not individual channel values
                    with tempfile.NamedTemporaryFile(prefix=f"gpu-first-{label}-", suffix=".png",
                                                     dir=vm, delete=False) as file:
                        im.save(file, format="PNG")
                    detail = f"{label}: max RGB error={maximum}, >1 pixels={count}, bbox={bbox}, actual={file.name}"
                    if not direct:
                        raise ValueError(detail)  # never certify an incorrect oracle
                    pixel_failures.append(detail)
                    print("DIFF: " + detail, flush=True)
                if not direct:
                    im.save(ref / f"{label}.png")
                labels.append(label)
                print(f"{label}: {w}x{h} max RGB error={maximum}, >1 pixels={count}", flush=True)
                return im

            # Two independent non-edge coordinates with disjoint sprite regions.
            pa, pb = (30, h//3), (w-72, h*2//3)
            # The first published framebuffer can have fb_alloc's solid base.
            # The first scene recomposition produces the ordinary desktop
            # gradient. Exercise both, then establish a normal restoration
            # baseline without pre-filling the Terminal input history.
            point(pb)
            startup = shot("startup")
            body_probe = (w//2-150, 395)
            terminal_bg = (30, 30, 30)
            require(startup.getpixel(body_probe) != terminal_bg,
                    "fresh VM already has a Terminal at the body probe")
            r.key(ord("t"))
            shot("first-terminal", lambda im: im.getpixel(body_probe) == terminal_bg)
            red = ((w-724)//2+28+19, 60+28+14)
            point(red)
            try:
                point(red, 1)
            finally:
                r.pointer(*red, 0)
            point(pa)
            a = shot("desktop-a", lambda im: im.getpixel(body_probe) != terminal_bg)
            point(pb)
            base = shot("desktop-b", lambda im: cursor_moved(a, im, pa, pb))

            left, top = (w-724)//2, 60
            dx, dy = min(96, w-(left+724)-3), 54
            require(dx >= 72, "use a visible, unzoomed 724x508 Terminal (>=960px screen)")
            vacate = (left+38, top+200, left+58, top+232)
            cover = (left+724+4, top+200, left+724+17, top+232)
            r.key(ord("t"))
            opened = shot("terminal-open", lambda im: not same(im, base, vacate) and same(im, base, cover))
            ba, bb = (w//2-85, top+190), (w//2+85, top+280)
            point(ba)
            hover = shot("cursor-in-body-a", lambda im: cursor_moved(opened, im, pb, ba))
            point(bb)
            moved = shot("cursor-in-body-b", lambda im: cursor_moved(hover, im, ba, bb))
            title, end = (w//2, top+42), (w//2+dx, top+42+dy)
            point(title)
            shot("title", lambda im: cursor_moved(moved, im, bb, title))
            try:
                point(title, 1)
                point(end, 1)
            finally:
                # A failed press/move must not leave the guest holding a button.
                r.pointer(*end, 0)
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                rows = TRACE.findall(log())
                if rows and tuple(map(int,rows[-1][1:])) == (*end, 0):
                    break
                time.sleep(.025)
            else:
                raise ValueError("no release at the drag endpoint")
            dragged = shot("dragged", lambda im: same(im, base, vacate) and not same(im, base, cover))
            for k in "exit":
                r.key(ord(k))
            text = (left+dx+35, top+dy+60, left+dx+330, top+dy+180)
            typed = shot("typed", lambda im: not same(im, dragged, text))
            r.key(0xff0d)
            closed = shot("closed", lambda im: same(im, base, vacate) and same(im, base, cover)
                          and not same(im, typed, text))
            point(pb)
            restored = shot("restored", lambda im: cursor_moved(closed, im, end, pb)
                            and same(im, base, vacate) and same(im, base, cover))
            # The software reference itself can alter a few antialiased Disk
            # Utility corner pixels across multiple repaints. Do not equate
            # two different scene histories. Cross-mode parity above still
            # compares every pixel, including these corners, without masking.
            drift, box = rgb_error(restored, base)
            print(f"within-run desktop after repaints: max={drift}, delta>1 bbox={box}", flush=True)
            mode_check(log(), direct)
            r.cursor_report()  # visible RichCursor overlay already raises in RFB.frame
            if pixel_failures:
                raise ValueError(f"{len(pixel_failures)}/{len(labels)} direct checkpoints "
                                 "exceeded the strict 1-level RGB limit: " + "; ".join(pixel_failures))
            if not direct:
                (ref / "reference.json").write_text(json.dumps(
                    {"version":1,"size":[w,h],"labels":labels,"mirror_vs_gop_max":max_diff}, indent=2)+"\n")
            what = "direct vs saved mirror" if direct else "mirror vs GOP"
            print(f"PASS: {what}, independent Terminal layer, {len(labels)} full frames; "
                  f"maximum channel difference {max_diff}.")


def main():
    p = argparse.ArgumentParser(description=__doc__, epilog=(
        "Run twice, first on a fresh targeted VirGL mirror, then on a separate fresh "
        "GPU-first VM at the same size, with absolute tablet, empty Terminal, no other "
        "VNC viewers. Real RFB + monitor.sock + serial.log; no VM launch or shutdown."))
    p.add_argument("vm_dir", type=Path)
    p.add_argument("--host", default="127.0.0.1")
    addr = p.add_mutually_exclusive_group(required=True)
    addr.add_argument("--display", type=int)
    addr.add_argument("--port", type=int)
    kind = p.add_mutually_exclusive_group(required=True)
    kind.add_argument("--save-reference", type=Path, metavar="NEW_DIR")
    kind.add_argument("--compare-reference", type=Path, metavar="DIR")
    p.add_argument("--timeout", type=float, default=8, help="seconds per action")
    args = p.parse_args()
    try:
        ip = ipaddress.IPv4Address(args.host)
        require(ip.is_loopback and args.host == str(ip), "host must be a numeric loopback IPv4")
        if args.display is not None:
            require(0 <= args.display <= 99, "display must be 0..99")
            args.port = 5900 + args.display
        require(0 < args.port < 65536 and 0 < args.timeout <= 120, "invalid port/timeout")
        verify(args)
    except (OSError, RuntimeError, ValueError) as err:
        print(f"FAIL: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
