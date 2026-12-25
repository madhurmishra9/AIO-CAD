# CLAUDE.md — working notes for AIO-CAD

Read `PROMPT.md` (product brief), `docs/DECISIONS.md` (ADRs), `docs/ARCHITECTURE.md` and `docs/KNOWN_GAPS.md` before changing anything significant. The current milestone plan is in `docs/plans/M<n>.md`.

## Rules (from the brief)
- Plan before code: every milestone gets `docs/plans/M<n>.md` and owner approval.
- Milestone gate: builds on Linux + Android, all tests green, `docs/demos/M<n>.md` written.
- No placeholder features: anything stubbed goes in `docs/KNOWN_GAPS.md` and is visibly disabled in the UI.
- Ask the owner before: licensing changes, paid dependencies, file-format changes after M2, dropping a requirement.
- The app is **GPL-3.0-or-later** (ADR-004). Dependencies must be GPL-3 compatible: no GPL-2.0-only, AGPL, proprietary or paid SDKs. New third-party code → add it to `third_party/LICENSES.md`. New source files start with `// SPDX-License-Identifier: GPL-3.0-or-later`.
- Product name **AIO-CAD**, app ID `io.github.madhurmishra9.aiocad` (ADR-014). Milestone order is in ADR-015 (Plan mode is M3).
- Small commits; one feature per branch.

## Layout
```
core/            C++20 engine → libaiocad_core (C ABI in bindings/aiocad_core.h)
core/tests/      GoogleTest
core/tools/      host-only build tools (matgen: Filament material compiler)
bindings/        aiocad_core.h + ffigen.yaml
app/             Flutter app; app/packages/aiocad_viewport = FFI bindings + viewport plugin
third_party/     versions.env (single source of pinned versions), LICENSES.md
tools/           build_occt.sh, fetch_filament.sh, build_materials.sh, bootstrap_linux.sh
.deps/           (git-ignored) fetched/built dependencies
```

## Build commands (Linux host)
```bash
# one-time toolchain (Flutter, Android SDK/NDK) into ~/.aiocad-sdk
tools/bootstrap_linux.sh
export PATH=$HOME/.aiocad-sdk/flutter/bin:$PATH ANDROID_HOME=$HOME/.aiocad-sdk/android
export ANDROID_NDK_HOME=$ANDROID_HOME/ndk/30.0.16248370

# dependencies (cached in .deps/; re-runs are no-ops)
tools/build_occt.sh --target linux            # ~70 min on 4 cores the first time
tools/build_occt.sh --target android-arm64    # and android-x86_64 for emulators
tools/fetch_filament.sh --target linux
tools/fetch_filament.sh --target android
tools/fetch_libdxfrw.sh && tools/fetch_planegcs.sh && tools/fetch_text_libs.sh
tools/build_materials.sh

# core + tests (headless rendering via Mesa lavapipe Vulkan)
CC=clang CXX=clang++ cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/core && ctest --test-dir build/core --output-on-failure

# Flutter
cd app && flutter pub get && flutter analyze && flutter test
flutter build linux --release
flutter build apk --release --split-per-abi --target-platform android-arm64,android-x64  # needs both android OCCT targets, or:
flutter build apk --release --target-platform android-arm64
xvfb-run -a flutter test integration_test/cube_test.dart -d linux

# macOS host only: the engine as AIOCADCore.xcframework, needed before `flutter build ios|macos`
tools/build_occt.sh --target macos && tools/build_occt.sh --target ios && tools/build_occt.sh --target iossim
tools/fetch_filament.sh --target macos && tools/fetch_filament.sh --target ios && tools/build_materials.sh
tools/build_apple_framework.sh   # -> app/packages/aiocad_viewport/darwin/aiocad_viewport/AIOCADCore.xcframework

# packages (docs/RELEASING.md, ADR-027); a tag v1.2.3 makes them all in .github/workflows/release.yml
packaging/linux/make_all.sh [--flatpak] app/build/linux/x64/release/bundle dist 1.0.0
tools/store_screenshots.sh       # pictures of the README and the store listings, from the release build

# regenerate Dart FFI bindings after editing bindings/aiocad_core.h
cd app/packages/aiocad_viewport && dart run ffigen --config ../../../bindings/ffigen.yaml
```

## Conventions
- C ABI: `ac_` prefix, `int32_t` status (`AC_OK` = 0, negative = error), message via `ac_last_error()`. No enums in signatures (FFI enum sizes are implementation-defined), no exceptions across the boundary. Every function is wrapped in `guarded()` in `core/src/capi/aiocad_capi.cpp`.
- Core throws only `aiocad::Error` (with an `ErrorKind`); OCCT `Standard_Failure` is caught and converted at the geometry layer.
- All Filament calls happen on the viewport's render thread. Public `Viewport` methods post tasks.
- Floating point: `-ffp-contract=off` everywhere (ADR-003).
- Dart: the plugin imports `package:flutter/widgets.dart`. The app uses `package:material_ui` (Material moved out of the Flutter SDK in 3.47).

