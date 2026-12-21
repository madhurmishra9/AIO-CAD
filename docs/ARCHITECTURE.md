# OmniCAD architecture

Status: M0 (feasibility). This document describes what exists **now** and the intended shape. Sections marked *(planned)* aren't built yet.

## Layers

```
┌────────────────────────────── Flutter app (app/) ──────────────────────────────┐
│  UI state only: pages, tool palettes, panels, gestures                         │
│  package omnicad_viewport (app/packages/omnicad_viewport)                      │
│    • OmniCore            — dart:ffi wrapper over bindings/omnicad_core.h       │
│    • OmniViewport widget — Texture + gestures; camera input via FFI            │
├──────────────── platform glue (per OS, inside the plugin) ─────────────────────┤
│  Android: Kotlin SurfaceProducer → JNI → ANativeWindow                         │
│  Linux:   GTK FlPixelBufferTexture ← engine readback                           │
│  iOS/macOS/Windows: (M1) CVPixelBuffer / DXGI or readback                      │
├──────────────────────── C ABI: bindings/omnicad_core.h ────────────────────────┤
│  oc_* functions, opaque handles, int32 status codes, no exceptions             │
├──────────────────────── omnicad_core (core/, C++20) ───────────────────────────┤
│  geom/     OCCT wrappers: shapes, meshing, STEP I/O        (static omnicad_geom)│
│  render/   Filament viewport, own render thread                                │
│  capi/     ABI implementation, error translation                               │
│  document/ commands/ solver/ io/                                  (planned M1+) │
├─────────────────────────────── third party ────────────────────────────────────┤
│  OCCT 7.9.3 (shared, LGPL)   Filament 1.82.0 (static, Apache-2.0)              │
│  PlaneGCS (shared, LGPL, M3)  GoogleTest (tests only)                          │
└────────────────────────────────────────────────────────────────────────────────┘
```

## Threads

| Thread | Owner | What runs there |
|---|---|---|
| Dart UI isolate | Flutter | Widgets; cheap FFI calls (getters, camera input) |
| Platform main thread | Flutter embedder | Method-channel handlers (create/resize/dispose), texture registration |
| Render thread | `omnicad::render::Viewport` (one per viewport) | **All** Filament calls; frames are rendered on demand when something is dirty |
| Raster thread | Flutter | Calls `copy_pixels` (Linux), which reads the engine's front buffer under a mutex |
| Worker pool *(planned M1)* | core | Rebuilds, booleans, import/export; results via `NativeCallable.listener` (ADR-009) |

The viewport's public methods (`orbit`, `zoom`, `resize`, `setMesh`…) only post tasks to the render thread. `renderSync` and `setNativeWindow` block until the render thread has finished, which is used for tests and for safe surface hand-over on Android.

## Render surfaces (ADR-006)

- **Window mode** (Android): the swapchain is created on the platform's `ANativeWindow`. If the surface goes away (app in background), the swapchain is destroyed and nothing renders until a new surface arrives (`oc_viewport_set_native_window`).
- **Offscreen mode** (Linux, and Windows from M1): headless swapchain → `Renderer::readPixels` → flip rows → front buffer. `on_frame` notifies the platform, and the platform copies with `oc_viewport_copy_rgba`.
- **Pixel-buffer mode** (iOS/macOS, M1): swapchain on a `CVPixelBuffer` (`OC_SWAPCHAIN_APPLE_CVPIXELBUFFER`).

Materials are compiled at build time (`tools/build_materials.sh` → `core/tools/matgen`) and embedded in the core as C arrays (`core/cmake/bin2c.cmake`).

## Libraries in a shipped app (M0)

| Platform | Files |
|---|---|
| Android (per ABI) | `libomnicad_core.so` (core + Filament static), `libomnicad_viewport_jni.so`, `libTK*.so` (OCCT), `libc++_shared.so` |
| Linux bundle `lib/` | `libomnicad_core.so`, `libomnicad_viewport_plugin.so`, `libTK*.so*`, `libc++.so.1`, `libc++abi.so.1` (+`libunwind.so.1` if the toolchain needs it) |

The Linux core is built with clang + libc++ (Filament's prebuilts require it). The Flutter runner and the GTK plugin use the system C++ runtime and talk to the core only through the C ABI.

## Data model *(planned, M1)*

The document lives in C++ with stable entity IDs and command-pattern mutations (undo/redo). `.omc` = zip of `document.json` + cached `shapes/*.bin` + `thumb.png`, schema-versioned, plus an app-private command journal for crash recovery (ADR-013, open).
