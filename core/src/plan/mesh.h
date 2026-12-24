// SPDX-License-Identifier: GPL-3.0-or-later
// The plan's 3D preview (M3, docs/plans/M3.md "3D preview"): walls extruded with their openings
// cut, sill and lintel blocks, door leaves open at 30°, window frames and glass, columns, a floor
// slab under the building, and furniture. 2D polygon operations and extrusion only, no
// OCCT, so a rebuild stays in milliseconds.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "draw2d/drawing.h"
#include "geom/mesh_data.h"
#include "plan/building.h"
#include "plan/plan.h"

namespace aiocad::plan {

enum class Surface { Wall, Column, Slab, Door, Frame, Glass, Furniture, Stair, Beam, Roof, Fabric, Ceramic, Metal, Finish };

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
  // What is made of the same, in the same colour: the surface's own (0) or another. None is empty.
  using Key = std::pair<Surface, uint32_t>;
  std::map<Key, geom::Mesh> parts;
  const geom::Mesh& operator[](Surface s) const;  // in its own colour; an empty mesh if there is none
};
// 0xRRGGBBAA
uint32_t colourOf(const Model3D::Key& part);

// How objects look in 3D.
struct Look {
  // Layers whose objects are left out. An opening on one leaves its hole in the wall.
  std::set<EntityId> hidden;
  // Objects in a colour of their own instead of their surfaces' (panes stay glass); for a room its floor's.
  std::map<EntityId, uint32_t> colours;

  uint32_t of(EntityId id) const {
    const auto it = colours.find(id);
    return it == colours.end() ? 0 : it->second;
  }
  bool operator==(const Look&) const = default;
};
// From layers, plan objects and inserts. An object has the colour it was given itself, a room without one
// that of its finish. `byLayer`: all are in the colour they are drawn in, and rooms have none.
Look lookOf(const std::vector<const doc::Entity*>& entities, bool byLayer = false);

// The colour of a floor whose finish is called this ("Oak parquet", "tiles"), or 0.
uint32_t finishColour(std::string_view finish);

// The preview: z up, the floor at z = 0, the slab below it (`slabThickness`, 0 for none).
Model3D model3d(const Input& in, const Plan& plan, const std::vector<Furniture>& furniture, double slabThickness,
                const Look& look = {});

// A floor with all that belongs to it, its floor at z = 0: also its slab with the stairwells in it,
// slabs, stairs, beams, roofs and the walls that reach up to them.
Model3D model3d(const Floor& floor, const std::vector<Furniture>& furniture, const Look& look = {});
// `add` on top of what is there, `up` mm higher.
void append(Model3D& to, const Model3D& add, double up);

}  // namespace aiocad::plan
