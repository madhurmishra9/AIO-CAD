# AIO-CAD architecture

Status: M7 (advanced 3D). This document describes what exists **now** and the intended shape. Sections marked *(planned)* aren't built yet.

## Layers

```
┌────────────────────────────── Flutter app (app/) ──────────────────────────────┐
│  lib/src/ui/        start screen, document screen (adaptive), panels, dialogs  │
│                     (DXF/DWG report, PDF export), About                        │
│  lib/src/draft/     Draft tools, command line, snaps overlay, grips (M2)       │
│  lib/src/plan/      Plan tools: walls, openings, rooms, site, furniture,       │
│                     the 3D preview with Orbit/Walk (M3); floors, stairs,       │
│                     beams, slabs, roofs (M6b)                                  │
│  lib/src/part/      Part mode: features, the tree, measuring, export (M5);     │
│                     import, section view, materials, assemblies (M7)           │
│  lib/src/sheet/     sheets: tabs, new sheet, view and note tools (M6)          │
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
│  document/ entities, schema 9 types, transactions, undo/redo, listeners        │
│  expr/     expressions with units, variables, dependency order (M2)            │
│  geom2d/   2D curves, intersections, edits (trim, extend, offset, fillet),     │
│            regions (M2)                                                        │
│  draw2d/   drawing entities → strokes and fills: line types, stroke fonts,     │
│            dimensions, hatch patterns; spatial index, snaps (M2–M3)            │
│  plan/     walls → outlines and joins, openings, rooms and areas, automatic    │
│            dimensions, 3D meshes, walk collision, Plan to Draft (M3);          │
│            floors, stairs, roofs, linked drawings (M6b)                        │
│  media/    pictures: PNG and JPEG read for the view, kept as they came (M6b)   │
│  io/       .aiocad files, crash-safe save, thumbnails; DXF and DWG (libdxfrw), │
│            PDF                                                                 │
│  jobs/     worker pool, progress, cooperative cancel                           │
│  geom/     OCCT wrappers: shapes, meshing, STEP and IGES; checks of such files │
│            before OCCT reads them; readers for STL and OBJ (M7)                │
│  part/     sketches → areas → features → solids; names of faces and edges,     │
│            the rebuild engine, picking, measuring, STL and STEP (M5);          │
│            views: hidden lines and sections (M6); holes, repeats, sweeps,      │
│            lofts, imported parts, the section view, assemblies (M7)            │
│  sheet/    drawing sheets: views placed, dimensions that follow edges, tables, │
│            title blocks, automatic dimensions (M6)                             │
│  render/   Filament viewport (own render thread), DocumentView (solids,        │
│            2D drawings, plan meshes), Vulkan probe                             │
│  capi/     ABI implementation, error translation                               │
│  solver/   constraints on 2D geometry: PlaneGCS adapter, analysis, drags (M4); │
│            mates between the parts of an assembly, on Eigen (M7)               │
├─────────────────────────────── third party ────────────────────────────────────┤
│  OCCT 7.9.3, patched (shared; static in AIOCADCore.framework on Apple)         │
│  Filament 1.82.0 (static)   miniz, nlohmann/json, Clipper2, earcut (vendored)  │
│  libdxfrw (LibreCAD's fork, fetched and pinned)   GoogleTest (tests only)      │
│  PlaneGCS from FreeCAD and Eigen (fetched, pinned and patched; static)         │
└────────────────────────────────────────────────────────────────────────────────┘
```

## Threads

| Thread | Owner | What runs there |
|---|---|---|
| Dart UI isolate | Flutter | Widgets; cheap FFI calls (getters, camera input) |
| Platform main thread | Flutter embedder | Method-channel handlers (create/resize/dispose), texture registration |
| Render thread | `aiocad::render::Viewport` (one per viewport) | **All** Filament calls; frames are rendered on demand when something is dirty |
| Raster thread | Flutter | Calls `copy_pixels` (Linux), which reads the engine's front buffer under a mutex |
| Worker pool | core (`core/src/jobs`) | Save, serialize, load, import, export. Results reach Dart through `NativeCallable.listener` (ADR-009) |
| Part engine | `aiocad::part::Engine` (one per document with solids, started by the first step) | Rebuilds and meshes solids. OCCT keeps meshes and caches inside shapes, so anything else that uses them (picking, measuring, export) takes turns with it |

