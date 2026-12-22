# Third-party components

The manifest required by ADR-004. AIO-CAD itself is GPL-3.0-or-later (`LICENSE`), and every component must be GPL-3 compatible. Every library compiled into, linked with or shipped by AIO-CAD must be listed. Test-only and build-only tools are listed separately and never shipped.

## Shipped

| Component | Version | Licence | Linking | Notes |
|---|---|---|---|---|
| Open CASCADE Technology (OCCT) | 7.9.3 | LGPL-2.1 + Open CASCADE exception 1.0 | shared on Linux, Android and Windows; **static** inside `AIOCADCore.framework` on macOS and iOS (ADR-003 Apple note; the whole app is GPL-3 with full source, ADR-004) | Unmodified. Source: https://github.com/Open-Cascade-SAS/OCCT/tree/V7_9_3 |
| Filament | 1.82.0 | Apache-2.0 | static | Prebuilt release packages; NOTICE text in the in-app licences screen |
| Filament bundled deps (abseil, perfetto, zstd, smol-v, bluevk/bluegl, Dawn on Linux) | as shipped in Filament 1.82.0 | Apache-2.0 / BSD-3 / BSD / MIT | static (inside Filament) | Covered by Filament's LICENSE / third_party notices |
| LLVM libc++ / libc++abi | system (Linux), NDK 30.0.16248370 (Android) | Apache-2.0 WITH LLVM-exception | shared | Linux bundle and `libc++_shared.so` on Android |
| Flutter engine and framework | 3.50.3 | BSD-3-Clause | — | |
| Dart package `ffi` | 2.2.0 | BSD-3-Clause | — | |
| Dart package `material_ui` | 1.14.0 | BSD-3-Clause | — | |
| Dart package `file_picker` | 13.6.3 | MIT | — | open/save dialogs on all platforms |
| Dart package `shared_preferences` | 2.5.6 | BSD-3-Clause | — | recent files |
| Dart package `path_provider` | 2.1.7 | BSD-3-Clause | — | app storage and recovery folders |
| Dart packages `intl` 0.20.3, `path` 1.9.1, `flutter_localizations` (SDK) | | BSD-3-Clause | — | i18n, paths |
| Dart package `dbus` (pulled in by `file_picker` on Linux) | 0.8.1 | MPL-2.0 (no "Incompatible With Secondary Licenses" notice, so GPL-3 compatible) | — | unmodified |
| Other transitive Dart packages (`cross_file`, `plugin_platform_interface`, `win32`, `xdg_directories`, …) | see `app/pubspec.lock` | BSD-3-Clause / MIT | — | listed on the in-app licences page |
| miniz | 3.0.2 | MIT | static (vendored, `third_party/miniz`) | `.aiocad` zip container |
| nlohmann/json | 3.12.0 | MIT | header-only (vendored, `third_party/nlohmann_json`) | `.aiocad` JSON members |

## Planned (not yet included)

| Component | Licence | Milestone |
|---|---|---|
| PlaneGCS (FreeCAD), or SolveSpace libslvs (GPL-3.0-or-later), compared in the M4 plan | LGPL-2.1+ (shared) | M4 |
| Eigen | MPL-2.0 (header-only) | with PlaneGCS |
| Clipper2 | BSL-1.0 | M2 |
| LibreDWG | GPL-3.0-or-later (built from source, all targets; left out of iOS App Store builds) | after M2 (ADR-005) |
| msdfgen / FreeType / HarfBuzz | MIT / FTL / MIT | M2 |

## Build and test only (never shipped)

| Component | Licence | Use |
|---|---|---|
| GoogleTest | BSD-3-Clause | C++ unit tests |
| ffigen | BSD-3-Clause | generating Dart bindings |
| Filament `libfilamat` (host) | Apache-2.0 | `core/tools/matgen` material compiler |
| Mesa lavapipe | MIT | software Vulkan for headless render tests |
| Flutter `integration_test`, `flutter_driver` (SDK) | BSD-3-Clause | integration tests on devices, simulators and desktops |
