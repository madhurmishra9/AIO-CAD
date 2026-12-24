// SPDX-License-Identifier: GPL-3.0-or-later
// Walking through the plan's 3D preview (M3): a circle that slides along the walls. Doorways and
// plain openings let it through; windows, walls and columns don't. Furniture doesn't block.
#pragma once

#include <utility>
#include <vector>

#include "plan/building.h"
#include "plan/plan.h"

namespace aiocad::plan {

constexpr double kWalkRadius = 200;      // mm: the walker's circle
constexpr double kEyeHeight = 1600;      // mm above the floor

struct Obstacles {
  std::vector<Region> solids;                      // walls less doorways, and columns
  std::vector<std::pair<Vec2, Vec2>> edges;        // every ring edge of `solids`
  bool empty() const { return edges.empty(); }
};
Obstacles obstaclesOf(const Input& in, const Plan& plan);

// Moves a circle of `radius` from `from` by `move`, sliding along obstacles it meets. A walker
// inside a solid (a plan edited under it) moves freely until it is out.
Vec2 walkStep(const Obstacles& o, Vec2 from, Vec2 move, double radius = kWalkRadius);

// Where a walk starts: inside the largest enclosed space, else in front of the building (its
// bounding box's bottom side, 3 m out), else the origin.
Vec2 walkStart(const Plan& plan);

// ---- on several floors: up and down the stairs, over slabs, and on the land around the house

constexpr double kStepUp = 450;   // what one can climb at once
constexpr double kDropDown = 600; // and drop; edges higher than that hold the walker back

struct WalkFloor {
  double floor = 0, ceiling = 3000;
  bool ground = false;  // the land goes on around it
  Obstacles obstacles;
  FloorPtr of;
};
using Walkway = std::vector<WalkFloor>;
Walkway walkwayOf(const std::vector<FloorPtr>& floors);

struct Walker {
  Vec2 at;
  double feet = 0;  // above the ground floor
};
// Moves a walker, sliding along walls, up and down steps, and along edges too high to step off.
Walker walkStep(const Walkway& way, Walker from, Vec2 move);

}  // namespace aiocad::plan
