// SPDX-License-Identifier: GPL-3.0-or-later
// Roofs over any outline of straight walls (ADR-023). Each edge of the outline moves inwards at its
// own speed, a gable's at 0; the area an edge sweeps is its slope (a weighted straight skeleton).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "plan/plan.h"

namespace aiocad::plan {

constexpr size_t kMaxRoofEdges = 200;

// The plane z = z0 + slope · p.
struct Plane {
  double z0 = 0;
  Vec2 slope;
  double at(Vec2 p) const { return z0 + slope.x * p.x + slope.y * p.y; }
};

struct RoofFace {
  Ring ring;    // anticlockwise, on the plan
  Plane under;  // its underside
  int edge = -1;
};

struct RoofGeometry {
  EntityId id = 0;
  EntityId layer = 0;
  std::vector<RoofFace> faces;
  std::vector<Ring> eaves;  // the outlines with the overhang
  std::vector<Ring> walls;  // and without: what the roof stands on
  std::vector<std::pair<Vec2, Vec2>> folds;  // ridges, hips and valleys
  double base = 0;          // where it stands
  double thickness = 150;   // measured upright
  double top = 0;           // its highest point
  std::string problem;      // why it is shown flat
};

RoofGeometry roofOf(const Roof& r, const Plan& plan, double ceiling);

// For tests: the faces of an anticlockwise outline whose edges move inwards at `speeds` (0 or
// more), one per edge, as rings on the plan; empty if it can't be closed.
std::vector<Ring> skeletonFaces(const Ring& outline, const std::vector<double>& speeds);

}  // namespace aiocad::plan
