#!/usr/bin/env python3
"""Measure input-to-visible-pixel latency on a dedicated VirGL VNC scanout."""
import argparse
import json
from pathlib import Path
import re
import socket
import time

from measure_recovery_latency import GEOMETRY, Monitor, READY, stats
from verify_absolute_pointer import RAW, RICH_CURSOR, RFB, require


BODY = (30, 30, 30)
HOST = "127.0.0.1"


def endpoint(info, port):
    # Refuse multi-server monitors rather than mixing another head/client's data.
    servers = re.findall(r"(?im)^\s*Server:\s*([^\r\n]+)", info)
    require(len(servers) == 1 and servers[0].strip() in
            (f"{HOST}:{port}", f"{HOST}:{port} (ipv4)") and
            re.search(r"(?im)^\s*Display:\s*darwinos-virtio-gpu\s*$", info) and
            not re.search(r"(?im)^\s*Client(?:\s*\d+)?\s*:", info),
            "require an unused, single loopback VNC server on the named VM's VirGL head")


class Probe(RFB):
    def request(self, xy):
        self.send("BBHHHH", 3, 1, *xy, 1, 1)  # pre-arm a 1x1 incremental request

    def update(self, xy, expected, deadline):
        """Read an entire update; timestamp as soon as the sampled BGRX arrives."""
        while True:
            require(time.monotonic() < deadline, "timed out waiting for VNC update")
            kind = self.read(1)[0]
            if kind == 2:
                continue
            if kind == 3:
                size, = self.unpack("3xI")
                require(size <= 1 << 20, "oversized server clipboard")
                self.read(size)
                continue
            require(kind == 0, f"unhandled RFB message type {kind}")
            break
        count, = self.unpack("xH")
        hit = None
        for _ in range(count):
            x, y, w, h, enc = self.unpack("HHHHi")
            if enc == RICH_CURSOR:
                require(w <= 1024 and h <= 1024, "oversized server cursor")
                self.read(w*h*4)
                stride = (w+7)//8
                mask = self.read(stride*h)
                require(not any(int.from_bytes(mask[j*stride:(j+1)*stride], "big") >>
                                (8*stride-w) for j in range(h)), "visible server cursor overlay")
                continue
            require(enc == RAW and 0 < w <= self.w-x and 0 < h <= self.h-y,
                    f"invalid/unexpected RFB rectangle {(x,y,w,h,enc)}")
            size = w*h*4
            px, py = xy
            if x <= px < x+w and y <= py < y+h:
                off = ((py-y)*w + px-x)*4
                self.read(off)
                b, g, r, _ = self.read(4)
                recv_ns = time.monotonic_ns()
                if (r,g,b) == expected and hit is None:
                    hit = recv_ns
                self.read(size-off-4)
            else:
                self.read(size)
        return hit

    def transition(self, xy, expected, emit, timeout):
        self.request(xy)
        start = time.monotonic_ns()
        emit()
        deadline = start/1e9 + timeout
        while time.monotonic() < deadline:
            when = self.update(xy, expected, deadline)
            if when is not None:
                return round((when-start)/1e6, 3)
            self.request(xy)
        raise ValueError(f"VNC never delivered {expected} at {xy}")

    def tap(self, key):
        # One write; no fixed sleep between the starting event and VNC reads.
        self.send("BB2xIBB2xI", 4, 1, key, 4, 0, key)


def samples(name, values):
    return {f"{name}_first_ms": values[0], f"{name}_warm_ms": stats(values[1:]),
            f"{name}_samples_ms": values}


def verified_mode(log, direct, cursor):
    frame = "IOAccelerator: SkyLight VirGL GPU-first frame ready"
    retained = "IOAccelerator: SkyLight VirGL GPU-first retained base"
    active = "SkyLight: VirGL direct active (no GOP mirror)"
    failed = ("SkyLight: VirGL direct fallback", "SkyLight VirGL GPU-first injected test failure",
              "SkyLight VirGL disabled after a failed frame")
    require(not any(tag in log for tag in failed), "guest reported a failed/fallback VirGL frame")
    require("SkyLight VirGL Terminal layer active" in log, "Terminal VirGL layer not observed")
    if direct:
        require(frame in log and active in log, "requested direct path did not present a GPU-first frame")
        require(not cursor or retained in log, "no retained base observed for direct cursor timing")
        return "direct"
    require(not any(tag in log for tag in (frame, retained, active)),
            "mirror run unexpectedly reported GPU-first presentation")
    return "mirror"


