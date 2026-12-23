// SPDX-License-Identifier: GPL-3.0-or-later
// Hatches that follow their boundary (G31): where a hatch's loops come from, and what they become
// when the objects that bound it change.
#pragma once

#include <optional>
#include <vector>

#include "document/anchors.h"
#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {

struct Boundary {
  Points vertices;  // w: bulge
  Numbers loops;    // vertices in each closed loop
  Anchors anchors;  // the objects that bound it; empty if some of them can't be attached to
};

// The closed region around `pick` among `objects`, found within `tolerance`. Circles and arcs are
// followed exactly, ellipses and splines within a ten-thousandth of the region's size. nullopt if
// no closed region surrounds it.
std::optional<Boundary> boundaryAt(const std::vector<Entity>& objects, geom2d::Vec2 pick, double tolerance);

// The insides of closed objects (closed polylines, circles, whole ellipses and closed splines),
// one loop each. Throws Error(InvalidArgument) for anything else.
Boundary boundaryOf(const std::vector<Entity>& objects, double tolerance);

// Whether it follows (HatchState in value.h).
HatchState hatchState(const Entity& hatch, const FindEntity& find);

// The outline of `after`, a hatch whose outline is still that of `before`, when the objects it is
// attached to have become what `now` finds. The region is the one that most of the old outline
// still bounds. nullopt if there is none.
std::optional<Boundary> followBoundary(const Entity& before, const FindEntity& was, const Entity& after,
                                       const FindEntity& now);

}  // namespace aiocad::doc