The viewport's public methods (`orbit`, `zoom`, `resize`, `setMesh`…) only post tasks to the render thread. `renderSync` and `setNativeWindow` block until the render thread has finished, which is used for tests and for safe surface hand-over on Android.

## Render surfaces (ADR-006)

- **Window mode** (Android): the swapchain is created on the platform's `ANativeWindow`. If the surface goes away (app in background), the swapchain is destroyed and nothing renders until a new surface arrives (`ac_viewport_set_native_window`).
- **Offscreen mode** (Linux, Windows, iOS, macOS): headless swapchain → `Renderer::readPixels` → flip rows → front buffer. `on_frame` notifies the platform, and the platform copies with `ac_viewport_copy_rgba` (on Apple into a pooled `CVPixelBuffer`). Zero copy is G3.
- **Backend choice:** a Vulkan probe (`core/src/render/vulkan_probe.cpp`) runs before the engine starts. Android uses Vulkan with a Vulkan 1.1 device and GLES otherwise. Linux and Windows need Vulkan; without it, viewport creation fails with "3D viewport unavailable: …", which the app shows while everything else keeps working. Apple uses Metal.

Materials are compiled at build time (`tools/build_materials.sh` → `core/tools/matgen`) and embedded in the core as C arrays (`core/cmake/bin2c.cmake`).

## Log and crash note (M8)
`AppLog` (`app/lib/src/services/app_log.dart`) writes a session's log at once, line by line. The engine's `ac_crash_log_start` installs handlers for crashes. They add the signal and the stack, as offsets in each library, to `crash.log`, and then let the system's own handling follow. They allocate nothing. At the next start both files become the report the start screen offers. Nothing is sent. The only use of the network in the app is `UpdateChecker`, which is off until the user switches it on.

## Libraries in a shipped app

