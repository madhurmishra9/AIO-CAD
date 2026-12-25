// SPDX-License-Identifier: GPL-3.0-or-later
// Stairs (ADR-023): treads and landings along the way up. The symbol, the 3D view, the opening in
// the slab above and walking all come from these.
#pragma once

#include <string>
#include <vector>

#include "plan/plan.h"

namespace aiocad::plan {

constexpr double kHeadroom = 2000;  // mm over a step before the slab above has to be open
constexpr int kMaxSteps = 200;

struct Step {
  Ring ring;       // anticlockwise; its front edge runs from the last corner to the first
  Vec2 ahead;      // the way up, a unit vector
  double top = 0;  // above the floor the stair starts on
  bool landing = false;
};

struct StairGeometry {
  EntityId id = 0;
  EntityId layer = 0;
  std::vector<Step> steps;  // from the lowest; the last rise is onto the floor above
  int rises = 0;
  double rise = 0, going = 0, height = 0;
  std::vector<Region> outline;  // all steps united
  std::vector<Vec2> path;       // the middle of the way, from the first edge to the last
  std::string warning;          // steeper or shallower than is comfortable
};

// How many rises a storey takes, none higher than 175 mm.
int risesFor(double height);
StairGeometry stairOf(const Stair& s);
// What the slab above has to leave open: over the steps with less than kHeadroom below `ceiling`.
// Empty for a stair that doesn't reach it.
std::vector<Ring> wellOf(const StairGeometry& g, double ceiling);

}  // namespace aiocad::plan
