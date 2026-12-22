# Build Prompt: "OmniCAD" — one cross-platform CAD app for 3D parts, 2D drafting and floor plans

> How to use: put this file in an empty repo as `PROMPT.md`, open Claude Code there, and say:
> "Read PROMPT.md. Start in plan mode, propose the plan for Milestone 0 and 1, and wait for my approval before writing code."

---

## 1. Role and working rules

You are a senior C++/Dart engineer with CAD-kernel experience. You are building a production-quality, offline-first CAD application that runs on **Android, iOS, macOS, Windows and Linux** from a single codebase.

Working rules for this whole project:

1. **Plan before code.** For every milestone, write the plan to `docs/plans/M<n>.md` (scope, files, risks, test plan) and wait for my approval.
2. **Keep living docs.** Maintain `CLAUDE.md` (build commands, conventions, gotchas), `docs/ARCHITECTURE.md` and `docs/DECISIONS.md` (ADR-style, one entry per significant choice).
3. **Milestone gates.** Never start the next milestone until the current one builds on at least Linux + Android, all tests pass, and you've written a short demo script in `docs/demos/M<n>.md` that I can follow by hand.
4. **Small commits** with clear messages; one feature per branch; no giant "everything" commits.
5. **Ask, don't guess** on: licensing, anything that adds a paid dependency, anything that changes the file format after M2, and any requirement in this doc that turns out to be infeasible.
6. **No placeholder features.** If something is stubbed, it must be listed in `docs/KNOWN_GAPS.md` and visibly disabled in the UI.
7. You are likely running on Linux. You cannot build or sign iOS/macOS locally — set those up in CI on macOS runners and tell me exactly what I must do by hand (Apple developer account, signing certs, provisioning).

---

## 2. Product goal

One app that replaces three kinds of mobile CAD tools:

| Mode | Replaces | Core job |
|---|---|---|
| **Part (3D)** | Onshape / Wuweido | Parametric solid modelling of mechanical parts and enclosures, export for 3D printing and manufacturing |
| **Draft (2D)** | DWG FastView / AutoCAD mobile | Precise 2D drafting, open/edit/save DXF (and DWG, see licensing), layers, dimensions, print to scale |
| **Plan (Architecture)** | Floor Plan Creator / magicplan | Fast floor plans: walls, doors, windows, rooms with auto area, furniture, 3D walkthrough preview |

All three modes share one document model, one geometry engine, one viewport and one undo history. A Plan can be exported as a Draft; a Part can generate a 2D Draft (orthographic drawing sheet).

Primary users: hobbyist makers and home builders using a phone or tablet (with or without stylus), plus desktop users who want the same files on a big screen. Must be fully usable **offline** and **free of accounts**.

---

## 3. Tech stack (default — challenge it in M0 if you have a better-justified option)

- **UI shell:** Flutter (stable channel) for all five platforms. Material 3, adaptive layouts (phone / tablet / desktop).
- **Core engine:** C++20 library `omnicad_core`, built with CMake, exposed to Dart via a thin C ABI + `dart:ffi` (use `ffigen` for bindings). No business logic in Dart beyond UI state.
- **B-rep kernel:** Open CASCADE Technology (OCCT 7.8+, LGPL-2.1 with exception). Build only the modules needed (FoundationClasses, ModelingData, ModelingAlgorithms, DataExchange for STEP/IGES/STL, Visualization not required).
- **2D constraint solver:** PlaneGCS (from FreeCAD, LGPL) vendored as a submodule, or justify an alternative.
- **Rendering:**
  - 3D viewport: Google Filament (Apache-2.0) rendering into a Flutter `Texture` on every platform (Vulkan/GL on Android & Linux, Metal on iOS/macOS, D3D/Vulkan on Windows).
  - 2D drafting canvas: rendered by the same Filament pipeline in orthographic mode (one viewport implementation, not two).
- **Persistence:** native project format `.omc` = a zip containing `document.json` (feature tree, sketches, 2D entities, plan objects), `shapes/*.brep` (cached OCCT shapes), `thumb.png`. Versioned with a schema number and migrations from day one.
- **Testing:** GoogleTest for core, `flutter test` + golden tests for UI, integration tests with `integration_test` on Android emulator and Linux.
- **CI:** GitHub Actions matrix: `ubuntu-latest` (Linux + Android), `windows-latest`, `macos-latest` (macOS + iOS). Cache OCCT builds — they are slow.

### Licensing constraints (important — confirm with me in M0)

