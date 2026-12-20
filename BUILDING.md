# BUILDING.md — честное состояние сборки darwinOS (fork)

> Статус: **сборка не воспроизводима из чистого клона**. Документ фиксирует то,
> что реально есть в репозитории, и то, чего в нём нет. Не подавайте команды ниже
> как гарантированно рабочие, пока Phase 0 из `FORK_ROADMAP.md` не завершён.

## 1. Что есть в репозитории

- Корневой `Makefile` написан под **bmake** (синтаксис `.if`, `.CURDIR`, `:tA`),
  а не под GNU make. Единственный верхний target — `world`:
  ```make
  world: version Developer Kernel Libraries/libfirehose_kernel Libraries BSD
  ```
  Результат собирается в `../build` (`ROOT_BINARY_DIR = ${ROOT_SOURCE_DIR}/../build`).
- `BSD/share/mk/` — большая система make-файлов, унаследованная от FreeBSD/ravynOS.
- `Developer/Default.xctoolchain/` — исходники LLVM/clang и вспомогательных инструментов.
- `Developer/ravynOS.sdk/`, `Developer/ravynOS.platform/` — исходники SDK/platform.
- `CoreServices/WindowServer/Makefile` собирает WindowServer через `rvn.app.mk`,
  `SYSROOT=--sysroot=${RAVYN_SDKROOT} -B${TOOLS}`, Objective-C ARC и библиотеки
  AppKit/Foundation/CoreGraphics/Onyx2D.
- `ISO/build.sh` — FreeBSD-скрипт сборки live-CD: требует root, `mdconfig`,
  `zpool`, `makefs`, `mkuzip`, пакеты `base.txz`, `kernel.txz`, `ravynOS.txz`.

## 2. Чего НЕТ (главные блокеры)

| Отсутствует | Где ожидалось | Комментарий |
|---|---|---|
| `disk.img` / готовый образ | `README.md` (QEMU quick start) | Нет ни в репозитории, ни в Releases. Запустить «как в README» нельзя. |
| `/mnt/c/Users/antonov/AppData/Local/Temp/opencode/*.sh` | `docs/DEVELOPMENT.md` | Скрипты сборки Metal/WindowServer/App/пакетирования есть только на машине автора. |
| `version.txt` | `tools/build.sh`, `ISO/build.sh` | Файла в корне нет. |
| `Makefile.ravynOS` | `tools/build.sh` (target `system`) | В репозитории отсутствует. |
| `share/mk/*` в корне | `tools/build.sh` | Есть только `BSD/share/mk`. |
| `buildworld`, `buildkernel`, `kext`, `prelink` targets | `tools/build.sh` | В корневом `Makefile` их нет; только `world`. Скрипт устарел. |
| CI workflows | `.github/workflows` | В форке добавлен `smoke.yml`: хост-проверки Metal (`host_smoke.sh`, `host_window.sh`, headless SDL-презентация) и `DMIHelper`. Полная сборка ОС не проверяется. |

## 3. Ожидаемое окружение (по Makefile и скриптам)

Для FULL build (не проверено на чистой машине):

- **Хост:** FreeBSD предпочтительнее (для ISO/ZFS-части); Linux — только с оговорками.
- `bmake` (на FreeBSD `make`), `cmake`, `ninja` или `gmake`, Python 3.8+, `zsh`.
- Clang/LLVM + `ld64`/`lld`, способные таргетить `x86_64-apple-darwin*`.
- SDK из `Developer/ravynOS.sdk` и toolchain из `Developer/Default.xctoolchain`.
- Для ISO: root, ZFS (`zpool`, `zfs`), `mdconfig`, `makefs`, `mkuzip`, `tar` с xz.
- Для запуска: `qemu-system-x86_64`, OVMF (`OVMF_CODE_4M.fd`, `OVMF_VARS.fd`), 8 ГБ RAM.

Локально на этой машине (`Arch Linux`) на момент написания **нет** `bmake` и QEMU,
поэтому полная сборка не запускалась.

## 4. Что можно сделать уже сейчас

### 4.1 Проверить, что дерево цело

```bash
cd /home/spotlight/DarwinOS-fork
git status --short --branch
git fsck --no-dangling
```

### 4.2 Посмотреть синтаксис верхнего уровня (потребуется bmake)

```bash
bmake -n world
```

> Ожидаемый результат сейчас: ошибки из-за отсутствующих external toolchain/SDK
> или неверного `MACHINE`. Это нормально и является частью Phase 0.

