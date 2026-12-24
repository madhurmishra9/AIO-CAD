# M6b plan: Building elements and underlays

**Status:** approved in advance. The owner put this milestone right after M6 (Decision 1 of `docs/plans/M6.md`), and on 2026-12-24 approved M7, M8 "along with all steps that follow". Each plan is still written before its code. Licence changes, anything paid, dropped requirements and store publishing are still asked first.

## Context
Plan mode has one storey, no stairs, no roof, and furniture drawn as boxes in 3D (G33). A scan of an old plan can't be traced, and another drawing can't be shown underneath (brief 4.1 and 4.3).

**The target:** a two-storey house. Trace the ground floor from a photo of a sketch, copy it to the first floor, join them with a U-shaped stair, put a hip roof on top, walk from the front door up to the bedroom, and print both floors on one sheet.

## Scope: done when
1. **Floors:** any number, above and below the ground floor, each with a name, a storey height and a slab. Add, copy, reorder, delete. The 2D view shows one, with the one below faintly under it if wanted. 3D shows the building, or the building up to the floor in use.
2. **Stairs:** straight, L and U, turning left or right, with the number of steps from the storey height, and a warning when a step is steeper than is comfortable. The slab above gets its opening by itself.
3. **Slabs** by hand, for balconies and openings, besides each floor's own.
4. **Beams,** straight, under the slab: dashed on the plan.
5. **Roofs:** flat, shed, gable and hip over any outline of straight walls, with pitch, overhang and thickness.
6. **Furniture** looks like what it is in 3D.
7. **Walking** goes up and down the stairs.
8. **Images** as underlays: PNG and JPEG, placed, turned, faded, locked, and scaled by picking two points and typing their distance. They are saved in the file and printed.
9. **Linked drawings:** an `.aiocad` or `.dxf` file shown as one object that can't be edited here, and brought up to date on request.
10. Rooms, areas, schedules, automatic dimensions, sheets, PDF and DXF work per floor.
11. `building_flow_test` passes on every runner, CI is green, and `docs/demos/M6b.md` is written.

## Design

### Floors in the document (schema 7)
- **A `level` owns what is on it,** as a sheet or a sketch does. Draft's and Plan's tools, snaps, layers and undo then work on it without a second mechanism. Plan objects gain `owner`.
- **The ground floor is model space,** as in every file so far. Old files need no conversion, only a name and a storey height for it.
- A level has `order` (1, 2… above the ground floor, −1, −2… below it), `height` (floor to floor) and `slab_thickness`. **Its height above ground is the sum of the storeys between,** so changing one height moves everything above.
- Walls, columns and stairs with height 0 reach the slab above.

### New types
| Type | Holds |
|---|---|
| `level` | name, order, height, slab thickness, whether the floor below shows |
| `stair` | kind, position, direction, width, going, number of steps (0: from the height), turn, landing |
| `beam` | two ends, width, depth, how far below the slab |
| `slab` | outline, thickness, height; or an opening |
| `roof` | kind, outline (empty: from the walls), pitch, overhang, thickness, which edges are gables |
| `image` | the picture, position, size, rotation, fade |

- **Pictures** go into the `.aiocad` zip as they are, once each, named by their checksum.
- **A linked drawing** is a block whose `source` is the file. That reuses inserts, drawing, snaps and exports.

### Geometry (`core/src/plan/`)
- `plan::build` runs once per floor. Only the floor that changed is built again, and the one above when a stair changed.
- **Roofs** come from the outline moved inwards at each edge's own speed (a straight skeleton): sloping edges at speed 1, gables at 0. That gives hip and gable roofs over L- and U-shaped houses with one method.
- **Stairs** are treads and landings along a path, used for the symbol, the 3D view, the opening above and walking.

### Reading pictures
`stb_image` (public domain or MIT) reads PNG and JPEG, limited to those two, with limits on size. It joins the fuzzers. It is the only new dependency.