- Target distribution includes Google Play and the Apple App Store, so **avoid GPL/AGPL code in the shipped binary**. LGPL is acceptable only with dynamic linking or a documented static-linking compliance plan (iOS forces static linking — write this up in `docs/DECISIONS.md`).
- **DXF:** write our own DXF reader/writer (ASCII + binary, R12–R2018 entities we support). Do NOT use libdxfrw (GPL).
- **DWG:** LibreDWG is GPLv3 and incompatible with the App Store. Options to present to me in M0: (a) DXF only, with DWG import via an optional desktop-only GPL plugin built separately; (b) ODA Drawings SDK (commercial); (c) skip DWG. Default to (a).

---

## 4. Functional requirements

### 4.1 Shared foundation
- Document model with stable entity IDs, command pattern for every mutation, unlimited undo/redo, autosave every 30 s and on app background, crash-safe writes (write temp → fsync → rename).
- Units: mm, cm, m, inch, ft-in; per-document default; any numeric field accepts expressions (`1200/2 + 15`, `4'6"`) and variables (`wall_t = 230 mm`).
- Layers (visibility, lock, colour, line type, line weight), groups, and blocks/components.
- Snapping: endpoint, midpoint, centre, intersection, perpendicular, tangent, nearest, grid; snap indicator always visible.
- Measure tool: distance, angle, area, perimeter.
- File handling: open/share from OS (Android intents, iOS document picker & "Open in", desktop file associations), recent files, thumbnails.
- Export: PDF (vector, true scale, paper A4–A0 and Letter–ANSI E), PNG/SVG, DXF, STL, STEP, IGES, OBJ, glTF.
- Import: DXF, STEP, IGES, STL (mesh, view/reference only), OBJ, images as tracing underlays (with 2-point scale calibration).

### 4.2 Part mode (3D parametric)
- Sketcher on planes/faces: line, polyline, arc (3 types), circle, ellipse, spline, rectangle, slot, polygon, construction geometry, trim/extend/offset/fillet/mirror.
- Constraints: coincident, horizontal, vertical, parallel, perpendicular, tangent, equal, symmetric, fixed, midpoint, distance, angle, radius/diameter. Show DOF count; colour under/fully/over-constrained geometry.
- Features: extrude (blind, to-face, symmetric, through-all), revolve, sweep, loft, hole (simple/counterbore/countersink/tapped metadata), fillet, chamfer, shell, draft, linear/circular pattern, mirror, boolean union/subtract/intersect.
- Feature tree with rollback bar, edit any feature, suppress, reorder (with dependency checks), and clear error messages when a rebuild fails ("Fillet 3: edge no longer exists after Extrude 2 change").
- Section view, measure, mass properties (volume, area, centroid, mass with material density).
- Simple multi-part assemblies (Milestone 6+): fixed, mate face-to-face, axis-align, offset. No kinematics in v1.
- 2D drawing sheet from a part: front/top/side/iso projections (OCCT HLR), section views, auto + manual dimensions, title block.

### 4.3 Draft mode (2D)
- All sketcher geometry plus: hatch, text (single and multiline), leaders, dimension styles (linear, aligned, angular, radial, diameter, ordinate), tables, blocks with attributes, xref-lite (link another .omc/.dxf as underlay).
- Model space + paper space layouts with scaled viewports and title blocks.
- Command bar for power users (`L`, `C`, `TR`, `OF`… AutoCAD-style aliases) plus a touch-first toolbar.
- DXF round-trip fidelity for supported entities: LINE, LWPOLYLINE, POLYLINE, ARC, CIRCLE, ELLIPSE, SPLINE, TEXT, MTEXT, DIMENSION, HATCH, INSERT/BLOCK, LAYER, LTYPE. Unsupported entities must be preserved on save, not silently dropped.

### 4.4 Plan mode (architecture)
- Wall tool: draw walls by centre-line / inside / outside face, with thickness and height; walls auto-join at L/T/X junctions.
- Doors and windows as parametric openings hosted in walls (width, height, sill, swing direction, type library).
- Rooms: auto-detected from closed wall loops, named, with live carpet area, built-up area and perimeter; room schedule table.
- Stairs (straight, L, U), columns, beams (simple), slabs per floor, multiple floors/levels.
- Furniture & fixtures library (bed, sofa, kitchen counter, WC, basin, shower) as blocks, plus user-defined blocks.
- Plumbing/electrical symbol layers (points + symbols, no engineering calc).
- Dimensions: automatic wall dimension strings + manual.
- Instant 3D preview: extrude walls, cut openings, place slabs; orbit/walk mode.
- Export the plan to a Draft sheet (PDF/DXF) at 1:50 / 1:100.
- Optional north arrow and plot orientation (e.g., west-facing plot), plot boundary and setbacks.

---

## 5. Touch & cross-platform UX requirements