### 4.3 Разработка компонентов без загрузки OC (рекомендуемый путь)

Phase 1 `FORK_ROADMAP.md` предполагает хост-стенд для WindowServer. Он не требует
ни XNU, ни ZFS, ни ISO и позволяет итеративно править
`CoreServices/WindowServer/*.m`, `Frameworks/Metal/src/mtl_raster.c`.

Проверенные хост-команды (Linux, только `cc` + `libm` + `libdl`):

```bash
# Сцена с текстурами, blending, depth, линиями и точками -> build/frames/frame{0,1}.ppm
./Frameworks/Metal/tests/host_smoke.sh

# Окно в стиле macOS через программный Metal fallback -> build/window.ppm
./Frameworks/Metal/tests/host_window.sh
```

`host_window.sh` собирает `test_window.c` + `mtl_raster.c` + `mtl_core.c` +
`mtl_command.c`, рисует текстурированный quad с alpha blending (скруглённые
углы, titlebar, traffic lights, тень) в `1280x800` BGRA8 и сам проверяет, что
центр кадра — окно, а угол — фон. Это offscreen-рендер в PPM, без VM, XNU,
Mach IPC и композитора.

### 4.4 Настоящее окно на хосте через SDL2 (опционально)

`host_window_sdl.sh` собирает тот же `test_window.c` с `-DUSE_SDL2`, открывает
обычное окно рабочего стола (Wayland или X11) и показывает кадры, которые
программный Metal-фоллбэк отдаёт через `mtl_command_buffer_present()` →
`mtl_set_present_handler()`. Это хост-оболочка презентации, а не
`CoreServices/WindowServer`: XNU, Mach IPC и системный композитор не
участвуют. SDL2 в репозиторий не вендорится, нужен системный пакет
(`libsdl2-dev` в Debian/Ubuntu, `sdl2` в Arch/Homebrew; лицензия zlib).

```bash
# Открыть окно (ESC или Q — выход; анимация «плавающего» окна включена)
./Frameworks/Metal/tests/host_window_sdl.sh

# Без анимации / автоматический выход после N кадров
./Frameworks/Metal/tests/host_window_sdl.sh --static
./Frameworks/Metal/tests/host_window_sdl.sh --frames 180

# Headless-проверка для CI (драйвер dummy, реального дисплея не нужно)
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  ./Frameworks/Metal/tests/host_window_sdl.sh --frames 3

# Offscreen PPM через ту же SDL-сборку
./Frameworks/Metal/tests/host_window_sdl.sh --ppm /tmp/window.ppm
```

Проверено локально (2026-12-20): драйверы `wayland` (1280x800, 180 кадров),
`x11` (1280x800, 60 кадров) и `dummy` (819x511, 3 кадра); `--ppm` даёт
побайтово тот же файл, что и `host_window.sh`. Сборка с `-Wall -Wextra`
предупреждений в `test_window.c` не даёт.

## 5. Запуск в QEMU — только если есть образ

Команда из `README.md`, адаптированная для Linux:

```bash
qemu-system-x86_64 \
  -name darwinOS \
  -m 8G -machine q35 -cpu Penryn -smp 4,cores=4,sockets=1 \
  -accel tcg,thread=single,tb-size=1024 \
  -drive if=pflash,format=raw,file=/usr/share/OVMF/OVMF_CODE_4M.fd,readonly=on \
  -drive if=pflash,format=raw,file=OVMF_VARS.fd \
  -drive if=ide,id=disk0,file=disk.img,format=raw \
  -device virtio-rng-pci,rng=rng0 \
  -device virtio-vga,xres=1280,yres=800 \
  -serial file:serial.log \
  -display sdl
```

Проверка логов и скриншота:

```bash
tail -f serial.log
echo 'screendump screenshot.ppm' | nc -U /tmp/qemu-monitor.sock
```

(В README показан PowerShell-вариант через TCP:4444; на Linux удобнее `-monitor unix:/tmp/qemu-monitor.sock,server,nowait`.)

## 6. Definition of done для Phase 0

- [x] `docs/DEVELOPMENT.md` больше не содержит `/mnt/c/Users/...`.
- [x] `BUILDING.md` содержит реально проверенную команду сборки хотя бы одного компонента.
- [x] `PROVENANCE.md` описывает происхождение каталогов.
- [x] CI выполняет эти команды на чистом checkout.
- [ ] Артефакт (или инструкция, где взять `disk.img`) опубликован в Releases.