| Platform | Files |
|---|---|
| Android (per ABI) | `libaiocad_core.so` (core + Filament static), `libaiocad_viewport_jni.so`, `libTK*.so` (OCCT), `libc++_shared.so` |
| iOS, macOS | `AIOCADCore.framework` (core + OCCT + Filament static, exports only `ac_*`) from `AIOCADCore.xcframework`, as a SwiftPM binary target or a CocoaPods vendored framework |
| Windows | `aiocad_core.dll` (built inside the Flutter runner's CMake) and the OCCT DLLs next to the exe |
| Linux bundle `lib/` | `libaiocad_core.so`, `libaiocad_viewport_plugin.so`, `libTK*.so*`, `libc++.so.1`, `libc++abi.so.1` (+`libunwind.so.1` if the toolchain needs it) |

The Linux core is built with clang + libc++ (Filament's prebuilts require it). The Flutter runner and the GTK plugin use the system C++ runtime and talk to the core only through the C ABI. All of them share one process symbol scope, though, and libstdc++ and libc++abi define the same Itanium ABI names (`__cxa_throw`, the personality routine, `std::exception_ptr`). So the runner links libc++abi and libc++ as its first dependencies, and every C++ exception, the engine's and the runner's, goes through libc++abi.

## Document model (M1, schema 9 since M8)

- **Entities:** a `Document` holds entities by 64-bit id. Ids are monotonic, never reused, and saved in the file. Each entity has a type, a name and typed properties: number with a unit kind, int, bool, string, colour, and ref. Each type's schema validates them (`core/src/document/schema.cpp`). M1's `box` became a sketch and an extrude in schema 5.
- **Transactions:** every change is a transaction of before/after entity snapshots, so one undo/redo mechanism serves every entity type. A label names it in the UI. A revision counter and the changed ids drive listeners: the viewport's `DocumentView`, and Dart's `AiocadDocument.changes`.
- **Files (ADR-013):** `.aiocad` is a zip of `manifest.json` (`format`, `schema`) and `document.json`, the drawing's pictures and imported 3D files as `media/<checksum>`, plus an optional `thumb.png` drawn on the CPU at save (start-screen thumbnails). It holds no solids (ADR-021). The loader treats every file as untrusted, with size limits, schema checks and reference validation, and migrates older schemas through an upgrade chain. Saves are crash-safe (temp file, fsync, rename, fsync of the directory; `MoveFileEx` on Windows). Where the folder refuses new files but the file is writable (the macOS sandbox grants only the chosen file), the temp file goes to the user's temporary folder and is renamed over the target; if that is refused too, the file is overwritten in place. A libFuzzer job fuzzes the loader.
- **App side:**
  - `Workspace` holds the open documents. A `DocumentSession` adds a title, path, selection and recovery key to an `AiocadDocument`, and makes every edit one labelled transaction.
  - Autosave writes each changed document into the recovery store every 30 s and when the app is paused or hidden. Start-up offers copies that are newer than their files.
  - Desktops open and save anywhere through system dialogs. Phones and tablets keep documents in app storage and import or export copies (G20).

`tests/fixtures/one_box.aiocad` is a schema 1 file and `schema2_drawing.aiocad` a schema 2 file; both must keep loading. The Linux CI screenshot checks open `one_box.aiocad`, a DXF fixture and `tests/fixtures/plan/house_20x30.aiocad`, the plan flow test's house (regenerated with `--dart-define=AIOCAD_SAVE_PLAN_TO=…`).

## Drafting (M2)

- Drawing entities (lines, arcs, circles, polylines, splines, ellipses, text, dimensions, hatches, blocks and inserts) are document entities like any other: one undo mechanism, one file format. Lengths and angles can be expressions over named variables (`expr/`, ADR-018; the 2D model is ADR-017); the core re-evaluates dependants in order after every change.
- `draw2d` turns entities into strokes and fills once per change; the renderer draws them in one Filament scene, and the same strokes feed picking, snaps (spatial index), thumbnails and PDF. Text is laid out in `text.cpp`: stroke fonts, or outline fonts in any script through HarfBuzz and SheenBidi (ADR-026).
- Tools live in Dart (`lib/src/draft`): a tool receives points, values and options from the command line, taps or the mouse, previews in a Flutter overlay, and commits one transaction through the session.

## Plans (M3, ADR-019)

- Plan objects are **semantic**: `wall`, `opening`, `room`, `column`, `plot`, `north_arrow` store what was chosen (a wall from here to there, `wall_ext` thick). `plan::build` derives the geometry after every change: wall outlines with their joins (Clipper2 unions), openings cut into them, enclosed spaces and their areas (carpet, built-up), the schedule. Derived geometry is never saved and never in the undo history.
- The same derived plan feeds the 2D symbols (`plan/drawing`), the automatic dimensions, the 3D preview meshes (earcut for slabs, `plan/mesh`; one mesh for each material and colour) and the walk camera's collision (`plan/walk`).
- **Plan to Draft** (`plan/to_drawing`) converts plan objects into ordinary drawing entities on `A-…` layers. *Export as drawing*, DXF, DWG and PDF export of a plan, and the plan's thumbnail all go through it, so other programs see lines, hatches, text and dimensions.

## Buildings (M6b, ADR-023)

- **A floor** is a `level` that owns what is on it, as a sheet does; the ground floor is the drawing itself. `plan::Floors` builds one `Floor` per storey and keeps those that didn't change, so an edit works out its own floor and, for stairs, the one above.
- **Stairs** (`plan/stairs`) are treads and landings along a path. That one list gives the symbol, the solid, the opening in the slab above and the steps one walks on.
- **Roofs** (`plan/roof`) come from moving the outline's edges inwards, slopes at speed 1 and gables at 0. The faces must add up to the outline, or the roof is shown flat and says why.
- **In 3D** each floor's model is built on its own and stacked at its height. What is on a hidden layer is left out, so hiding the roof's layer opens the house.
- **Walking** (`plan/walk`) keeps the walker's feet on steps, slabs and the land around the house. Edges higher than 600 mm hold it back.
- **Pictures** (`media/`) are stored once, under their SHA-256 checksum, byte for byte. The view decodes them at 4096 pixels at most, less when there are many; PDF embeds JPEGs as they are.
- **Linked drawings** (`plan/link`) are blocks whose source is `link:<path>`, with the file's checksum. *Update* reads the file and replaces what is in the block; every insert follows.

**Measured** on three floors with 900 walls and 50,000 lines (`RenderDraft.ThreeFloors`, software renderer): changing the floor takes 0.4 s, changing a wall 0.2 s in 2D and 0.3 s in 3D.

## Constraints (M4, ADR-008, ADR-020)

- **In the document:** a `constraint` entity has a kind and `anchors` (an object and a part of it: an end, the centre, a polyline's corner or side). A rule with a number is a `dimension` with anchors and `driving` set; its value is an ordinary property, so expressions and variables drive it. Hatches have anchors to their boundary too.
- **Commit order:** expressions are evaluated → anchors that lost their part are dropped (`document/attachments.cpp`) → constraints the edit touched are checked, and solved where they no longer hold (`keepRules`) → dimensions and hatches follow (`followGeometry`) → the result is validated and becomes one undo step. What was edited is kept as typed; the rest gives way. If that can't be done the commit is refused, and `ac_document_conflicts` names what is in the way. Opening a file never solves.
- **Solver adapter** (`solver/`): it knows nothing about documents. It merges shared points and coordinates, splits the rest into connected groups, solves each with PlaneGCS, and refuses a mirrored solution. Degrees of freedom, redundancy and what is still free come from our own analysis; drags use a small solver of our own that moves only free values.
- **In the app** (`lib/src/draft/constraint_ui.dart`, `rule_tools.dart`, `dim_tools.dart`): chips offer the constraints that fit the selection, glyphs show the ones there are, and the state chip and colours show what can still move. `RuleStates` works this out in the core on a worker thread after each change.
- **Limits:** 100,000 constraints per document, 3,000 values per connected group (G36).

## Parts (M5, ADR-012, ADR-021)

- **In the document:** `sketch`, `extrude`, `revolve`, `fillet`, `chamfer`, `shell` and `combine` are *steps*, and a `body` is what they work on. The document keeps the steps in one order and says where the rollback bar is. A sketch's curves, constraints and dimensions are ordinary drawing entities that name the sketch as their owner, so Draft's tools, snaps and solver work on them unchanged. Solids are derived, like a plan's outlines: they are never in the file or the undo history.
- **Names, not numbers.** A face is named after the step and the curve that made it (`"12/start"`, `"12/7:s1"`), an edge after the two faces it lies between. References store those names. A reference that no longer fits exactly one face or edge fails its step with a message; AIO-CAD never picks something close.
- **Rebuilding** (`part/build`, `part/engine`): an edit is stored at once and its solids follow on the engine's thread. Each step's result is remembered with everything it depended on, so only what changed is built again. A newer edit cancels the build under way and keeps its finished steps. A step that fails is marked and skipped. Curves projected from edges are brought up to date afterwards, as part of the edit that moved them.
- **Checking results:** OCCT can return a broken solid without an error. After every feature the new faces, how the whole closes up and its volume are checked (`part/features.cpp`).
- **When OCCT ends the app:** the engine keeps a file in the recovery folder while it builds, with the document in it if the build adds a step (`ac_part_set_guard`). One left over at the next start is offered for recovery and opens rolled back to the start, as does the document's own file. OCCT is built with its range checks on and patches for null shapes and handles (`third_party/patches/occt`), so that most of its mistakes are errors instead.
- **In the view:** bodies are drawn with their triangles' faces and edges known, so a tap finds a face, edge or body on the CPU (`part/pick`). Edges are ribbons with a width in pixels.
- **Export** (`part/export`, `geom/scene_file`): STL is checked for gaps. STEP and IGES keep names and colours. glTF (`.glb`, metres) and OBJ (a zip with its colours) are written by our own code from the same meshes, and also hold a plan (`plan/scene`).
- **Fuzzing:** `core/fuzz/part_fuzz.cpp` builds random trees of steps and checks that every result is sound and the same when built from nothing.

### More steps (M7, ADR-024)

- **Holes, sweeps and lofts** (`part/forms`), **patterns, mirrors and slanted faces** (`part/repeat`) are steps like the others. A repeat moves the *tool* that a step added or cut, puts all copies into one solid and applies that once. The copies' faces are called `20<7/12*3>`: the third copy, by step 20, of face `7/12`.
- **Two edges between the same two faces**, as the rims of a groove, are told apart by where they are. While the part is as it was, that is exact. After an edit the reference must clearly fit one of them, or the step says it can't tell.
- **Imported parts** (`part/import`, `geom/exchange`): the STEP or IGES file is in the document and read again when the part is built. `geom/exchange_check` looks at a file before OCCT does: size, number of records, and numbers no real part has. The part engine keeps what it read, by checksum.
- **STL and OBJ** (`geom/mesh_file`) have readers of our own and stay triangles.
- **Parts of another document** (`part/insert`) are copied with everything their steps need: sketches, variables, files. Names in references are changed to the new ids.
- **The section view** cuts copies of the solids on the part engine's thread and is never in the document. The last cut stays until the new one is there.

### Assemblies (M7, ADR-024)

- **In the document:** an `assembly` owns `instance`s (a body, a place, fixed or not) and `mate`s (two faces, round faces or edges, on two instances).
- **Solving** (`solver/mates`): six numbers per loose part, least squares from where the parts are now. If they don't all hold, mates are added one after the other, and those that can't hold with the ones before them are marked. The freedom left is the rank of what remains, which the list shows as "Can move in 3 ways".
- **Solved places are stored** in the edit that moved the parts (`Document::amend`), so undo takes both back and a file shows the same without solving.
- **Dragging** pulls one point of a part towards the finger, as far as the mates that hold let it. It is on screen only until the finger lifts.
- **Solids are placed, not rebuilt:** an instance is its body's solid with a transformation, and shares its triangles' work.

## Sheets (M6, ADR-022)

- **In the document:** a `sheet` owns ordinary drawing entities in millimetres of paper, so Draft's tools, snaps and undo work on it. A `view` places a window on the drawing, or the part from a direction, at a scale. Dimensions, leaders and centre marks on a view have their points in the view's own coordinates: they move with it and show true sizes.
- **Lines of a part's view** (`part/view`) are derived like the solids. The part's edges and the outlines of its curved faces are cut where they cross in the view, and each piece is tested against the part's triangles for something in front of it. Straight lines, circles and ellipses stay exact. Every line keeps the name of its edge (ADR-012). A section cuts a copy of the solid first.
- **What follows what** (`sheet/attach`): after a rebuild, points on a view are found again from the names of their edges, corners and faces. If one is gone, the object stays where it was and is marked `lost`. Projected views and sections stay in line with the view they were made from.
- **One set of pieces for all outputs** (`sheet/drawing`, `sheet/pieces`): the screen, PDF pages and DXF layouts are drawn from the same strokes. In DXF, views of the drawing are viewports and views of a part plain lines in paper space (`sheet/to_drawing`).
- **Views, tables and notes of assemblies and holes (M7):** a view can show an assembly, a table can list its parts with their mass, and a leader with the note `hole` says what the hole step under it makes and how many of them the part has.
- **Only the sheet on show is kept up to date** (`ac_viewport_set_sheet`); exports draw every sheet's views themselves.
- **Fuzzing:** `core/fuzz/view_fuzz.cpp` draws random parts and compares what is visible with rays against the exact surfaces.

## Interchange (M2–M7)

- **Floors and pictures in DXF:** the ground floor is drawn where it is, and each other floor is a block beside it. Pictures are IMAGE records that point to files written next to the DXF (G42).
- **DXF and DWG** go through libdxfrw (ADR-016, ADR-005). One reader maps libdxfrw's entities onto ours; DXF records we don't model are kept as `dxf_raw` (with their handles remapped on export) and written back to DXF (G26, G27). The writer is one template over libdxfrw's DXF and DWG writers. DWG export is experimental and keeps nothing raw (G6, G29).
- **PDF, SVG and PNG** (`io/pdf`) are pages at a chosen paper size and scale, made of the same strokes and fills as the screen, with an optional room schedule; or a page cut to the drawing; or each sheet at its true size (G35). A PDF can spread a drawing over several pages that overlap by 10 mm. The PNG is drawn on the CPU, as the preview is. A picture of the 3D view is rendered once more off screen (`Viewport::picture`).
- Every importer treats its input as untrusted: size limits, and libFuzzer targets (`core/fuzz`) run with ASan/UBSan in CI. Imports run in the app's process, after an autosave of every open document (G30).
- CI checks exports with independent readers: ezdxf's audit and LibreCAD for DXF, LibreDWG's `dwg2dxf` for DWG, and qpdf and poppler for PDF, gmsh for STEP and IGES, trimesh for glTF and OBJ.
