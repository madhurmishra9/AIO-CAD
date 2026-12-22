# AIO-CAD architecture

Status: M1 (skeleton). This document describes what exists **now** and the intended shape. Sections marked *(planned)* aren't built yet.

## Layers

```
┌────────────────────────────── Flutter app (app/) ──────────────────────────────┐
│  lib/src/ui/        start screen, document screen (adaptive), panels, About    │
│  lib/src/model/     Workspace (open documents) → DocumentSession (one each)    │
│  lib/src/services/  recent files, recovery store, file dialogs, app storage    │
│  lib/l10n/          ARB strings (gen-l10n)                                     │
│  package aiocad_viewport (app/packages/aiocad_viewport)                        │
│    • AiocadCore / AiocadDocument / AiocadJob — dart:ffi over aiocad_core.h     │
│    • AiocadViewport widget — Texture + gestures; follows a document            │
├──────────────── platform glue (per OS, inside the plugin) ─────────────────────┤
│  Android: Kotlin SurfaceProducer → JNI → ANativeWindow                         │
│  Linux:   GTK FlPixelBufferTexture ← engine readback                           │
│  Windows: FlutterDesktopPixelBuffer ← engine readback                          │
│  iOS/macOS: Swift FlutterTexture, readback → pooled CVPixelBuffer (darwin/)    │
├──────────────────────── C ABI: bindings/aiocad_core.h ────────────────────────┤
│  ac_* functions, opaque handles, int32 status codes, no exceptions             │
├──────────────────────── aiocad_core (core/, C++20) ───────────────────────────┤
│  document/ entities, schema validation, transactions, undo/redo, listeners     │
│  io/       .aiocad zip read/write, crash-safe save, schema upgrades            │
│  jobs/     worker pool, progress, cooperative cancel                           │
│  geom/     OCCT wrappers: shapes, meshing, STEP I/O        (static aiocad_geom)│
│  render/   Filament viewport (own render thread), DocumentView, Vulkan probe   │
│  capi/     ABI implementation, error translation                               │
│  sketch/ solver/ commands for Draft, Plan, Part     (planned M2+)              │
├─────────────────────────────── third party ────────────────────────────────────┤
│  OCCT 7.9.3 (shared; static inside AIOCADCore.framework on Apple)              │
│  Filament 1.82.0 (static)   miniz, nlohmann/json (vendored)                    │
│  PlaneGCS or libslvs (M4)   GoogleTest (tests only)                            │
└────────────────────────────────────────────────────────────────────────────────┘
```

## Threads

| Thread | Owner | What runs there |
|---|---|---|
| Dart UI isolate | Flutter | Widgets; cheap FFI calls (getters, camera input) |
| Platform main thread | Flutter embedder | Method-channel handlers (create/resize/dispose), texture registration |
| Render thread | `aiocad::render::Viewport` (one per viewport) | **All** Filament calls; frames are rendered on demand when something is dirty |
| Raster thread | Flutter | Calls `copy_pixels` (Linux), which reads the engine's front buffer under a mutex |
| Worker pool | core (`core/src/jobs`) | Save, serialize, load, meshing for the viewport; later rebuilds, booleans, import/export. Results reach Dart through `NativeCallable.listener` (ADR-009) |

The viewport's public methods (`orbit`, `zoom`, `resize`, `setMesh`…) only post tasks to the render thread. `renderSync` and `setNativeWindow` block until the render thread has finished, which is used for tests and for safe surface hand-over on Android.

## Render surfaces (ADR-006)

