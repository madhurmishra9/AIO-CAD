# AIO-CAD

One offline-first CAD app for **3D parts**, **2D drafting (DXF)** and **floor plans**, for Android, iOS, macOS, Windows and Linux. It has a Flutter UI over a C++20 engine (Open CASCADE for geometry, Filament for rendering).

**Status: Milestone 0 (feasibility).** The app is currently a single spike page that loads the engine, runs an OCCT kernel check and shows an orbitable cube rendered by Filament inside a Flutter `Texture` (Android and Linux).

- Product brief: [`PROMPT.md`](PROMPT.md)
- Decisions (stack, licensing, DWG): [`docs/DECISIONS.md`](docs/DECISIONS.md)
- Architecture: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- Known gaps: [`docs/KNOWN_GAPS.md`](docs/KNOWN_GAPS.md)
- Current plan and demo: [`docs/plans/M0.md`](docs/plans/M0.md), [`docs/demos/M0.md`](docs/demos/M0.md)
- Build instructions: [`CLAUDE.md`](CLAUDE.md#build-commands-linux-host)

## Layout
```
core/        C++ engine (geometry, rendering, C ABI)   bindings/   C header + ffigen config
app/         Flutter app + omnicad_viewport plugin      tools/      dependency build scripts
third_party/ pinned versions + licence manifest         docs/       ADRs, plans, demos
```

## Licence
AIO-CAD is free software under the [GNU General Public License v3.0 or later](LICENSE). Third-party components and their licences are listed in [`third_party/LICENSES.md`](third_party/LICENSES.md).
