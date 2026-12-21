# Known gaps

Everything stubbed, disabled or knowingly incomplete. Each entry says where it shows up in the UI and when it's planned. Rule: if it's not here, it's expected to work.

| # | Gap | Visible as | Planned |
|---|---|---|---|
| G1 | **iOS, macOS, Windows viewport glue not implemented.** The plugin answers `unsupported`; the engine library isn't bundled in those app builds yet. | M0 page shows "The 3D viewport is not available on this platform yet." and "Engine not available on this platform yet". | M1 |
| G2 | **iOS runtime unverified.** No device or signing in CI; iOS is build-only (OCCT + Filament + core for device and simulator, `flutter build ios --no-codesign`). | n/a | M1 (simulator), M8 (TestFlight) |
| G3 | **Desktop viewport uses CPU readback** (`readPixels` → pixel-buffer texture). Zero-copy (GL shared context / dmabuf on Linux, Vulkan→D3D11 on Windows) not done. | Lower frame rates on large desktop windows. | M8 |
| G4 | **Linux glibc floor is 2.38** (Ubuntu 24.04 / Debian 13 class), not 2.35, because Filament's prebuilt Linux libraries reference glibc 2.38 symbols. Fix: build Filament from source on an older base, or add `__isoc23_*` shims. | App won't start on Ubuntu 22.04. | Decide in M1 |
| G5 | **Edges are 1-px lines; no line weights, dashes, text or hatches.** The CAD overlay renderer (ADR-007) isn't built. | Thin edges on the cube. | M2 |
| G6 | **DWG** not supported (ADR-005, option a′ pending confirmation). | No DWG entries in any menu. | post-M2, desktop only |
| G7 | **Desktop multi-window**: tabs only. | n/a | after Flutter stable support |
| G8 | **Android emulator uses the GLES backend** (default). Vulkan on Android isn't enabled until real-device testing. | n/a | M1 |
| G9 | **Bundle identifiers are placeholders** (`dev.omnicad.*`) until naming is confirmed (M0 question 11). | App ID on devices. | before any store upload |
| G10 | **No document model, undo, files, units, snapping…** (M1+). The M0 page is a feasibility screen, not a product screen. | Only the spike page exists. | M1+ |
| G11 | **OCCT 7.9.3, not 8.0.x.** The upgrade is evaluated at the start of M1 (ADR-003). | n/a | M1 |
| G12 | **Performance budgets not measured on devices.** No reference phone in CI (M0 question 7). | n/a | M4/M8 |
| G13 | **No safe fallback when the machine has neither Vulkan nor a usable OpenGL.** If Vulkan is missing, the engine falls back to OpenGL, but Filament's GL platforms don't fail cleanly without a GL driver: GLX calls `exit()` when there is no X display (Linux), and WGL crashes on Windows' basic GDI OpenGL. Fix: probe GL before falling back, and return an error the UI can show. Windows CI has no GPU driver, so its 5 GPU render tests are excluded there (they run on Linux via lavapipe and on macOS via Metal). | A Linux desktop with no Vulkan and no X/XWayland, or a Windows PC with no GPU driver, quits instead of showing "3D view unavailable". | M1 |
| G14 | **macOS engine is Apple Silicon only.** Filament 1.82.0's prebuilt mac package has arm64 libraries only, so the core builds for arm64 (OCCT is built universal). Intel Macs need Filament built from source, or a release that ships x86_64 again. M1 also has to make the Flutter macOS app (universal by default) link an arm64-only engine, or build the app for arm64 only. | M0: none (the macOS app doesn't bundle the engine yet, G1). | M1 |
| G15 | **Window-mode frames are synchronous.** On Android (and later iOS), each frame waits for the GPU (`flushAndWait`) before the UI is told to redraw, because Filament's OpenGL backend has no "frame presented" callback. Fine for on-demand rendering of M0-size models; it caps orbit frame rate on heavy scenes. M1/M4: pipeline frames (fence-based) and measure on devices. | Possibly less smooth orbiting on big models. | M4 |