- **Window mode** (Android): the swapchain is created on the platform's `ANativeWindow`. If the surface goes away (app in background), the swapchain is destroyed and nothing renders until a new surface arrives (`ac_viewport_set_native_window`).
- **Offscreen mode** (Linux, Windows, iOS, macOS): headless swapchain → `Renderer::readPixels` → flip rows → front buffer. `on_frame` notifies the platform, and the platform copies with `ac_viewport_copy_rgba` (on Apple into a pooled `CVPixelBuffer`). Zero copy is G3.
- **Backend choice:** a Vulkan probe (`core/src/render/vulkan_probe.cpp`) runs before the engine starts. Android uses Vulkan with a Vulkan 1.1 device and GLES otherwise. Linux and Windows need Vulkan; without it, viewport creation fails with "3D viewport unavailable: …", which the app shows while everything else keeps working. Apple uses Metal.

Materials are compiled at build time (`tools/build_materials.sh` → `core/tools/matgen`) and embedded in the core as C arrays (`core/cmake/bin2c.cmake`).

## Libraries in a shipped app

| Platform | Files |
|---|---|
| Android (per ABI) | `libaiocad_core.so` (core + Filament static), `libaiocad_viewport_jni.so`, `libTK*.so` (OCCT), `libc++_shared.so` |
| iOS, macOS | `AIOCADCore.framework` (core + OCCT + Filament static, exports only `ac_*`) from `AIOCADCore.xcframework`, as a SwiftPM binary target or a CocoaPods vendored framework |
| Windows | `aiocad_core.dll` (built inside the Flutter runner's CMake) and the OCCT DLLs next to the exe |
| Linux bundle `lib/` | `libaiocad_core.so`, `libaiocad_viewport_plugin.so`, `libTK*.so*`, `libc++.so.1`, `libc++abi.so.1` (+`libunwind.so.1` if the toolchain needs it) |

The Linux core is built with clang + libc++ (Filament's prebuilts require it). The Flutter runner and the GTK plugin use the system C++ runtime and talk to the core only through the C ABI. All of them share one process symbol scope, though, and libstdc++ and libc++abi define the same Itanium ABI names (`__cxa_throw`, the personality routine, `std::exception_ptr`). So the runner links libc++abi and libc++ as its first dependencies, and every C++ exception, the engine's and the runner's, goes through libc++abi.

## Document model (M1)

- **Entities:** a `Document` holds entities by 64-bit id. Ids are monotonic, never reused, and saved in the file. Each entity has a type, a name and typed properties: number with a unit kind, int, bool, string, colour, and ref. Each type's schema validates them (`core/src/document/schema.cpp`). M1 types: `document` (units, current layer), `layer` (visible, locked, colour) and `box` (width, depth, height, x, y, z in mm, layer, colour; 0 means "by layer").
- **Transactions:** every change is a transaction of before/after entity snapshots, so one undo/redo mechanism serves every entity type. A label names it in the UI. A revision counter and the changed ids drive listeners: the viewport's `DocumentView`, and Dart's `AiocadDocument.changes`.
- **Files (ADR-013):** `.aiocad` is a zip of `manifest.json` (`format`, `schema`) and `document.json`, plus an optional `thumb.png` drawn on the CPU at save (start-screen thumbnails), with `shapes/` reserved. The loader treats every file as untrusted, with size limits, schema checks and reference validation, and migrates older schemas through an upgrade chain. Saves are crash-safe (temp file, fsync, rename, fsync of the directory; `MoveFileEx` on Windows). Where the folder refuses new files but the file is writable (the macOS sandbox grants only the chosen file), the temp file goes to the user's temporary folder and is renamed over the target; if that is refused too, the file is overwritten in place. A libFuzzer job fuzzes the loader.
- **App side:**
  - `Workspace` holds the open documents. A `DocumentSession` adds a title, path, selection and recovery key to an `AiocadDocument`, and makes every edit one labelled transaction.
  - Autosave writes each changed document into the recovery store every 30 s and when the app is paused or hidden. Start-up offers copies that are newer than their files.
  - Desktops open and save anywhere through system dialogs. Phones and tablets keep documents in app storage and import or export copies (G20).

`tests/fixtures/one_box.aiocad` is a schema 1 file that must keep loading. The Linux CI screenshot checks open it.
