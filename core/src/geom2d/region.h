// SPDX-License-Identifier: GPL-3.0-or-later
// Closed regions in a drawing (M3, the Hatch tool): the face of the arrangement of curves that
// surrounds a point, with the separate closed shapes inside it as islands.
#pragma once

#include <optional>
#include <vector>

#include "geom2d/geom2d.h"

namespace aiocad::geom2d {

struct RegionLimits {
  size_t maxSegments = 500000;  // after tessellation; more throws Error(InvalidArgument)
};

// The loops of the smallest closed region around `pick` bounded by `curves`: the outer loop
// first (counter-clockwise), then the outer loops of the shapes inside it (islands). Curves are
// followed within `tolerance`; ends within a millionth of the drawing's size join. Dangling
// pieces are ignored. Nothing if no closed region surrounds the pick.
std::optional<std::vector<std::vector<Vec2>>> regionAt(const std::vector<Curve>& curves, Vec2 pick, double tolerance,
                                                      const RegionLimits& limits = {});

// Signed area of a closed loop (counter-clockwise > 0).
double signedArea(const std::vector<Vec2>& loop);
// Even-odd point in polygon.
bool insideLoop(const std::vector<Vec2>& loop, Vec2 p);

}  // namespace aiocad::geom2d
