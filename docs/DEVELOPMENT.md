# Руководство разработчика darwinOS (Архитектура и Сборка)

В этом документе описывается внутреннее устройство оконной подсистемы, ядра, инструментария сборки и отладки darwinOS.

> [!NOTE]
> Исторический тезис upstream о том, что все пользовательские компоненты созданы
> «с нуля методом чистой комнаты», требует уточнения: в `Frameworks/` есть явные
> следы Cocotron/GNUstep, а WindowServer собирается с GNUStep Objective-C runtime.
> Подробности и таблица происхождения — в [PROVENANCE.md](../PROVENANCE.md).
> Правовая информация upstream — в [LEGAL.md](../LEGAL.md).

---

## 1. Стек оконной подсистемы (SkyLight WindowServer)

Оконный сервер (`CoreServices/SkyLight/WindowServer.c`) функционирует как изолированный системный сервис Mach (`WINDOWSERVER_SVC_NAME`), регистрируемый в `bootstrap_port`.

### Ключевые компоненты:
1. **Обработка Mach RPC:**
   - Каждое окно AppKit регистрируется через сообщение `kWSWindowCreate`.
   - Поверхность окна (`w->surface`) размещается в разделяемой памяти POSIX (`shm_open`), что позволяет процессу приложения напрямую отрисовывать контент без лишних межпроцессных копирований памяти.
2. **Оконный композитор (Metal 2D Pipeline):**
   - Композитинг использует ускоренный Metal-пайплайн (`Frameworks/Metal/src/mtl_raster.c`) для текстурированных 2D-квадов.
   - Поддерживает scissor-rect обрезку, чтобы перерисовывать только изменившиеся участки экрана (dirty bounding box) при перетаскивании.
   - Скругление углов $R=16$ осуществляется с субпиксельным альфа-сглаживанием, сохраняя фоновые пиксели нижних окон.
3. **Подсистема курсоров:**
   - Векторные SVG-ресурсы скомпилированы в `cursor_data.h` в формате 32-битного BGRA.
   - Отрисовка курсора сопровождается сохранением подложки `g_under`, благодаря чему перемещение указателя мыши не требует перекомпозитинга всей сцены и выполняется с частотой более 1000 FPS.

---

## 2. Сборка ядра и подсистем (не воспроизведена)

### Необходимые инструменты (по Makefile и скриптам):
- `bmake` (синтаксис Makefile — FreeBSD/ravynOS), `cmake`, Python 3.8+, `zsh`.
- Кросс-компилятор Clang (`x86_64-apple-darwin*`) и линкер `ld64`.
- SDK `Developer/ravynOS.sdk` и toolchain `Developer/Default.xctoolchain`.
- Для ISO: root, ZFS (`zpool`, `zfs`), `mdconfig`, `makefs`, `mkuzip`.

### Исторический порядок сборки

Upstream-доки описывали четыре этапа, но ссылались на локальные скрипты автора,
которых **нет в репозитории**:

1. `rebuild_libmetal2.sh` — сборка `Metal.framework`.
2. `build_windowserver2.py` + `install_ws2_static.sh` — сборка WindowServer.
3. `build_thirdparty.py` — системные приложения (Chords, Installer).
4. `package_macos_system.py` + `deploy_metal.sh` — пакетирование в `disk.img`.

Абсолютные пути из временной папки автора на Windows удалены: они не
воспроизводимы. Актуальное состояние и проверенные шаги — в
[BUILDING.md](../BUILDING.md).

### Запуск в QEMU

[BUILDING.md](../BUILDING.md) описывает подготовку QEMU из сохранённых в дереве ядра и kext’ов. Проверенный запуск доходит до пользовательского SkyLight WindowServer. Статус сборки из исходников приведён там же.

---

## 3. Отладка и мониторинг

- **Kernel & Userland Logs:** Выводятся в последовательный порт QEMU `serial.log`.
- **Телеметрия производительности:**
  WindowServer периодически логирует длительность этапов композитинга:
  ```
  [USERLAND] comp_detail: setup=0.2ms commit=7.5ms cur=0.1ms total=7.8ms
  ```
- **Снятие скриншотов через QEMU Monitor:**
  ```bash
  # QEMU: -monitor unix:/tmp/qemu-monitor.sock,server,nowait
  echo 'screendump screenshot.ppm' | nc -U /tmp/qemu-monitor.sock
  ```
  Для TCP-монитора (порт 4444 из upstream-дока) вместо `nc -U` используйте
  `nc 127.0.0.1 4444`.

---

> [!NOTE]
> macOS, AppKit, Cocoa, IOKit, Metal являются товарными знаками Apple Inc. Проект darwinOS является независимым проектом с открытым исходным кодом в исследовательских целях (подробнее см. в [LEGAL.md](../LEGAL.md)).
