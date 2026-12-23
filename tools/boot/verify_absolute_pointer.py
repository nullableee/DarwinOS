#!/usr/bin/env python3
"""Verify loopback RFB absolute-pointer input against a dedicated DarwinOS VM."""
import argparse
import ipaddress
from pathlib import Path
import re
import socket
import struct
import sys
import tempfile
import time

from PIL import Image, ImageChops
from measure_recovery_latency import GEOMETRY, Monitor, READY
from verify_virgl_live import quote_path, rgb_error

TRACE = re.compile(r"SkyLight pointer: seq=(\d+) source=absolute x=(\d+) y=(\d+) buttons=(\d+)(?=[\r\n])")
RAW, RICH_CURSOR = 0, -239


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def button_edges(rows, before, x, y, guest_mask):
    """Both edges must be contiguous, fresh and at the same target."""
    fresh = [row for row in rows if row[0] > before]
    for i, (seq, gx, gy, mask) in enumerate(fresh[:2]):
        expected = (guest_mask, 0)[i]
        require(seq == before + i + 1 and mask == expected and
                max(abs(gx-x), abs(gy-y)) <= 2,
                f"button edge {i+1}: expected seq={before+i+1} guest=({x},{y},{expected}), got {fresh}")
    return fresh[:2] if len(fresh) >= 2 else None


