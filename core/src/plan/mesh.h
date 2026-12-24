// SPDX-License-Identifier: GPL-3.0-or-later
// The plan's 3D preview (M3, docs/plans/M3.md "3D preview"): walls extruded with their openings
// cut, sill and lintel blocks, door leaves open at 30°, window frames and glass, columns, a floor
// slab under the building, and furniture. 2D polygon operations and extrusion only, no
// OCCT, so a rebuild stays in milliseconds.
#pragma once

#include <cstdint>
#include <set>
#include <vector>

#include "draw2d/drawing.h"
#include "geom/mesh_data.h"
#include "plan/building.h"
#include "plan/plan.h"

namespace aiocad::plan {

enum class Surface { Wall, Column, Slab, Door, Frame, Glass, Furniture, Stair, Beam, Roof, Fabric, Ceramic, Metal };
constexpr int kSurfaceCount = 13;

// The colour each surface is shown in, 0xRRGGBBAA (sRGB). Glass is the only translucent one.
uint32_t surfaceColour(Surface s);

// An upright solid: an outline, perhaps with a hole, from one height to another.
struct Solid {
  Ring ring;  // anticlockwise
  Ring hole;  // clockwise, or empty
  double bottom = 0, top = 0;
  Surface surface = Surface::Furniture;
  bool operator==(const Solid&) const = default;
};

// A placed block with a height (a library item): its footprint and height, in mm, and what it is
// made of: the library's own look (furniture.h), or for other blocks a box.
struct Furniture {
  EntityId id = 0;  // the insert
  EntityId layer = 0;
  Ring footprint;   // anticlockwise
  double height = 0;
  std::vector<Solid> solids;
  bool operator==(const Furniture&) const = default;
};

// Inserts on a floor (0: in model space) whose block has a height: the box around the block's lines, polylines,
// circles and arcs, placed as the insert places them.
std::vector<Furniture> furnitureOf(const draw2d::Scene& scene, EntityId floor = 0);

struct Model3D {
  geom::Mesh parts[kSurfaceCount];  // indexed by Surface; empty meshes for surfaces not present
  const geom::Mesh& operator[](Surface s) const { return parts[int(s)]; }
};

// Layers whose objects are left out. An opening on one leaves its hole in the wall.
using Hidden = std::set<EntityId>;

// The preview: z up, the floor at z = 0, the slab below it (`slabThickness`, 0 for none).
Model3D model3d(const Input& in, const Plan& plan, const std::vector<Furniture>& furniture, double slabThickness,
                const Hidden& hidden = {});

// A floor with all that belongs to it, its floor at z = 0: also its slab with the stairwells in it,
// slabs, stairs, beams, roofs and the walls that reach up to them.
Model3D model3d(const Floor& floor, const std::vector<Furniture>& furniture, const Hidden& hidden = {});
// `add` on top of what is there, `up` mm higher.
void append(Model3D& to, const Model3D& add, double up);

}  // namespace aiocad::plan