## Gotchas
- **Linux uses clang + libc++** for the core *and* OCCT, because Filament's prebuilt libs need libc++. GCC won't configure (`core/CMakeLists.txt` errors out). The Flutter runner/plugin use the system C++ runtime and see only the C ABI. The Linux bundle ships `libc++.so.1`/`libc++abi.so.1`.
- **The Linux runner must load libc++abi and libc++ first.** Otherwise the runner's libstdc++ (and the GTK embedder's exported unwinder) handle the engine's C++ exceptions: every engine error aborts the app, and `std::current_exception()` returns null. The plugin's `linux/CMakeLists.txt` puts them first in DT_NEEDED; `tools/ci/linux_runtime_check.sh` checks it. Don't move libunwind forward too: Mesa llvmpipe's JIT needs libgcc's `__register_frame`.
- **Every Linux library must come from the bundle.** The runner is linked with `--disable-new-dtags` (`DT_RPATH`), so that the libraries of our libraries (`libunwind.so.1` for `libc++abi`) are found there, too. `packaging/linux/install.sh` refuses a bundle that takes one from the system.
- **No `_Unwind_*` calls on Linux:** the process has two unwinders (libgcc's, and the one Flutter's library exports), and mixing them crashes. `backtrace()` is safe.
- **GTK sets the user's locale for the whole process**, so on Linux the plugin sets `LC_NUMERIC` back to "C" when it is registered. Without it, `strtod` and `snprintf("%f")` in the engine would use a decimal comma on a German desktop. CI runs a flow under `de_DE.UTF-8`.
- **Filament `matc` (prebuilt) needs glibc 2.43.** Don't use it. Materials come from `core/tools/matgen` via `tools/build_materials.sh`. When bumping `FILAMENT_VERSION`, rebuild materials. The runtime rejects packages from another version.
- **After editing `core/tools/matgen/matgen.cpp`, run `tools/build_materials.sh`.** The core's CMake configure refuses materials whose stamp doesn't match matgen's sources, because stale ones would silently embed old shaders.
- **The Android NDK must match Filament's** (`GITHUB_NDK_VERSION` in Filament's `build/common/versions`; ADR-010). With another NDK, linking fails on libc++ symbols such as `__hash_memory`. When bumping `FILAMENT_VERSION`, bump `ANDROID_NDK_VERSION` and both `ndkVersion` lines in the Gradle files.
- **Android renders with Vulkan when the device has Vulkan 1.1, GLES otherwise** (ADR-006). The emulator's GLES translator renders Filament wrongly (G16). Diagnostic properties (release builds too): `adb shell setprop debug.aiocad.backend opengl|vulkan`, `debug.aiocad.postprocess 0`, `debug.aiocad.colorgrading 0`, `debug.aiocad.lit 0`. Logcat tag `AIO-CAD`.
- **Filament on Android needs the JavaVM.** `core/src/platform/android_jni.cpp` defines `JNI_OnLoad`, so Kotlin must `System.loadLibrary("aiocad_core")` *before* the JNI shim.
- Filament prebuilt Linux libs need glibc ≥ 2.38 (Ubuntu 24.04+). See KNOWN_GAPS G4.
- **OCCT operations may edit the shape they are given**, also when they fail, and earlier steps share those edges. In `core/src/part/features.cpp` go through `unharmed()` or `ownEdges()`. After changing the part engine, fuzz it: build with `-DAIOCAD_WITH_RENDER=OFF -DAIOCAD_BUILD_TESTS=OFF -DAIOCAD_FUZZ=ON`, run `aiocad_part_fuzz` on `core/fuzz/corpus/part`, and add what it finds there.
- `readPixels` returns the bottom row first; `Viewport::publish` flips it.
- OCCT's Android build: the Android Gradle plugin packages IMPORTED OCCT `.so` files automatically because they are link dependencies of `aiocad_core`.
- **Apple: OCCT is static** and linked into `AIOCADCore.framework`, which exports only `ac_*`. The plugin's iOS and macOS code is shared (`darwin/`, SwiftPM binary target plus a CocoaPods podspec). The macOS app is **arm64 only** (G14): Filament ships no Intel Mac libraries.
- **Windows plugin builds the core inside the Flutter runner's CMake**, which predates policy CMP0091, so `core/CMakeLists.txt` forces `/MD` in its own directory. That lets Debug app builds link the release-built Filament and OCCT.
- **Don't name anything `near`, `far`, `small`, `interface`, `IN` or `OUT` in code that sees OCCT** (`geom/`, `part/`, `render/`, `capi/` and their tests): on Windows its headers bring in `windows.h`, where those are macros. MSVC then fails on the line with a bare syntax error.
- No `/dev/kvm` in the cloud dev container: the Android emulator only runs in CI.
- `flutter` warns about running as root in the container. That's harmless.
