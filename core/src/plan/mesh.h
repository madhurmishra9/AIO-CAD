// SPDX-License-Identifier: GPL-3.0-or-later
// The plan's 3D preview (M3, docs/plans/M3.md "3D preview"): walls extruded with their openings
// cut, sill and lintel blocks, door leaves open at 30°, window frames and glass, columns, a floor
// slab under the building, and furniture as boxes. 2D polygon operations and extrusion only, no
// OCCT, so a rebuild stays in milliseconds.
#pragma once

#include <cstdint>
#include <vector>

#include "draw2d/drawing.h"
#include "geom/mesh_data.h"
#include "plan/plan.h"

namespace aiocad::plan {

enum class Surface { Wall, Column, Slab, Door, Frame, Glass, Furniture };
constexpr int kSurfaceCount = 7;

// The colour each surface is shown in, 0xRRGGBBAA (sRGB). Glass is the only translucent one.
uint32_t surfaceColour(Surface s);

// A placed block with a height (a library item): its footprint and height, in mm.
struct Furniture {
  EntityId id = 0;  // the insert
  Ring footprint;   // anticlockwise
  double height = 0;
};

// Inserts in model space whose block has a height: the box around the block's lines, polylines,
// circles and arcs, placed as the insert places them.
std::vector<Furniture> furnitureOf(const draw2d::Scene& scene);

struct Model3D {
  geom::Mesh parts[kSurfaceCount];  // indexed by Surface; empty meshes for surfaces not present
  const geom::Mesh& operator[](Surface s) const { return parts[int(s)]; }
};

// The preview: z up, the floor at z = 0, the slab below it (`slabThickness`, 0 for none).
Model3D model3d(const Input& in, const Plan& plan, const std::vector<Furniture>& furniture, double slabThickness);

}  // namespace aiocad::plan
