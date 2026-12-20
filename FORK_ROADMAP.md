# Fork Roadmap — darwinOS

Fork: `nullableee/DarwinOS` ← `iclou4/DarwinOS`
Pinned upstream commit: `efd16bde7a5fac45e9e1902e71a96c280edc1b19` (2026-10-31)

## Current state

This is a research/hobby OS tree (~1 GB, 188k files). The upstream tree contains a
large amount of imported XNU/BSD/LLVM/SDK sources plus a custom WindowServer /
AppKit-like layer. There is no prebuilt disk image, no Releases and no CI in the
upstream repository.

## Blockers before any real development

1. **No runnable artifact.** `README.md` shows a QEMU command with `disk.img`,
   but neither the image nor build artifacts are published. The first goal is
   to obtain an image from upstream or produce a reproducible one.
2. **Build is not reproducible.** `docs/DEVELOPMENT.md` references scripts under
   `/mnt/c/Users/antonov/AppData/Local/Temp/opencode/...`, which are not in the repo.
   `ISO/build.sh` is a FreeBSD/ravynOS live-CD script needing root, `mdconfig`,
   `zpool`, `makefs`, `mkuzip` and external `*.txz` packages.
   The root `Makefile` requires `bmake`, a ravynOS SDK/toolchain, `ld64`, etc.
3. **Provenance/licensing is unresolved.** Root `Makefile` still says
   `RAVYNOS BUILD SYSTEM`; `LEGAL.md` admits Cocoa runtime roots in GNUstep /
   Cocotron / ravynOS under LGPL 2.1+ / MIT / BSD. Upstream issue #1 asks for a
   component provenance table. Do not distribute builds until this is mapped.
4. **No tests / CI.** Any change is currently unverifiable.

## Phase 0 — make the fork honest and buildable

Progress (2026-12-17): added `PROVENANCE.md` (directory → upstream → license →
evidence) and `BUILDING.md` (actual build state and blockers); removed
machine-specific paths from `docs/DEVELOPMENT.md`; fixed and enabled the existing
Metal host harness (`Frameworks/Metal/tests/host_smoke.sh`) and added smoke CI.
Verified locally: the harness renders `frame0.ppm` / `frame1.ppm` without a VM.
Still open: confirm CI on a clean runner, publish an artifact, and start the
WindowServer host harness.

Progress (2026-12-20): Metal fallback renders a macOS-style window
(`Frameworks/Metal/tests/test_window.c` → `host_window.sh` → `build/window.ppm`):
rounded corners, titlebar, traffic lights, shadow, alpha blending, self-check,
and a new `metal-window` CI job. Fixed two renderer correctness bugs found while
doing this: the hard-coded textured-quad "accelerator" that bypassed UVs and
blending, and the "varying[0] is colour" fast path that bypassed the fragment
shader for textured pipelines; also eliminated the double-blended diagonal seam
between triangles of a strip. This is still an offscreen PPM, not WindowServer.

Progress (2026-12-20, later): added a real host window via SDL2
(`test_window.c -DUSE_SDL2`, `host_window_sdl.sh`): presentation goes through
`mtl_command_buffer_present()` → `mtl_set_present_handler()`, with Wayland/X11
and a headless `dummy` driver for CI. Confirmed on Wayland (180 frames) and X11
(60 frames). This is presentation only; `CoreServices/WindowServer` is still not
compiled or involved.

- [x] Add `PROVENANCE.md`: directory → upstream project → license → copyright notices.
- [x] Replace machine-specific paths in `docs/DEVELOPMENT.md` with repo-relative steps.
- [x] Add `BUILDING.md`: exact host OS, tool versions, commands, expected artifacts.
- [x] Add a minimal CI job (lint/compile of one self-contained component).
- [ ] Decide artifact strategy: publish `disk.img` / ISO to Releases or document
      how to obtain it from upstream.

## Phase 1 — develop one subsystem, not the whole OS

Pick `CoreServices/WindowServer` as the first target:

- [ ] Build a host-side harness (SDL framebuffer) so the compositor can be
      developed without booting the full OS.
      Partial progress: SDL2 host presentation of the Metal fallback works
      (`host_window_sdl.sh`); WindowServer sources are not yet built into it.
- [ ] Extract Mach IPC / RPC protocol into a separately testable module.
- [ ] Add unit tests for corner rasterization / dirty-rect handling.
- [ ] Only then integrate changes back into the full build.

## Phase 2 — contribute back or diverge

- Keep `upstream` pointing at `iclou4/DarwinOS`; rebase/morph carefully because
  upstream is maintained by one person and is inactive since 2026-10-31.
- If contributing upstream, first answer issue #1 with the provenance table.
- If diverging, state clearly in README what this fork changes and why.

## Local setup used for this fork

```bash
git remote -v
# origin   https://github.com/nullableee/DarwinOS.git
# upstream https://github.com/iclou4/DarwinOS.git
```
