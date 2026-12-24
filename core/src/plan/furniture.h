// SPDX-License-Identifier: GPL-3.0-or-later
// What the library's furniture looks like in 3D (M6b): each item is a handful of boxes and
// cylinders in a few materials. Kept in the engine, by the item's id, so that files stay small and
// drawings made before it show it too.
#pragma once

#include <string_view>
#include <vector>

#include "geom2d/geom2d.h"
#include "plan/mesh.h"

namespace aiocad::plan {

// The solids of a block that came from the library ("library:<id>"), in the block's coordinates:
// fitted to the box around its drawing and to its height, so a block that was edited stays right.
// Empty for a block that is none of the library's.
std::vector<Solid> furnitureSolids(std::string_view source, const geom2d::Box2& box, double height);

// The ids known here (tests compare them with the library's).
std::vector<std::string_view> furnitureModels();

}  // namespace aiocad::plan
