// SPDX-License-Identifier: GPL-3.0-or-later
// What dimensions measure, and how attached ones follow their geometry (ADR-020). The definition
// points of each kind are described in draw2d/dimension.h.
#pragma once

#include <optional>
#include <vector>

#include "document/anchors.h"
#include "document/value.h"

namespace aiocad::doc {

// What a dimension measures: a length in mm, or an angle in degrees. NaN if its points are
// degenerate.
double measure(const Entity& dimension);

// The angular sector holding p3: its start angle and CCW sweep (radians), and whether it starts
// on the p1 leg. False for degenerate points.
bool angularSector(const Points& p, double* start, double* sweep, bool* fromP1 = nullptr);

// The points of an attached dimension on its geometry as it is now. The dimension line, arc and
// text keep their place relative to what is measured. nullopt: it isn't attached, or there is
// nothing to measure (the two points are the same).
std::optional<Points> followedPoints(const Entity& dimension, const FindEntity& find);
// The same for one that measures these: each a point, a curve or both (a circle and its centre).
struct Measured {
  std::optional<geom2d::Vec2> point;
  std::optional<geom2d::Curve> curve;
};
std::optional<Points> followedPoints(const Entity& dimension, const std::vector<Measured>& on);

}  // namespace aiocad::doc