def benchmark(args):
    vm = args.vm_dir.resolve()
    boot = (vm/"serial.log").read_text(errors="replace")
    require(READY in boot and "absolute tablet ready" in boot and
            re.search(r"SkyLight VirGL [^\n]*scanout [^\n]*ready", boot),
            "boot a dedicated idle VirGL + tablet VM first")
    require(not re.search(r"\bvirgl_readback=(?!0\b)\d+", boot) and "readback GPA=" not in boot,
            "disable readback when creating benchmark images")
    port = 5900 + args.display
    with socket.socket(socket.AF_UNIX) as hs:
        hs.settimeout(args.timeout)
        hs.connect(str(vm/"monitor.sock"))
        endpoint(Monitor(hs).command("info vnc"), port)
        with socket.create_connection((HOST,port), args.timeout) as sock:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            r = Probe(sock)
            sizes = GEOMETRY.findall(boot)
            require(sizes and tuple(map(int,sizes[-1][:2])) == (r.w,r.h),
                    "wrong guest/VNC head geometry")
            xy = tuple(args.probe) if args.probe else (r.w//2-160,400)
            require(0 <= xy[0] < r.w and 0 <= xy[1] < r.h, "probe lies outside the display")
            desktop = r.frame().getpixel(xy)
            require(desktop != BODY, "start with Terminal closed and a non-body-color probe")
            out = dict(resolution=[r.w,r.h], probe=xy,
                       direct_requested=bool(re.search(r"\bvirgl_direct=1\b",boot)))
            opened = []
            for i in range(args.repeats+1):
                time.sleep(.19 + .017*(i%3))
                ms = r.transition(xy, BODY, lambda: r.tap(ord("t")), args.timeout)
                opened.append(ms)
                print(f"T-to-body {'first' if not i else 'warm'} {i}: {ms:.3f} ms", flush=True)
                for sym in map(ord, "exit"):
                    r.key(sym)
                r.transition(xy, desktop, lambda: r.tap(0xff0d), args.timeout)
            out.update(samples("open", opened))
            if args.cursor:
                a = (r.w//4+11, r.h//3+7)
                b = (3*r.w//4-13, 2*r.h//3-11)
                r.pointer(*a); time.sleep(.35)
                over = r.frame()
                r.pointer(*b); time.sleep(.35)
                away = r.frame()
                area = [(x,y) for y in range(a[1]-3,a[1]+29) for x in range(a[0]-3,a[0]+29)]
                def contrast(p):
                    return max(abs(u-v) for u,v in zip(over.getpixel(p), away.getpixel(p)))
                xy = max(area, key=contrast)
                require(contrast(xy) >= 32, "no high-contrast cursor pixel at calibration target")
                fg, bg = over.getpixel(xy), away.getpixel(xy)
                motion = []
                for i in range(args.repeats+1):
                    time.sleep(.19 + .017*(i%3))
                    ms = r.transition(xy, fg, lambda: r.pointer(*a), args.timeout)
                    motion.append(ms)
                    print(f"pointer-to-sprite {'first' if not i else 'warm'} {i}: {ms:.3f} ms", flush=True)
                    r.transition(xy, bg, lambda: r.pointer(*b), args.timeout)
                out.update(cursor_from=b, cursor_to=a, cursor_probe=xy,
                           cursor_fg=fg, cursor_bg=bg, **samples("cursor", motion))
            out["mode_verified"] = verified_mode((vm/"serial.log").read_text(errors="replace"),
                                                 out["direct_requested"], args.cursor)
            return out


def main():
    p = argparse.ArgumentParser(description=__doc__, epilog=(
        "Use fresh identical idle VMs separately, differing only in virgl_direct. Needs Pillow. "
        "Terminal must be closed with empty input. Opens and exits it for every sample. "
        "Uses one pre-armed incremental request for a pixel, rearmed after unrelated updates. "
        "Host monotonic time: just before sending RFB input until BGRX bytes for the target "
        "pixel are read on loopback. Includes guest work, QEMU VNC refresh/encoding, transport "
        "and client scheduling; not physical display latency, GPU-only timing or FPS. "
        "A server may send larger raw rectangles than the requested 1x1 region."))
    p.add_argument("vm_dir", type=Path, help="already-running dedicated VM directory")
    p.add_argument("--display", required=True, type=int, help="dedicated loopback VNC display 10..99")
    p.add_argument("--repeats", type=int, default=9, help="warm samples in addition to one first sample")
    p.add_argument("--cursor", action="store_true", help="also measure an absolute pointer move on desktop")
    p.add_argument("--probe", nargs=2, type=int, metavar=("X","Y"), help="Terminal body pixel; default width/2-160,400")
    p.add_argument("--timeout", type=float, default=10, help="per update timeout in seconds")
    p.add_argument("--json", type=Path, metavar="NEW_FILE", help="save results to a new file")
    args = p.parse_args()
    if not (10 <= args.display <= 99 and 1 <= args.repeats <= 200 and 0 < args.timeout <= 120):
        p.error("use display 10..99, repeats 1..200 and timeout (0,120]")
    if args.json and (args.json.exists() or not args.json.parent.is_dir()):
        p.error("--json must be a new file in an existing directory")
    try:
        result = json.dumps(benchmark(args), indent=2)
        print(result)
        if args.json:
            with args.json.open("x") as f:
                f.write(result + "\n")
    except (OSError, ValueError, RuntimeError) as err:
        p.exit(1, f"FAIL: {err}\n")


if __name__ == "__main__":
    main()
