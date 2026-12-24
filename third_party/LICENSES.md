# Third-party components

The manifest required by ADR-004. AIO-CAD itself is GPL-3.0-or-later (`LICENSE`), and every component must be GPL-3 compatible. Every library compiled into, linked with or shipped by AIO-CAD must be listed. Test-only and build-only tools are listed separately and never shipped.

## Shipped

| Component | Version | Licence | Linking | Notes |
|---|---|---|---|---|
| Open CASCADE Technology (OCCT) | 7.9.3 | LGPL-2.1 + Open CASCADE exception 1.0 | shared on Linux, Android and Windows; **static** inside `AIOCADCore.framework` on macOS and iOS (ADR-003 Apple note; the whole app is GPL-3 with full source, ADR-004) | **Modified:** `third_party/patches/occt` turns the use of null shapes and null handles, failed allocations, and trims that are not numbers into errors. Source: https://github.com/Open-Cascade-SAS/OCCT/tree/V7_9_3 |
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
| Clipper2 (C++ library, `CPP/Clipper2Lib`) | 2.0.1 (tag `Clipper2_2.0.1`, commit `21ebba0`) | BSL-1.0 | static (vendored, `third_party/clipper2`) | Plan mode: wall outlines and openings (polygon booleans); hatch clipping. Unmodified |
| earcut.hpp (Mapbox) | 3.2.5 (tag `v3.2.5`, commit `9026965`) | ISC | header-only (vendored, `third_party/earcut`) | triangulating fills: wall poché, hatches, and the 3D plan preview. Unmodified |
| stb_image (Sean Barrett) | 2.28, with Debian's security fixes | MIT or public domain | single header (vendored, `third_party/stb`), built for PNG and JPEG only | reading pictures placed in a drawing (M6b). As Debian ships it, with one line of ours: nothing is copied for empty chunks |
| nlohmann/json | 3.12.0 | MIT | header-only (vendored, `third_party/nlohmann_json`) | `.aiocad` JSON members |
| libdxfrw (LibreCAD's in-tree fork, `libraries/libdxfrw`) | LibreCAD `947d616` (upstream base 89b762b) | GPL-2.0-or-later, used under GPL-3 | static, built from source (`tools/fetch_libdxfrw.sh`, checksum-pinned in `versions.env`) | DXF import and export (ADR-016). Unmodified |
| PlaneGCS (FreeCAD, `src/Mod/Sketcher/App/planegcs`) | FreeCAD 26.3, `bdfd04f` | LGPL-2.1-or-later | static, built from source (`tools/fetch_planegcs.sh`, checksum-pinned in `versions.env`); the whole app is GPL-3 with full source (ADR-008) | 2D constraint solver (M4). **Modified:** `third_party/patches/planegcs` removes its FreeCAD and Boost includes and adds a cancel hook |
| Eigen | 3.4.1 (commit `d71c30c`) | MPL-2.0 (built with `EIGEN_MPL2_ONLY`) | header-only, fetched with PlaneGCS | linear algebra for PlaneGCS. Unmodified |
| HarfBuzz | 15.2.0 (commit `ed51d20`) | MIT (Old MIT) | static, built from source (`tools/fetch_text_libs.sh`, checksum-pinned in `versions.env`) | shaping text and reading the outlines of letters (ADR-026). Unmodified |
| SheenBidi | 3.1.0 (commit `ad1e91b`) | Apache-2.0 | static, built from source (`tools/fetch_text_libs.sh`) | right-to-left text (ADR-026). Unmodified |
| Noto fonts (Sans regular and bold; Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam, Arabic, Hebrew, Thai) | `notofonts.github.io`, 2026-12-24 | OFL-1.1 (GPL-compatible for embedding; not sold by themselves) | embedded in the core (vendored, `third_party/fonts/noto`) | drawing text (ADR-026). Unmodified |
| LibreCAD stroke font `standard.lff` (ISO 3098-2, by Rallaz) | LibreCAD `947d616` | GPL-2.0-or-later | embedded in the core (vendored, `third_party/fonts`) | drawing text (ADR-007 amendment) |
| LibreCAD stroke font `simplex.lff` (Roman Simplex) | LibreCAD `947d616` | public domain (Hershey) + GPL-2.0-or-later (latin 1 and extended A additions) | embedded in the core (vendored, `third_party/fonts`) | drawing text. The Hershey Fonts were originally created by Dr. A. V. Hershey while working at the U. S. National Bureau of Standards. The format of the font data in this distribution was originally created by James Hurt, Cognition, Inc. (`third_party/fonts/HERSHEY-NOTICE.txt`) |
| LibreCAD hatch patterns (`librecad/support/patterns`, 19 of them) | LibreCAD `947d616` | GPL-2.0-or-later, used under GPL-3 | embedded in the core as line families (`core/src/draw2d/hatch_patterns.inc`, generated by `tools/gen_hatch_patterns.py`) | named hatch patterns: ANSI31/37, brick, concrete, earth, sand, grass, tiles and others (M3) |

## Planned (not yet included)

| Component | Licence | Milestone |
|---|---|---|
| LibreDWG | GPL-3.0-or-later (built from source, all targets; left out of iOS App Store builds) | after M2 (ADR-005) |
| FreeType / HarfBuzz (TrueType text, KNOWN_GAPS G22) | FTL / MIT | M6 |

## Build and test only (never shipped)

| Component | Licence | Use |
|---|---|---|
| GoogleTest | BSD-3-Clause | C++ unit tests |
| ezdxf 1.4.5 (Python) | MIT | `tools/gen_dxf_corpus.py` writes the DXF test files; `tools/ci/audit_dxf.py` checks exports in CI; `tools/gen_aci_table.py` took the AutoCAD colour index palette (RGB values, `core/src/io/dxf_aci.cpp`) from it |
| ezdxf test file `acad_table_with_blk_ref.dxf` (from ezdxf 1.4.5's `integration_tests/data`) | MIT, © 2020 Manfred Moitzi (`tests/fixtures/dxf/ezdxf-LICENSE.txt`) | `tests/fixtures/dxf/ezdxf_acad_table_r2018.dxf`, unmodified: a third-party R2018 file with a table, for the DXF round-trip test |
| LibreCAD 2.2 (Ubuntu package, GPL-2.0-or-later) | GPL-2.0-or-later | CI opens DXF exports with `librecad dxf2pdf` (`tools/ci/librecad_check.sh`) |
| poppler-utils (Ubuntu package: `pdftoppm`, `pdfinfo`) | GPL-2.0-or-later | the PDF tests render exported pages and check their scale (`core/tests/model/pdf_test.cpp`) |
| qpdf (Ubuntu package) | Apache-2.0 | the PDF tests run `qpdf --check` on exported files |
| LibreDWG 0.13.3 (GNU release tarball, checksum-pinned in `versions.env`, built by `tools/build_libredwg.sh`) | GPL-3.0-or-later | CI's Linux job: `dwg2dxf` reads back the DWG files AIO-CAD writes (`Dwg.LibreDwgReadsTheSameDrawing`), and the release's `test/test-data` DWG files are the import corpus (`Dwg.Corpus`). Never shipped, not in the repository |
| libFuzzer (LLVM) | Apache-2.0 WITH LLVM-exception | fuzz targets in `core/fuzz` |
| ffigen | BSD-3-Clause | generating Dart bindings |
| Filament `libfilamat` (host) | Apache-2.0 | `core/tools/matgen` material compiler |
| Mesa lavapipe | MIT | software Vulkan for headless render tests |
| Flutter `integration_test`, `flutter_driver` (SDK) | BSD-3-Clause | integration tests on devices, simulators and desktops |
