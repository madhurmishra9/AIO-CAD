# AIO-CAD

One offline-first CAD app for **3D parts**, **2D drafting (DXF)** and **floor plans**, for Android, iOS, macOS, Windows and Linux. It has a Flutter UI over a C++20 engine (Open CASCADE for geometry, Filament for rendering).

![A floor plan with its 3D view](docs/images/plan.png)

What it does:
- **Part:** sketches with constraints, extrude, revolve, sweep, loft, holes to standard sizes, patterns, mirror, fillet, chamfer, shell, draft and combine, with a history you can edit. STEP and IGES parts to go on working on, STL and OBJ to look at. A view cut open, materials and mass. STL and STEP export.
- **Assemblies:** parts put together by their faces and holes, dragged as far as they can move.
- **Sheets:** views and sections of a part, or views of a drawing or plan, on paper at a scale, with dimensions, hole notes, parts lists and title blocks that follow the model.
- **Draft:** 2D drawing with typed coordinates, snaps, units (mm to feet and inches), expressions and variables, dimensions, hatches, layers and blocks. Geometric constraints and driving dimensions.
- **Plan:** walls, doors, windows, rooms with areas, furniture and automatic dimensions, on any number of floors, with stairs, beams, slabs and roofs. A 3D view you can walk through, up the stairs too. Pictures to trace, and other drawings linked in.
- **Files:** `.aiocad` with crash recovery; DXF import and export; DWG import (export is experimental); PDF to scale, a page for each sheet; IGES, OBJ, glTF, SVG and PNG export.
- **Everywhere:** touch, stylus, mouse and keyboard; a [guide](docs/guide/README.md) inside the app; no account, no ads, no data collected.

## Installing
Packages are under [Releases](https://github.com/madhurmishra9/aio-cad/releases) once a version is published:

| System | Package | Needs |
|---|---|---|
| Android | `.apk` | Android 8, 64-bit |
| Windows | installer (`.exe`) | Windows 10, 64-bit; Vulkan for 3D |
| macOS | `.dmg` | macOS 12, Apple Silicon |
| Linux | Flatpak, AppImage or `.tar.gz` | 64-bit Intel or AMD; Vulkan for 3D. AppImage and archive: glibc 2.38 (Ubuntu 24.04, Debian 13) and GTK 3 |

iOS is built and tested, but not offered yet ([why](docs/RELEASING.md#ios)). [`docs/KNOWN_GAPS.md`](docs/KNOWN_GAPS.md) says what is missing or not yet tried on real devices.

## Reading on
- Product brief: [`PROMPT.md`](PROMPT.md)
- Decisions (stack, licensing, DWG): [`docs/DECISIONS.md`](docs/DECISIONS.md)
- Architecture: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- Known gaps: [`docs/KNOWN_GAPS.md`](docs/KNOWN_GAPS.md)
- Current plan and demo: [`docs/plans/M8.md`](docs/plans/M8.md), [`docs/demos/M8.md`](docs/demos/M8.md)
- Making a release: [`docs/RELEASING.md`](docs/RELEASING.md)
- Build instructions: [`CLAUDE.md`](CLAUDE.md#build-commands-linux-host)

## Layout
```
core/        C++ engine (geometry, rendering, C ABI)   bindings/   C header + ffigen config
app/         Flutter app + aiocad_viewport plugin      tools/      dependency build scripts
third_party/ pinned versions + licence manifest         docs/       ADRs, plans, demos
```

## Licence
AIO-CAD is free software under the [GNU General Public License v3.0 or later](LICENSE). Third-party components and their licences are listed in [`third_party/LICENSES.md`](third_party/LICENSES.md).