## Work sequence
1. Schema 7, `upgrade(6→7)`, fixtures, fuzz seeds, C ABI, Dart.
2. Floors in the engine: build, view, 3D, schedule, dimensions, copies.
3. Floors in the app: the floor switcher, adding and copying, the floor below.
4. Stairs: geometry, symbol, 3D, opening, tool.
5. Beams and slabs.
6. Roofs.
7. Walking on several floors.
8. Furniture in 3D.
9. Images, in the view, PDF, DXF (as IMAGE records only when the picture is saved beside the file), calibration.
10. Linked drawings.
11. Sheets, PDF and DXF of floors: a drawing view shows a chosen floor; a DXF gets one block per upper floor beside the ground floor.
12. `building_flow_test`, fuzzing, CI, docs, `docs/demos/M6b.md`.

## Risks and fallbacks
- **Roofs over odd outlines** can make the skeleton fail. Every result is checked: the faces' areas must add up to the outline's. If they don't, the roof says so and shows flat. A fuzzer compares it on random outlines. A prototype closed all of 5,000 test outlines: 2,000 random ones as hips, and 3,000 house shapes (rectangles, L, T, U and Z, stretched and turned) with random gables.
- **The renderer has one place for a plan's meshes.** Floors multiply them; the 50,000-entity benchmark is repeated with three floors.
- **Pictures are large.** At most 40 megapixels and 32 MB each. They are shrunk for the view, never in the file.

## Not in this milestone
- Curved stairs and walls, dormers, wall layers, IFC, structural calculation.

## The brief, checked line by line
I compared the brief with what exists, so that nothing is missed at the end. Besides what M6b, M7 and M8 already name:

| Brief | Missing | Goes to |
|---|---|---|
| 4.2, 4.3 | Drawing ellipses, splines, polygons and slots (they are shown and edited, but no tool draws them) | M7, first step: sweeps need splines |
| 4.1 | Import of STEP, IGES, STL and OBJ | M7 |
| 4.1 | Export of IGES, OBJ, glTF, PNG and SVG | M8 |
| 4.1 | Groups | M8 |
| 4.3 | Several dimension styles | M8 |
| 5 | Three-finger undo and redo; snap preview while a stylus hovers; right-click menus checked everywhere | M8 |
| 4.4 | Everything in this plan | M6b |
| 5, 8 | Performance budgets on a real phone, store builds, user guide | M8; some of it needs the owner's devices and accounts |

## Execution log
All twelve steps were built on 2026-12-24.

- **1–4, 7. Floors, stairs, walking.** As planned. A floor's own slab has no layer; everything else on it has.
- **5–6. Beams, slabs, roofs.** As planned. The gables are chosen by tapping the roof's edges.
- **8. Furniture** is made of up to a dozen upright solids per piece, from the library's own sizes.
- **9. Pictures.** Placed by two corners, made true to scale by two points and a length. A fuzzer reads damaged ones.
- **10. Linked drawings.** Only the drawing and the ground floor of the other file are shown (G43).
- **11. Sheets, PDF and DXF** by floor, as planned.
- **12.** `building_flow_test` traces a scan, draws and copies a floor, adds a stair and a hip roof, walks up, prints both floors on a sheet, saves and reopens. It runs on Linux (desktop size, phone size and without a 3D view), Android, macOS, iOS and Windows.

**Found on the way:**
- **Something drawn while zooming could stay invisible.** Zooming redraws curves, and an edit that arrived in the same moment was dropped if it was a straight line or a picture. In a test, 23 to 49 of 60 lines were lost. This was so since M2. Fixed, with that test.
- Listing variables failed if one had a unit raised to a power. Fixed.
- Dashes too fine to see are now drawn coarser in the drawing view, as the PDF did already.
- Hidden layers now hide in 3D too, which was promised for this milestone (G33).

**Checks.** 540 core tests. Eleven fuzzers without a crash, the loader's with 172,000 files, each linked twice. Three floors with 50,000 objects: `docs/ARCHITECTURE.md`, *Buildings*.
