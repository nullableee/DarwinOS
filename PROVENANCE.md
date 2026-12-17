# PROVENANCE.md — происхождение компонентов darwinOS (fork)

> Черновик статического аудита, выполненного для fork `nullableee/DarwinOS`.
> Не является юридической консультацией. Основан на содержимом репозитория
> на коммите `efd16bde7a5fac45e9e1902e71a96c280edc1b19` (2026-10-31).
> Цель — закрыть upstream issue [#1](https://github.com/iclou4/DarwinOS/issues/1)
> и дать основу для честного `LEGAL.md`.

## 1. Главный вывод

Репозиторий **нельзя** честно описать формулой «APSL 2.0 + MIT» (`README.md:119`,
`LICENSE`). В дереве присутствуют APSL-1.1/2.0, BSD-2/3-Clause, ISC, zlib,
Apache-2.0 (в т.ч. `WITH LLVM-Exception`), LGPL-2.0/2.1, **GPLv2 и GPLv3**,
**CDDL-1.0**, NCSA, Unicode-3.0, CC BY 4.0 / CC0 и public domain.

Утверждение `README.md:9`, `LEGAL.md:36-38` и `docs/DEVELOPMENT.md:6` о том, что
WindowServer / Metal / AppKit «созданы с нуля методом чистой комнаты», опровергается
как минимум для framework-слоя: `Frameworks/AppKit/Info.plist:12` содержит
`org.cocotron.AppKit`, `Frameworks/Onyx2D/O2PDFContext.m:62` — `THE COCOTRON`,
а `CoreServices/WindowServer/Makefile:79` собирает код с `-fobjc-runtime=gnustep-2.0`.

Ядро, библиотеки и toolchain вообще не заявляются как clean-room: для них есть
`_PROVENANCE`-файлы с прямым указанием импорта Apple/PureDarwin/LLVM.

## 2. Таблица происхождения

| Путь | Вероятный upstream | Лицензии (по файлам) | Доказательства | Уверенность |
|---|---|---|---|---|
| `Kernel/` | Apple XNU `rel/macOS-12`, PureDarwin, kexts | APSL-2.0, APSL-1.1 | `Kernel/_PROVENANCE:1-18`; `Kernel/xnu/osfmk/mach/mach_types.h:3-6` (`@APPLE_OSREFERENCE_LICENSE_HEADER_START@`) | Высокая |
| `Libraries/` | Apple `distribution-macOS rel/macOS-12`, `dyld-1066.8`, ICU 78.3, OpenBSM, zlib, objc4 | APSL-2.0, Unicode-3.0, BSD-2/3, zlib | `Libraries/_PROVENANCE:1-17`; `Libraries/openbsm/LICENSE:1-9`; `Libraries/zlib/LICENSE:1-4` | Высокая |
| `Developer/` | PureDarwin, Apple OSS (`ld64`, cctools, dtrace, tapi), LLVM/tapi `swift-6.0-RELEASE`, xcbuild | APSL-1.1/2.0, CDDL-1.0, LGPL-2.0, Apache-2.0 WITH LLVM-Exception, NCSA, BSD-2/3, GPLv3 (`gmake/COPYING`) | `Developer/Default.xctoolchain/_PROVENANCE:1-23`; `Developer/ravynOS.sdk/_PROVENANCE:1-9`; `Developer/Default.xctoolchain/dtrace_ctf/libdwarf/LIBDWARFCOPYRIGHT:1-4` | Высокая |
| `Frameworks/` | Cocotron, GNUstep, Apple OSS (CoreFoundation, IOKit, Security, CFNetwork, OpenDirectory), freetype, xz, libiconv, gettext-tiny | MIT (Cocotron/GNUstep), APSL-2.0 (Apple), LGPL/GPL/0BSD (вендорные) | `Frameworks/AppKit/Info.plist:12`; `Frameworks/Onyx2D/O2PDFContext.m:62`; `Frameworks/Foundation/LICENSE.txt:1-28`; `Frameworks/CoreFoundation/CFBase.h:2-4`; `Frameworks/CoreText/xz/COPYING:1-12` | Высокая |
| `BSD/` | FreeBSD/NetBSD userland + Apple OSS (`old-launchd`, `syslog`, `mDNSResponder`) + zlib, libpng, ncurses, sudo, gzip | BSD-2/3-Clause, ISC, zlib, Apache-2.0, **GPLv2** (`BSD/lib/gzip/src/COPYING:1`) | `BSD/share/mk/sys.mk:2`; `BSD/usr.sbin/sysctl/sysctl.c:3`; `BSD/usr.sbin/mDNSResponder/LICENSE:1-5` | Высокая |
| `CoreServices/` | Оригинальный код: Dock/Filer/DMIHelper/SkyLight (ravynOS, Zoe Knox, antonov) + bundled `libevdev`, `mtdev`, `libinput`, `libxkbcommon`; GNUstep runtime | MIT / BSD-2-Clause (оригинальные части), MIT/LGPL/GPL (input-стек) | `CoreServices/Dock/Dock.m:4`; `CoreServices/Filer/FilerMain.m:7-9`; `CoreServices/SkyLight/WindowServer.c:5`; `CoreServices/WindowServer/Makefile:45-48,79` | Высокая (смесь); средняя («с нуля») |
| `SysApps/` | Оригинальный ravynOS Installer/Prefs + Chords из `hidefromkgb/mac_load` | MIT (Installer), public domain (Chords) | `SysApps/Installer/Source/GSGeomDisk.m:3-4`; `SysApps/Chords/Source/main.m:2-3` | Высокая |
| `PrivateFrameworks/` | Apple `CommonServices` + оригинальный `CoreUtils` (Zoe Knox) + gist-реализация `ktrace/session.h` | Apache-2.0, BSD-2-Clause, неопределённая (gist) | `PrivateFrameworks/CoreUtils/CommonServices.h:3-5`; `PrivateFrameworks/CoreUtils/CoreUtils.c:5-7`; `PrivateFrameworks/ktrace/ktrace/session.h:1-2` | Средняя–высокая |
| `GNU/` | GNU bash, dmidecode | **GPLv3 / GPLv2** | `GNU/bin/bash/COPYING:1-2`; `GNU/bin/dmidecode/LICENSE:1-2` | Высокая |
| `ISO/` | FuryBSD / ravynOS / PureDarwin live-CD | BSD-3-Clause | `ISO/LICENSE:1-5`; `ISO/build.sh:17,33,86` | Высокая |
| `SystemLibrary/` | ravynOS активы: Desktop Pictures, шрифты, цвета, SystemVersion | CC BY 4.0 / CC0 (картинки), остальное не указано | `SystemLibrary/Desktop_Pictures/Attribution.json:2-7,36-39,300-303`; `SystemLibrary/SystemVersion.plist.in:9` | Высокая |
| `Docs/` | Документация ravynOS (FreeBSD-линейка), упоминание Cocotron | Точная лицензия не указана | `Docs/SourceMap.md:79`; `Docs/README.md:8`; `Docs/CONTRIBUTING.md:43` | Высокая (upstream), низкая (лицензия) |
| `docs/` | Локальные документы проекта | Не указана | `docs/DEVELOPMENT.md:6,38-52` | Высокая |
| `installravynos/` | Локальный Makefile (1 файл), стиль `tools/ravynOS_install.sh` | Не указана | `installravynos/Makefile`; `tools/ravynOS_install.sh:1-6` | Средняя |
| `tools/` | Локальные утилиты сборки/символики | Не указана | `tools/build.sh:1-14`; `tools/SYMBOLICATION.md:1-3` | Средняя |
| `Logo_Assets/` | Неизвестно (`Filer.app.svg` / `.png`) | Не указана | `Logo_Assets/Filer.app.svg:1-4` — только `<title>Filer</title>` | Низкая |
| `.github/` | Конфиг GitHub Sponsors | Нет кода | `.github/FUNDING.yml` | Высокая |

## 3. «Clean-room» vs реальные следы upstream

- `README.md:9`, `README.md:113`, `LEGAL.md:36-38`, `docs/DEVELOPMENT.md:6` заявляют
  независимую clean-room реализацию пользовательских подсистем.
- `Frameworks/AppKit/Info.plist:12` → `org.cocotron.AppKit`.
- `Frameworks/Foundation/platform_linux/libmain.m:27` → `Error during Cocotron initialization`.
- `Frameworks/Foundation/LICENSE.txt:1-28` → MIT с авторами Cocotron/GNUstep
  (Christopher J. W. Lloyd, Johannes Fortmann, Jens Ayton, Dirk Theisen и др.).
- `CoreServices/WindowServer/Makefile:79` → `-fobjc-runtime=gnustep-2.0`.
- `CoreServices/WindowServer/` включает `libevdev/`, `mtdev/`, `libinput/`,
  `libxkbcommon/` (SUBDIR в `Makefile:45-48`).

К conditionally «оригинальным» (fork-local / author-attributed) можно отнести лишь
файлы с явным локальным copyright без указания upstream: `CoreServices/Dock`,
`CoreServices/Filer/FilerMain.m`, `CoreServices/SkyLight/*.c` (antonov, 2026),
`SysApps/Installer`, `PrivateFrameworks/CoreUtils`, `tools/`, `docs/`. Называть их
«Apple clean-room reimplementation» без дополнительных доказательств некорректно.

## 4. Красные флаги совместимости лицензий

- APSL-2.0 (`Kernel/`, `Libraries/`, часть `Frameworks/`) + **GPLv2/GPLv3**
  (`GNU/bin/bash`, `BSD/lib/gzip`, `gmake`) — при распространении единым продуктом
  требуется разделение и юридическая проверка.
- **CDDL-1.0** (`Developer/Default.xctoolchain/_PROVENANCE:3`, `dtrace_ctf`) —
  классическая проблема совместимости с GPL.
- **LGPL-2.0/2.1** (LLVM-related, libdwarf, xz, GNUstep runtime) — не «просто MIT».
- `Frameworks/CoreText/xz/COPYING` содержит 0BSD + LGPLv2.1 + GPLv2 + GPLv3 одновременно.
- Корневой `LICENSE` и `README.md:119` упрощают лицензионный состав до «APSL 2.0 + MIT».

**До прояснения этих вопросов не публиковать сборки и бинарные артефакты.**

## 5. Уведомления, которые обязательно сохранить

- `ISO/LICENSE:3-5` — Joe Maloney (2019–2020), Simon Peter (2020–2021), Zoe Knox (2021–2025), BSD-3.
- `Frameworks/Foundation/LICENSE.txt:1-22` — MIT, список авторов Cocotron/GNUstep.
- `Libraries/openbsm/LICENSE:8` — Robert N.M. Watson; `Libraries/zlib/LICENSE:3` — Jean-loup Gailly, Mark Adler.
- `Developer/Default.xctoolchain/_PROVENANCE:15,19,23` — Apache-2.0 WITH LLVM-Exception, NCSA, BSD-2/3.
- `Developer/Default.xctoolchain/dtrace_ctf/libdwarf/LIBDWARFCOPYRIGHT:1-3` — Silicon Graphics, LGPL-2.1.
- `SystemLibrary/Desktop_Pictures/Attribution.json` — Kaleb A. Ascevich (CC BY 4.0), Clocktower System / yagya (CC0).
- `SysApps/Chords/Source/main.m:2-3` — public domain, `hidefromkgb/mac_load`.
- `PrivateFrameworks/ktrace/ktrace/session.h:1-2` — неопределённый статус gist-кода.

## 6. Что делать дальше

1. Добавить `NOTICE` / `LICENSE` файлы в каталоги со смешанным происхождением
   (`Frameworks/`, `BSD/`, `Developer/`, `CoreServices/`).
2. Исправить `LEGAL.md` и `README.md`: убрать безоговорочный clean-room тезис,
   заменить его на «часть компонентов импортирована, часть разработана в fork».
3. Ответить на upstream issue #1 этой таблицей.
4. Перед любым Release — проверить совместимость лицензий и сохранить все notice.
5. Обновлять эту таблицу при каждом крупном merge из upstream.