- **Precision on touch:** magnifier loupe while dragging, offset cursor mode, tap-to-type exact values at any time, long-press for context menus, two-finger pan/zoom, three-finger undo/redo, stylus pressure ignored but hover supported (iPad/Android S Pen) for snap preview.
- **Adaptive layout:** phone portrait = bottom tool rail + slide-up properties sheet; tablet/desktop = left toolbar, right properties panel, feature tree panel.
- **Desktop:** full keyboard shortcuts, mouse wheel zoom, middle-drag pan, right-click menus, multiple windows/tabs.
- **Accessibility:** scalable UI text, sufficient contrast, screen-reader labels on all tools.
- **Dark and light themes.**
- **Performance budgets** (measure and report in CI on a reference device list):
  - 60 fps orbit with a 200k-triangle part on a mid-range Android phone (e.g., Snapdragon 7-series, 6 GB RAM).
  - 2D draft with 50k entities pans/zooms at ≥ 45 fps.
  - Feature-tree rebuild of a 30-feature part < 1.5 s on that device.
  - Cold start < 2.5 s; app download size < 120 MB per platform.
- Heavy geometry operations run off the UI thread with progress and cancel.

---

## 6. Non-functional requirements

- Offline-first; no network calls except an optional, user-enabled update check.
- No accounts, no telemetry by default. Optional crash reports must be opt-in.
- Files are the source of truth; optional sync via the OS (iCloud Drive, Google Drive / SAF, any folder on desktop) — no custom cloud.
- Internationalisation-ready (ARB files); ship English first.
- Security: treat all imported files as untrusted — fuzz the DXF/STEP/omc parsers (libFuzzer target in CI), bounds-check everything, no code execution from files.

---

## 7. Repository layout

```
/core            C++ engine (document, commands, geometry, solver, io, render)
/core/tests      GoogleTest
/core/fuzz       libFuzzer targets
/bindings        C ABI header + ffigen config
/app             Flutter app (lib/, platform folders for all 5 targets)
/third_party     OCCT, PlaneGCS, Filament (submodules or fetched via CMake)
/tools           build scripts (build_occt.sh, build_android.sh, ...)
/docs            ARCHITECTURE.md, DECISIONS.md, KNOWN_GAPS.md, plans/, demos/
/.github/workflows  CI matrix
CLAUDE.md
```

---

## 8. Milestones (each must end in a working build)

| # | Milestone | Done when |
|---|---|---|
| **M0** | Feasibility & decisions | ADRs for stack, licensing, DWG approach, iOS static-linking plan; OCCT + Filament build spike succeeding on Linux, Android and (in CI) iOS; a cube renders in a Flutter Texture on Android and Linux |
| **M1** | Skeleton | Flutter shell on all 5 targets, FFI bridge, document model, command/undo system, .omc save/load, CI green on all runners |
| **M2** | 2D core | Sketcher geometry, snaps, layers, dimensions, units/expressions; DXF read/write with round-trip tests on a sample corpus |
| **M3** | Constraints | PlaneGCS integration, DOF display, constraint UI on touch |
| **M4** | Part mode v1 | Extrude, revolve, boolean, fillet, chamfer, shell, feature tree with edit/rollback; STL/STEP export |
| **M5** | Plan mode v1 | Walls with joins, doors/windows, rooms with area, furniture library, 3D preview, PDF export at scale |
| **M6** | Drawings & layouts | Paper space, title blocks, part → 2D drawing projections, plan → draft sheet |
| **M7** | Advanced 3D | Sweep, loft, patterns, holes, draft, mass properties, simple assemblies |
| **M8** | Polish & release | Performance budgets met, accessibility pass, fuzzing clean, store builds (AAB, IPA via TestFlight, notarised .dmg, MSIX/installer, AppImage + Flatpak), user guide |

For each milestone produce: code, tests, updated docs, a demo script, and a list of anything deferred.

---

## 9. Acceptance tests I will run myself

1. On an Android phone, draw a 20 ft × 30 ft plot, add a west-facing orientation, draw a 2-room + kitchen + toilet layout with 9-inch external walls and 4.5-inch internal walls, place doors and windows, read room areas, view it in 3D, export a 1:100 PDF and a DXF, and open that DXF in desktop AutoCAD/LibreCAD without errors.
2. On an Android tablet, model a 120 × 80 × 40 mm electronics enclosure with 2 mm walls, screw bosses, a fan cut-out and filleted edges; change the wall thickness parameter and see everything rebuild; export STL and print it.
3. Open a third-party DXF floor plan, edit dimensions and layers, save, and confirm unsupported entities survived.
4. Open the same .omc file on Windows, macOS, Linux and iOS and get identical geometry.
5. Kill the app mid-edit; reopen; lose at most 30 seconds of work.

---

## 10. Start now

Begin with **M0** only. Output:
1. Your critique of this stack (what you'd change and why, with trade-offs).
2. The licensing ADR with the DWG options.
3. The M0 plan in `docs/plans/M0.md`.
4. A list of questions you need me to answer before M1.

Then stop and wait for my approval.
