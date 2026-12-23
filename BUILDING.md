# Сборка и запуск DarwinOS

## Запуск в QEMU

Проверено на x86‑64 Linux с QEMU/TCG и OVMF. SkyLight WindowServer работает с программным рендерингом и framebuffer UEFI. По умолчанию QEMU запрашивает 1280×800. Для режима 1920×1200 задайте `DARWINOS_RESOLUTION=1920x1200` и соберите Recovery из текущего SkyLight, который масштабирует координаты мыши под размеры framebuffer. С пересобранным ApplePS2Controller курсор двигается, а `T` открывает встроенный терминал Recovery. Приложение Install darwinOS падает с `SIGABRT` при вызове `objc_alloc_init` для `NSAutoreleasePool`.

```bash
# С окном GTK и уже подготовленными файлами в build/qemu
QEMU_DISPLAY=gtk ./tools/boot/qemu.sh run

# Для запуска без окна или для доступа к монитору QEMU
./tools/boot/qemu.sh run
QEMU_MONITOR=stdio ./tools/boot/qemu.sh run
```

Для окна нужен модуль `gtk` в выводе `qemu-system-x86_64 -display help`. На Arch Linux его предоставляет пакет [qemu-ui-gtk](https://archlinux.org/packages/extra/x86_64/qemu-ui-gtk/). Скрипт также поддерживает локально распакованный модуль в `build/qemu-ui/root/usr/lib/qemu` и его библиотеки в `build/qemu-ui/root/usr/lib`. Версия модуля должна совпадать с версией QEMU.

В Wayland-сессии с доступным XWayland скрипт запускает GTK через X11 для работы захвата PS/2-мыши. В оконном режиме `Ctrl+Alt+G` освобождает ввод, а `Ctrl+Alt+F` переключает полноэкранный режим. Если окно удерживает ввод, выполните `./tools/boot/qemu.sh stop` из другого терминала с тем же `DARWINOS_VM_DIR`. Команда завершает QEMU через локальный монитор. Для неё нужен монитор по умолчанию, без переопределения `QEMU_MONITOR`.

Серийный лог пишется в `build/qemu/serial.log`. Строка `WindowServer: service com.darwinos.WindowServer ready` подтверждает запуск сервиса внутри гостя. В мониторе QEMU команда `screendump build/qemu/recovery.ppm` сохраняет кадр.

### Подготовка файлов VM

Нужны QEMU для x86‑64, пара файлов OVMF, GNU-EFI 4.x, GCC, GNU binutils, CMake, Git, `patch`, Python 3, `sfdisk`, `flock`, `mkfs.hfsplus` и работающий `plktool`. Проверены [Linux-инструментарий ravynOS `linux_tc_0.2`](https://github.com/ravynsoft/ravynos/releases/tag/linux_tc_0.2) и [OpenCFLite](https://github.com/gerickson/opencflite) с ABI `libCoreFoundation.so.635`. Если OpenCFLite установлен отдельно, укажите каталог его библиотек через `LD_LIBRARY_PATH` при запуске `prepare`.

```bash
GNU_EFI_DIR=/usr \
PLKTOOL=/path/to/Default.xctoolchain/usr/bin/plktool \
./tools/boot/qemu.sh prepare

./tools/boot/qemu.sh run
```

`GNU_EFI_DIR` должен содержать `include/efi` и `lib/crt0-efi-x86_64.o`, `lib/elf_x86_64_efi.lds`, `lib/libefi.a`, `lib/libgnuefi.a`. `PLKTOOL` и `MKFS_HFSPLUS` можно опустить, когда программы доступны через `PATH`. Если путь к OVMF отличается от стандартных в Arch Linux и Debian/Ubuntu, передайте `OVMF_CODE` и `OVMF_VARS` для одной версии прошивки.

`prepare` берёт зафиксированную ревизию [PureDarwin xnu-loader](https://github.com/PureDarwin/xnu-loader/tree/8295cd89c184785896d007d0554b398d22d8e32f), применяет [патч для DarwinOS](tools/boot/xnu-loader.patch) и собирает EFI-приложение. Для работы без загрузки исходников укажите `XNU_LOADER_SRC` с локальной копией, содержащей нужный коммит. Патч сохраняет 64-битный режим EFI при входе в XNU, размещает загрузочные структуры выше kernelcache и передаёт ACPI RSDP в формате, который читает драйвер из этого дерева.

`plktool` предварительно линкует **хранящиеся в Git** ядро `Kernel/xnu/sym/kernel`, `System.kext` и драйверы из `Kernel/Extensions`. QEMU загружает результат с виртуального EFI-диска. Корневой HFS+ том создаётся в `build/qemu/root.img` без loop-устройств и root-доступа. При старте ядро распаковывает на него встроенную пользовательскую систему, затем `mtlinit` запускает WindowServer как PID 1.

`prepare` переиспользует существующий корневой образ. Для независимой VM задайте новый `DARWINOS_VM_DIR` в обеих командах.

### Пересборка драйвера мыши для Recovery

Перед `prepare` можно собрать исправленный ApplePS2Controller:

```bash
./tools/boot/build_ps2_kext.sh
```

Скрипт использует `clang++`, `ld64` и SDK из путей `bmake`. Можно задать `DARWINOS_TOOLCHAIN`, `DARWINOS_SDKROOT` и `DARWINOS_LD64` явно. На Arch для линковки проверен `ld64` из релиза ravynOS `linux_tc_0.2`. Локально собранный `ld64` с GCC 16 упал на проверке границ `std::vector`. `prepare` берёт свежий драйвер из каталога VM, если он там есть. Сохранённый в Git драйвер оставляет PS/2-мышь выключенной на этом пути загрузки.

### Сборка Recovery из текущего SkyLight

`DARWINOS_RECOVERY=1` при запуске `prepare` собирает C-версию SkyLight и программный Metal с теми же библиотеками, которые загружает гость. Скрипт обновляет архив Recovery в копии ядра и затем передаёт эту копию в `plktool`. В архиве для разработки место старого установщика занимает новый WindowServer. Для проверки используйте отдельный `DARWINOS_VM_DIR`.

`DARWINOS_DATA_DISK=/path/to/data.img` при `run` подключает отдельный raw-образ как второй SATA-диск. Disk Utility показывает устройства и разделы из `/dev`. **Mount** открывает HFS+ раздел в режиме чтения, **Unmount** отключает том, а **View → Rescan Devices** обновляет список. Команда `diskutil list` во встроенном терминале показывает те же устройства. Форматирование, изменение таблицы разделов и установка системы пока недоступны.

```bash
DARWINOS_VM_DIR="$PWD/build/qemu-disk" DARWINOS_RECOVERY=1 ./tools/boot/qemu.sh prepare
DARWINOS_VM_DIR="$PWD/build/qemu-disk" DARWINOS_DATA_DISK=/path/to/data.img \
QEMU_DISPLAY=gtk ./tools/boot/qemu.sh run
```

### Тестовые диски GPT

`make_test_disk.sh` создаёт новый raw-образ с разделом EFI/FAT32 на 128 МиБ и томом HFS+ на 1 ГиБ. Нужны `mtools`, `sfdisk` и `mkfs.hfsplus`. С одним аргументом скрипт создаёт пустые файловые системы для тестов Disk Utility. Если передать каталог подготовленной VM, скрипт также помещает загрузчик, ядро и `boot-args.txt` с UUID HFS+ раздела в EFI. При загрузке ядро распаковывает встроенный Recovery на HFS+ том.

```bash
./tools/boot/make_test_disk.sh build/qemu-disk/gpt-test.img
./tools/boot/make_test_disk.sh build/qemu-disk/boot-test.img build/qemu-disk

DARWINOS_VM_DIR="$PWD/build/qemu-target" DARWINOS_RESOLUTION=1920x1200 \
DARWINOS_DATA_DISK="$PWD/build/qemu-disk/gpt-test.img" QEMU_DISPLAY=gtk \
./tools/boot/qemu.sh run-target "$PWD/build/qemu-disk/boot-test.img"
```

### Проверка очереди VirtIO-GPU

`relink_xnu.py` перелинковывает сохранённые в репозитории объекты x86‑64 RELEASE с текущим `kern_metal_bringup.c`. Скрипт также собирает объект firehose и переносит архив Recovery из сохранённого ядра. Это позволяет проверять изменения графического транспорта до полной сборки XNU. Для линковки можно указать те же `DARWINOS_TOOLCHAIN`, `DARWINOS_SDKROOT` и `DARWINOS_LD64`, что и для сборки Recovery.

```bash
mkdir -p build/qemu-gpu
python3 tools/boot/relink_xnu.py build/qemu-gpu/kernel
DARWINOS_VM_DIR="$PWD/build/qemu-gpu" DARWINOS_RECOVERY=1 \
DARWINOS_KERNEL="$PWD/build/qemu-gpu/kernel" ./tools/boot/qemu.sh prepare
DARWINOS_VM_DIR="$PWD/build/qemu-gpu" DARWINOS_VIRTIO_GPU=1 ./tools/boot/qemu.sh run
```

`prepare` использует зависимости из раздела подготовки VM. `DARWINOS_VIRTIO_GPU=1` добавляет второе видеоустройство `virtio-gpu-pci`, сохраняя загрузочный VGA. Если устройство поставляется отдельным модулем QEMU, установите модуль для той же версии QEMU или укажите его каталог через `QEMU_MODULE_DIR`. `QEMU_ACCEL=kvm` можно задать при наличии `/dev/kvm`.

Успешный `GET_DISPLAY_INFO` пишет `command=0x0100 response=0x1101 used_idx=1 length=408` в `serial.log`. При запуске с `DARWINOS_VIRTIO_GPU=1` ядро сбрасывает тестовую очередь после ответа.

Для вывода тестового рисунка 640×480 установите `DARWINOS_VIRTIO_SCANOUT=1` при запуске `qemu.sh run`. Если используется `run-target`, задайте эту переменную и при создании образа через `make_test_disk.sh`, чтобы записать `virtio_scanout=1` в `boot-args.txt`. Recovery остаётся на экране VGA/GOP. Для снимка отдельного экрана запустите QEMU с `QEMU_MONITOR=stdio` и выполните в мониторе:

```text
screendump /tmp/virtio.ppm darwinos-virtio-gpu 0
```

Чтобы выводить реальные кадры Recovery, задайте `DARWINOS_VIRTIO_SKYLIGHT=1` при `qemu.sh run`. Для `run-target` задайте эту же переменную при создании образа через `make_test_disk.sh` и при запуске. Режим требует перелинкованного ядра и `DARWINOS_RECOVERY=1` при сборке. VirtIO использует разрешение экрана GOP. SkyLight подаёт полные кадры при перерисовке, а при движении курсора передаёт ограничивающий прямоугольник. Вывод GOP работает параллельно, композитинг выполняется на CPU.

### Проверка композитинга VirGL

`DARWINOS_VIRGL_TEST=1` добавляет `virtio-gpu-gl-pci` и включает тест при загрузке перелинкованного ядра. Для `run-target` задайте переменную и при создании образа. Нужны модули VirtIO GPU GL и EGL Headless для установленной версии QEMU, `virglrenderer` и доступ к DRM render node. При необходимости укажите его через `QEMU_DISPLAY=egl-headless,rendernode=/dev/dri/renderD128`.

Тест загружает две текстуры и сравнивает два результата с CPU-эталоном. Сначала он накладывает непрозрачный прямоугольник через VirGL `BLIT`. Затем рисует текстурированный прямоугольник через шейдеры и blend state для альфы 0, 128 и 255. Успех подтверждают строки `VirGL composite matches all 1024 CPU reference pixels` и `VirGL alpha draw matches 1024 CPU reference pixels`. Recovery продолжает работать через GOP. Обычный вывод SkyLight через VirtIO 2D запускается без `DARWINOS_VIRGL_TEST`.

### Реальные кадры SkyLight через VirGL

`DARWINOS_VIRGL_SKYLIGHT=1` включает отдельные текстуры фона и курсора. SkyLight передаёт CPU-композит, спрайт и сохранённую подложку курсора; ядро восстанавливает фон без курсора, GPU копирует повреждённую область и накладывает курсор через шейдер с alpha blending. Растеризация интерфейса остаётся на CPU; GPU дополнительно умеет компоновать отдельно экспортируемую поверхность Terminal (см. ниже). GOP продолжает выводить программный эталон. Для частичных обновлений используется BLIT 1:1 с линейным фильтром: он обходит путь `glCopyImageSubData` в virglrenderer, который не учитывает `Y_0_TOP` у прямоугольников.

В режиме `DARWINOS_VIRGL_READBACK=1` ядро дополнительно делает readback каждого кадра. Подготовьте новый образ из VM с перелинкованным ядром и Recovery, задав обе переменные (для `run-target` гостевые boot-args сохраняются в самом образе):

```bash
DARWINOS_VIRGL_SKYLIGHT=1 DARWINOS_VIRGL_READBACK=1 \
./tools/boot/make_test_disk.sh build/qemu-gpu/live-test.img build/qemu-gpu

DARWINOS_VM_DIR="$PWD/build/qemu-gpu/live" DARWINOS_VIRGL_SKYLIGHT=1 \
QEMU_ACCEL=kvm QEMU_DISPLAY=egl-headless,rendernode=/dev/dri/renderD128 \
DARWINOS_RESOLUTION=1920x1200 ./tools/boot/qemu.sh run-target "$PWD/build/qemu-gpu/live-test.img"
```

Если GTK/OpenGL падает с `eglCreateWindowSurface failed` (например, в XWayland), выводите настоящий VirtIO-GPU scanout через локальное VNC-окно. К предыдущей команде запуска с `QEMU_DISPLAY=egl-headless,rendernode=/dev/dri/renderD128` добавьте `QEMU_VNC_DISPLAY=9`; в другом терминале откройте `gvncviewer 127.0.0.1:9`. Скрипт слушает только loopback, порт 5909, и выбирает именно `darwinos-virtio-gpu`, а не VGA/GOP. Допустимы номера 0–99; для занятого порта выберите другой номер и укажите его же в VNC-клиенте. Внешний доступ к этому VNC не предоставляется. Эта комбинация проверена на Arch Linux/Wayland с гостем 1920×1200.

### Абсолютная мышь при запуске через VNC

При использовании новой сборки ядра и SkyLight добавьте к запуску `DARWINOS_VIRTIO_TABLET=1` (опция применяется к `run` и `run-target`, без изменения boot-args). Она добавляет `virtio-tablet-pci` с современным PCI-транспортом. Recovery опрашивает очередь VirtIO Input, получает реальные диапазоны ABS_X/Y из конфигурации устройства и принимает координаты с точностью экранного пикселя, независимо от старой сетки PS/2 1280×800. События SYN_REPORT объединяют координаты и кнопки; быстрые переходы кнопок не сливаются. PS/2-клавиатура работает по прежнему каналу, а если планшет отсутствует или инициализация не удалась, остаётся PS/2-мышь. Не включайте опцию со старым образом без драйвера.

Для `gvncviewer` можно выбрать масштаб, сохраняющий пропорции окна, например `gvncviewer --zoom=75 127.0.0.1:9` при гостевых 1920×1200. В отличие от прежнего относительного PS/2-пути, VNC теперь использует абсолютные координаты гостевого дисплея. Устройство подтверждается строкой `VirtIO input: absolute tablet ready ...`; для диагностики SkyLight сообщает диапазоны и первые события позиции/кнопок.

Для проверки на выделенной чистой VM с включённым планшетом, локальным VNC и без открытого просмотрщика:

```bash
python3 -B tools/boot/verify_absolute_pointer.py build/qemu-gpu/live --display 9
```

Тест посылает настоящие RFB-события абсолютной позиции, проверяет координаты у углов и в центре, быстрые нажатия и отпускания всех трёх кнопок, перетаскивание и закрытие Terminal и сравнивает VNC-кадры с GOP. Флаг `--legacy-ps2` предназначен для отдельного запуска без `DARWINOS_VIRTIO_TABLET=1` и проверяет резервный относительный ввод. Тест должен использовать только свой VNC-сервер/VM, не работающую пользовательскую сессию.

На проверенной сборке VNC передал углы, центр, точки около краёв и произвольные координаты без ошибки (0 пикселей) при 1920×1200 и 1280×800. Все три быстрые пары press/release, переданные одним RFB-запросом, доставлены в порядке; перетаскивание и закрытие Terminal работают, по шесть полных пар VNC/GOP совпали без единого отличия на каждом разрешении. RFB не объявлял вторую видимую форму курсора. Отдельная загрузка 1920×1200 без планшета подтвердила относительное движение PS/2 (обе пары кадров совпали).


В другом терминале, пока тестовая VM работает и терминал Recovery ещё закрыт, запустите (требуется Python Pillow):

```bash
python3 tools/boot/verify_virgl_live.py build/qemu-gpu/live --corners --save
```

Тест проверяет попиксельно весь RGB-кадр относительно GOP после загрузки, перемещения курсора, всех четырёх углов с частичным клиппингом и открытия Terminal. Допуск аппаратного округления — 1 на канал. На проверенной сборке (1920×1200) все 11 кадров совпали без единого отличия; отдельный тест VirGL с несимметричной по Y текстурой также подтвердил 1024 из 1024 пикселей для BLIT и alpha draw (максимальная ошибка 0). Отдельно проверены отказ VirGL на устройстве без GL (GOP, курсор и Terminal работают) и обычный режим VirtIO 2D (все три кадра совпали с GOP). Readback предназначен только для диагностики, для замеров скорости его следует выключать. После теста остановите выделенную VM через `DARWINOS_VM_DIR="$PWD/build/qemu-gpu/live" ./tools/boot/qemu.sh stop`.

### Композиция окна Terminal на VirGL

В режиме Recovery отдельная поверхность `g_term_window_pixels` (реальные текст, декорации, тень и текстовый курсор) может быть передана в ядро через расширенный вызов framebuffer 535, selector 8. GPU восстанавливает подложку, рисует окно с source-over и затем курсор мыши. Текстура кэшируется по поколению содержимого и не загружается заново при одном лишь перемещении окна. Селектор 7 и полный программный кадр сохранены: при неподдерживаемом ABI, слишком большом окне, наложении меню/других панелей или иных неподходящих условиях используется обычный путь. Это пока проверка композиции одной настоящей поверхности, а не аппаратная растеризация приложений или всего WindowServer.

На свежей выделенной VM с `DARWINOS_VIRGL_READBACK=1`, закрытым Terminal и разрешением 1920×1200:

```bash
python3 -B tools/boot/verify_virgl_window.py build/qemu-gpu/live --save
```

Проверка требует запись `window=terminal layer_rect=...` в журнале того самого кадра, а не только визуальное совпадение, и проверяет открытие, перемещение и перекрытие курсором, ввод текста, перетаскивание и освобождение старой области, закрытие окна. GOP остаётся независимым CPU-эталоном. После теста VM нужно остановить; следующий тест запускать на новом образе.

Для замера времени создайте новый образ с `DARWINOS_VIRGL_SKYLIGHT=1`, но без `DARWINOS_VIRGL_READBACK`. Сравнивайте на той же машине KVM, разрешении и окружении QEMU с GOP-образом без boot-аргумента `virgl_skylight=1`; запускайте VM последовательно. С готовой VM, когда Terminal закрыт:

```bash
python3 -B tools/boot/measure_recovery_latency.py build/qemu-gpu/live --repeats 9 --json build/qemu-gpu/live/timing.json
```

Замер отсчитывает хостовое время от HMP-инъекции T до изменения пикселя в GOP VRAM (поллинг 2 мс), а не задержку физического монитора или FPS. Гостевой таймер композиции отдельно не калиброван. При зеркальном CPU/GOP-выводе программная отрисовка окна сохраняется и отправка кадра GPU добавляет работу; это не замер GPU-only режима. Успешная первая отрисовка окна даже без readback подтверждается строкой `SkyLight VirGL Terminal layer active layer_rect=...`.

Проверка 1920×1200: все 9 полноэкранных кадров при открытии Terminal, движении курсора, перетаскивании, вводе и закрытии совпали по RGB с GOP (максимальная ошибка 0). Сопоставимый последовательный замер на Arch Linux, KVM, EGL headless (один холодный + девять тёплых открытий, readback выключен):

| Режим | Медиана тёплого открытия, мс | Минимум–максимум, мс |
| --- | ---: | ---: |
| GOP (текущая сборка) | 17,8 | 9,8–24,0 |
| VirGL с отдельным окном Terminal + зеркальный GOP | 31,8 | 22,4–41,9 |
| VirGL только с отдельным курсором (предыдущая сборка) | 28,4 | 18,7–32,4 |

Текущий диагностический путь медленнее GOP; это подтверждение корректного GPU-композитинга реального окна, а не выигрыш в производительности. Следующий шаг — GPU-first вывод без дублирующей CPU-композиции и без копирования полного фона на каждый ввод, с отдельной проверкой CPU-резерва.

### Экспериментальный GPU-first вывод

`DARWINOS_VIRGL_SKYLIGHT=1 DARWINOS_VIRGL_DIRECT=1` задаёт `virgl_skylight=1 virgl_direct=1` в гостевых boot-args. При `run-target` создайте новый образ с этими переменными; одного изменения переменных при запуске старого образа недостаточно. WindowServer запрашивает поддержку у ядра (selector 10), затем отправляет чистый CPU-фон, отдельную поверхность Terminal и спрайт курсора через selector 9. Успешный прямой вывод не выполняет CPU-blend этих слоёв и зеркальный GOP present. При движении только курсора ранее загруженная GPU-основа переиспользуется без CPU-copy и transfer-to-host; изменения сцены требуют обновления основы. Растеризация виджетов и содержимого Terminal по-прежнему выполняется на CPU. Режим выключен по умолчанию, обычный VirGL с независимым GOP остаётся эталоном.

Используйте EGL-headless + VNC именно на VirtIO-GPU (например `QEMU_VNC_DISPLAY=9`) и при необходимости абсолютный ввод `DARWINOS_VIRTIO_TABLET=1`. GOP на успешном GPU-first намеренно не обновляется. При отказе direct WindowServer выключает его и заново строит полный программный кадр; если сам GPU больше не доступен, восстановленный вывод находится на VGA/GOP, а не обязательно на VirGL VNC. Диагностические строки `SkyLight VirGL GPU-first frame ready`, `SkyLight VirGL GPU-first retained base` и `SkyLight: VirGL direct active (no GOP mirror)` подтверждают режим. Для проверки восстановления на отдельной VM можно задать при создании direct-образа `DARWINOS_VIRGL_DIRECT_TEST_FAIL_AFTER=3`; это одноразовый искусственный отказ до DMA, не симуляция физической поломки GPU.

Для сравнения изображения используйте свежие отдельные зеркальный и direct-образы с одинаковым разрешением, KVM, VirtIO Tablet и EGL/VNC. Запускайте по очереди, `REF` — ещё не существующий каталог с эталонными снимками:

```bash
python3 -B tools/boot/verify_gpu_first.py "$MIRROR_VM" --display 74 --save-reference "$REF"
python3 -B tools/boot/verify_gpu_first.py "$DIRECT_VM" --display 75 --compare-reference "$REF"
```

Скрипт сохраняет независимый VNC/GOP-эталон зеркального режима, затем сравнивает с ним реальный VirGL-вывод другой VM, не читая её намеренно устаревший GOP. Для измерения задержки используйте свежие VM без readback, один и тот же вывод и ввод, например:

```bash
python3 -B tools/boot/measure_virgl_vnc_latency.py "$DIRECT_VM" --display 75 --repeats 9 --cursor
```

Время измеряется на хосте от RFB-события до получения изменившегося пикселя реального VNC-кадра (1×1 incremental request), включая задержки фронтенда/QEMU/VNC; это не физическая задержка монитора и не чистое время GPU. Сравнивать следует именно direct и зеркальный VirGL, а не прежний GOP-поллинг.

Проверка 1920×1200 после исправления кэша Disk Utility: 12 из 12 зеркальных VNC-кадров совпали с GOP, затем все 12 прямых VNC-кадров совпали с независимым зеркальным запуском (максимальная ошибка RGB 0, без исключённых пикселей). Кадры включают запуск, открытие и повторное открытие Terminal, движение курсора над окном, перетаскивание, ввод текста и закрытие. До исправления кэша повторное смешивание полупрозрачных краёв Disk Utility на старом буфере давало расхождение до двух уровней канала; очистка текстуры перед повторной растеризацией устранила его. Отдельная проверка искусственного отказа после активного GPU-first показала восстановление полного программного кадра: шесть пар VNC/GOP совпали попиксельно. Это проверка восстановления после отклонения кадра, не отказа аппаратуры.

Замер финальных образов на том же хосте (1920×1200, KVM/EGL/VirtIO Tablet, readback выключен, по одному холодному и девяти тёплым событиям):

| Время до пикселя реального VNC | VirGL зеркальный, медиана (диапазон), мс | GPU-first, медиана (диапазон), мс |
| --- | ---: | ---: |
| Открытие Terminal | 46,803 (32,872–50,752) | 46,015 (18,330–50,874) |
| Движение курсора | 19,826 (15,763–32,959) | 19,843 (15,697–32,958) |

На этом малом VNC-замере заметный выигрыш в задержке не подтверждён: разброс перекрывается, фронтенд и обновление VNC ограничивают методику. При этом прямой путь действительно исключает зеркальное GOP-копирование (9 216 000 байт на полном кадре BGRA 1920×1200), CPU-blend экспортированных слоёв и передачу CPU-фона на cursor-only present; это подтверждено журналом режима. Следующий шаг — кэширование основы и отдельные повреждения поверхностей при изменении/перетаскивании окна вместо полного пересоздания сцены.





## Сборка из исходников

Полная сборка из чистого клона пока не проверена. Первая попытка на Arch Linux с частично собранным toolchain в `../build` остановилась в `bmake -j6 Kernel`. `xcrun` находит SDK, но ищет toolchain в `Developer/Toolchains`, тогда как сборка поместила его внутрь платформы. `libfirehose_kernel` также требует архивы `libplatform` и `libkernel`, а цель сборки `compiler_rt` через `Libraries all` дошла до линковки libc++ без `libSystem`. Шаги сборки ядра и подготовки SDK сейчас пересекаются.

| Каталог | Роль в дереве |
| --- | --- |
| `Developer/` | Хостовый LLVM/clang, cctools, `xcbuild`, SDK, инструменты сборки Mach‑O. |
| `Kernel/` | XNU 19.6, IOKit и kext’ы. Здесь находятся исходники и сохранённые результаты прошлой сборки. |
| `Libraries/`, `BSD/`, `GNU/` | `dyld`, `libSystem`, Objective‑C runtime, утилиты и исходники `launchd`. |
| `Frameworks/`, `PrivateFrameworks/` | Cocoa, AppKit, Foundation, CoreGraphics, Metal и сопутствующие библиотеки. |
| `CoreServices/`, `SysApps/`, `SystemLibrary/` | Две реализации оконного сервера, приложения, системные ресурсы и настройки. Загруженный payload содержит C-реализацию из `CoreServices/SkyLight`. |
| `ISO/`, `installravynos/`, `tools/build.sh` | Унаследованные сценарии установки и упаковки. ISO использует FreeBSD loader, UFS и ZFS. Подготовка QEMU выше использует UEFI, XNU и HFS+. |

`make` верхнего уровня должен быть BSD make (`bmake` в Linux). Команда сборки дерева в текущем Makefile — `bmake world`. В `tools/build.sh` остались ссылки на `version.txt`, `Makefile.ravynOS` и цели, которых в корневом Makefile нет. Сведения о происхождении компонентов собраны в [PROVENANCE.md](PROVENANCE.md).

## Отдельные проверки Metal на хосте

```bash
./Frameworks/Metal/tests/host_smoke.sh
./Frameworks/Metal/tests/host_window.sh
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  ./Frameworks/Metal/tests/host_window_sdl.sh --frames 3
```

Для SDL-проверки требуется SDL2. Эти тесты запускают программный рендерер Metal на хосте и используются в CI. Для проверки Mach IPC и WindowServer внутри XNU используется загрузка QEMU выше.