class RFB:
    """RFB 3.8, NoAuth, Raw/RichCursor only. Never uses the host GUI pointer."""
    def __init__(self, sock):
        self.sock = sock
        self.hidden_shapes = 0
        require(self.read(12) == b"RFB 003.008\n", "expected QEMU RFB 3.8")
        sock.sendall(b"RFB 003.008\n")
        count = self.read(1)[0]
        require(count and 1 in self.read(count), "test server must offer local NoAuth")
        sock.sendall(b"\1")
        require(self.read(4) == bytes(4), "RFB security handshake failed")
        sock.sendall(b"\1")  # shared flag: don't evict a viewer
        self.w, self.h = self.unpack("HH")
        self.read(16)
        n, = self.unpack("I")
        require(n <= 4096 and 960 <= self.w <= 4096 and 640 <= self.h <= 2160,
                f"unexpected RFB server geometry/name length: {self.w}x{self.h}/{n}")
        self.read(n)
        self.send("B3xBBBBHHHBBB3x", 0, 32, 24, 0, 1, 255, 255, 255, 16, 8, 0)
        self.send("BxHii", 2, 2, RAW, RICH_CURSOR)

    def send(self, fmt, *values):
        self.sock.sendall(struct.pack("!" + fmt, *values))

    def unpack(self, fmt):
        return struct.unpack("!" + fmt, self.read(struct.calcsize("!" + fmt)))

    def read(self, n):
        out = bytearray()
        while len(out) < n:
            block = self.sock.recv(min(n - len(out), 1 << 20))
            if not block:
                raise RuntimeError("RFB connection closed")
            out.extend(block)
        return bytes(out)

    def pointer(self, x, y, buttons=0):
        self.send("BBHH", 5, buttons, x, y)

    def click_batch(self, x, y, mask):
        # One sendall: no scheduler yield or wait between press and release.
        self.send("BBHHBBHH", 5, mask, x, y, 5, 0, x, y)

    def cursor_report(self):
        shape = (f"{self.hidden_shapes} hidden shape update(s)" if self.hidden_shapes else
                 "no RichCursor shape advertised")
        print(f"RFB viewer-side cursor: {shape}; no visible protocol cursor overlay")

    def key(self, sym):
        self.send("BB2xI", 4, 1, sym)
        time.sleep(.045)
        self.send("BB2xI", 4, 0, sym)
        time.sleep(.08)

    def frame(self):
        self.send("BBHHHH", 3, 0, 0, 0, self.w, self.h)
        im = Image.new("RGB", (self.w, self.h))
        # Never mistake an incremental or a cursor-definition-only update for
        # a full snapshot (black initialization could otherwise hide defects).
        missing = Image.new("1", im.size, 1)
        deadline = time.monotonic() + self.sock.gettimeout()
        while missing.getbbox() is not None:
            require(time.monotonic() < deadline, "timed out waiting for full RFB pixels")
            kind = self.read(1)[0]
            if kind == 2:  # bell
                continue
            if kind == 3:  # bounded and ignored server clipboard message
                n, = self.unpack("3xI")
                require(n <= 1 << 20, "oversized RFB clipboard message")
                self.read(n)
                continue
            require(kind == 0, f"unexpected RFB server message {kind}")
            nr, = self.unpack("xH")
            for _ in range(nr):
                x, y, w, h, enc = self.unpack("HHHHi")
                if enc == RICH_CURSOR:
                    require(w <= 1024 and h <= 1024, "oversized RFB cursor")
                    self.read(w * h * 4)
                    mask = self.read(((w + 7) // 8) * h)
                    # Padding bits at a row's end are not visible pixels.
                    stride = (w + 7) // 8
                    pad = stride * 8 - w
                    opacity = sum((int.from_bytes(mask[i*stride:(i+1)*stride], "big") >> pad).bit_count()
                                  for i in range(h))
                    require(not opacity, f"RFB RichCursor {w}x{h} hotspot=({x},{y}) has {opacity} "
                            "visible pixels: the server requested a viewer-side cursor overlay")
                    self.hidden_shapes += 1
                    continue
                require(enc == RAW and 0 < w <= self.w-x and 0 < h <= self.h-y,
                        f"unexpected RFB rectangle {(x,y,w,h,enc)}")
                raw = Image.frombytes("RGB", (w, h), self.read(w*h*4), "raw", "BGRX")
                im.paste(raw, (x, y))
                missing.paste(0, (x, y, x + w, y + h))
        return im


def verify(args):
    vm = args.vm_dir.resolve()
    log = vm / "serial.log"
    readlog = lambda: log.read_text(errors="replace")
    boot = readlog()
    require(READY in boot and GEOMETRY.search(boot), "wait for Recovery WindowServer first")
    with socket.socket(socket.AF_UNIX) as hs, tempfile.TemporaryDirectory(dir=vm) as tmp:
        hs.settimeout(args.timeout)
        hs.connect(str(vm / "monitor.sock"))
        mon = Monitor(hs)
        vnc = mon.command("info vnc")
        require(re.search(rf"(?m)^[^\n]*{re.escape(args.host)}:{args.port}\b", vnc)
                and not re.search(r"(?im)^\s*Client(?:\s*\d+)?\s*:", vnc),
                "endpoint does not belong to this monitor or an existing VNC client is connected")
        with socket.create_connection((args.host, args.port), args.timeout) as sock:
            r = RFB(sock)
            w, h = r.w, r.h
            require(tuple(map(int, GEOMETRY.findall(boot)[-1][:2])) == (w, h),
                    "VirGL VNC head size does not match guest GOP")
            trace = lambda: [tuple(map(int, p)) for p in TRACE.findall(readlog())]
            maxerr = 0

            def point(x, y, buttons=0):
                nonlocal maxerr
                rows = trace()
                before = rows[-1][0] if rows else 0
                r.pointer(x, y, buttons)
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    current = trace()
                    for seq, gx, gy, mask in current:
                        if seq > before and mask == buttons and max(abs(gx-x), abs(gy-y)) <= 2:
                            maxerr = max(maxerr, abs(gx-x), abs(gy-y))
                            print(f"RFB ({x},{y},{buttons}) -> SkyLight ({gx},{gy},{mask}) seq={seq}", flush=True)
                            return
                    time.sleep(.025)
                raise ValueError(f"no fresh matching trace for {(x,y,buttons)}; last={current[-1:]}")

            def compare(label):
                # Await VNC scanout propagation; both snapshots are independent.
                deadline = time.monotonic() + args.timeout
                path = Path(tmp) / "gop.ppm"
                time.sleep(.2)
                while True:
                    im = r.frame()
                    mon.command("screendump " + quote_path(path))
                    with Image.open(path) as gop:
                        maximum, box = rgb_error(im, gop.convert("RGB"))
                    if box is None:
                        print(f"{label}: VNC/GOP full-frame max RGB difference {maximum}", flush=True)
                        return im
                    if time.monotonic() > deadline:
                        raise ValueError(f"{label}: VNC/GOP differ at {box}, max={maximum}")
                    time.sleep(.08)

            if args.legacy_ps2:
                require("tablet" not in mon.command("info mice").lower(),
                        "--legacy-ps2 requires a fresh VM launched without the tablet")
                require(not trace(), "unexpected absolute-source trace on PS/2-only boot")
                r.pointer(w//2, h//2)
                a = compare("relative baseline")
                r.pointer(w//2+19, h//2+11)
                b = compare("relative motion")
                _, box = rgb_error(a, b)
                require(box and box[2]-box[0] <= 110 and box[3]-box[1] <= 110 and not trace(),
                        f"relative RFB motion did not move a single small guest cursor: {box}")
                r.cursor_report()
                print("PASS: real RFB relative input works on a PS/2-only guest.")
                return

            # Two separated non-edge points: each target's pixels must actually
            # change, and there must be no changes elsewhere on the desktop.
            pa, pb = (w//4+11, h//3+7), (3*w//4-13, 2*h//3-11)
            point(*pa)
            a = compare("desktop A")
            point(*pb)
            b = compare("desktop B")
            delta = ImageChops.difference(a, b)
            for x, y in (pa, pb):
                region = (x-48, y-48, x+49, y+49)
                require(rgb_error(a.crop(region), b.crop(region))[1], f"no guest sprite at {(x,y)}")
                delta.paste((0,0,0), region)
            require(delta.point(lambda v: 255 if v > 1 else 0).getbbox() is None,
                    "more than one guest sprite or an unexpected desktop change")
            middle = (w//2, h//2)
            for p in ((0,0), middle, (w-1,h-1), middle, (w-1,0), (0,h-1),
                      (1,h-2), (w-3,2), (w*7//13+1, h*5//11+1)):
                point(*p)

            # Blank left margin, outside the centered Recovery dialog, title
            # bar, menu bar and Dock. Exercise each X11 mask independently.
            sx, sy = 24, h//2
            point(sx, sy)
            for name, wire, guest in (("left", 1, 1), ("right", 4, 2), ("middle", 2, 4)):
                before = trace()[-1][0]
                r.click_batch(sx, sy, wire)
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    current = trace()
                    edges = button_edges(current, before, sx, sy, guest)
                    if edges:
                        maxerr = max(maxerr, *(max(abs(gx-sx), abs(gy-sy)) for _,gx,gy,_ in edges))
                        print(f"one-write {name} click: RFB {wire}->0, guest {guest}->0 "
                              f"at seq {edges[0][0]},{edges[1][0]}", flush=True)
                        break
                    time.sleep(.025)
                else:
                    raise ValueError(f"{name} click lost an edge: traces after {before}: "
                                     f"{[v for v in current if v[0] > before]}")

            # The fresh Recovery Terminal is 724x508 at top=60. Its opaque
            # body covers the first sample patch before the drag, then the
            # second patch after the drag. Both patches must restore on close.
            left, top = (w-724)//2, 60
            tx, ty = w//2, top+42
            dx, dy = min(96, w-(left+724)-3), 54
            require(dx >= 72, "need >=960px width for a full visible test drag")
            patches = ((left+38, top+190, left+58, top+224),
                       (left+724+4, top+190, left+724+17, top+224))
            point(tx, ty)
            base = compare("before open")
            r.key(ord("t"))
            opened = compare("terminal open")
            def same(first, second, box):
                return rgb_error(first.crop(box), second.crop(box))[1] is None
            require(not same(opened, base, patches[0]) and same(opened, base, patches[1]),
                    "Terminal did not open over expected left patch")
            try:
                point(tx, ty, 1)
                point(tx+dx, ty+dy, 1)
            finally:
                r.pointer(tx+dx, ty+dy, 0)
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                last = trace()[-1:]
                if last and last[0][3] == 0 and abs(last[0][1]-(tx+dx))<=2 and abs(last[0][2]-(ty+dy))<=2:
                    break
                time.sleep(.025)
            else:
                raise ValueError("no guest left-button release at drag endpoint")
            dragged = compare("terminal dragged")
            require(same(dragged, base, patches[0]) and not same(dragged, base, patches[1]),
                    "drag did not reveal the old desktop and cover the new patch")
            for sym in (*map(ord, "exit"), 0xff0d):
                r.key(sym)
            closed = compare("terminal closed")
            require(all(same(closed, base, patch) for patch in patches), "desktop did not restore")
            r.cursor_report()
            print(f"PASS: absolute RFB, three rapid clicks, drag and protocol cursor checks; max axis error {maxerr}px.")


def main():
    p = argparse.ArgumentParser(description=__doc__, epilog=(
        "Use an isolated, ready 1280x800 or 1920x1200 Recovery VM with no Terminal or "
        "VNC viewers open. Requires Pillow. No VirGL readback needed. Cannot observe "
        "OS/client-specific local cursor overlays outside the RFB protocol."))
    p.add_argument("vm_dir", type=Path)
    p.add_argument("--host", default="127.0.0.1", help="numeric loopback IPv4 only")
    group = p.add_mutually_exclusive_group(required=True)
    group.add_argument("--display", type=int, help="VNC display number 0..99")
    group.add_argument("--port", type=int, help="TCP port of the test VM's VNC server")
    p.add_argument("--timeout", type=float, default=8, help="seconds per input/sample")
    p.add_argument("--legacy-ps2", action="store_true", help="test relative input on a no-tablet VM")
    args = p.parse_args()
    try:
        addr = ipaddress.IPv4Address(args.host)
        require(addr.is_loopback and args.host == str(addr), "--host must be a numeric loopback IPv4 address")
        if args.display is not None:
            require(0 <= args.display <= 99, "--display must be 0..99")
            args.port = 5900 + args.display
        require(0 < args.port < 65536 and 0 < args.timeout <= 120, "invalid port or timeout")
        verify(args)
    except (OSError, ValueError, RuntimeError) as err:
        print(f"FAIL: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
