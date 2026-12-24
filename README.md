# AIO-CAD

One offline-first CAD app for **3D parts**, **2D drafting (DXF)** and **floor plans**, for Android, iOS, macOS, Windows and Linux. It has a Flutter UI over a C++20 engine (Open CASCADE for geometry, Filament for rendering).

**Status: Milestone 7.** Working today:
- **Part:** sketches with constraints, extrude, revolve, sweep, loft, holes to standard sizes, patterns, mirror, fillet, chamfer, shell, draft and combine, with a history you can edit. STEP and IGES parts to go on working on, STL and OBJ to look at. A view cut open, materials and mass. STL and STEP export.
- **Assemblies:** parts put together by their faces and holes, dragged as far as they can move.
- **Sheets:** views and sections of a part, or views of a drawing or plan, on paper at a scale, with dimensions, hole notes, parts lists and title blocks that follow the model.
- **Draft:** 2D drawing with typed coordinates, snaps, units (mm to feet and inches), expressions and variables, dimensions, hatches, layers and blocks. Geometric constraints and driving dimensions.
- **Plan:** walls, doors, windows, rooms with areas, furniture and automatic dimensions, on any number of floors, with stairs, beams, slabs and roofs. A 3D view you can walk through, up the stairs too. Pictures to trace, and other drawings linked in.
- **Files:** `.aiocad` with crash recovery; DXF import and export; DWG import (export is experimental); PDF to scale, a page for each sheet.

No builds are released yet: CI builds the app for all five platforms, and [`docs/KNOWN_GAPS.md`](docs/KNOWN_GAPS.md) says what is missing or not yet tried on real devices.

- Product brief: [`PROMPT.md`](PROMPT.md)
- Decisions (stack, licensing, DWG): [`docs/DECISIONS.md`](docs/DECISIONS.md)
- Architecture: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- Known gaps: [`docs/KNOWN_GAPS.md`](docs/KNOWN_GAPS.md)
- Current plan and demo: [`docs/plans/M7.md`](docs/plans/M7.md), [`docs/demos/M7.md`](docs/demos/M7.md)
- Build instructions: [`CLAUDE.md`](CLAUDE.md#build-commands-linux-host)

## Layout
```
core/        C++ engine (geometry, rendering, C ABI)   bindings/   C header + ffigen config
app/         Flutter app + aiocad_viewport plugin      tools/      dependency build scripts
third_party/ pinned versions + licence manifest         docs/       ADRs, plans, demos
```

## Licence
AIO-CAD is free software under the [GNU General Public License v3.0 or later](LICENSE). Third-party components and their licences are listed in [`third_party/LICENSES.md`](third_party/LICENSES.md).
