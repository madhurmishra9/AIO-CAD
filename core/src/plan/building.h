// SPDX-License-Identifier: GPL-3.0-or-later
// A building's floors (ADR-023), each a plan with its stairs, slab and roofs.
#pragma once

#include <memory>
#include <vector>

#include "document/building.h"
#include "plan/plan.h"
#include "plan/roof.h"
#include "plan/stairs.h"

namespace aiocad::plan {

struct Floor {
  doc::Storey storey;
  Input in;
  Plan plan;
  std::vector<StairGeometry> stairs, stairsBelow;
  std::vector<RoofGeometry> roofs;
  std::vector<Region> slab;   // what one walks on: under this floor's walls and over the floor below
  std::vector<Ring> wells;    // the openings in it, which `slab` is without
  bool hasBelow = false;      // there is a floor below it
};
using FloorPtr = std::shared_ptr<const Floor>;

// Builds floors, and only those that changed since the last time.
class Floors {
 public:
  // From the lowest to the highest. `entities`: at least those of isPlanInput types.
  std::vector<FloorPtr> build(const std::vector<doc::Entity>& entities);

 private:
  struct Kept {
    std::vector<doc::Entity> from;
    std::vector<Ring> below;
    doc::Storey storey;
    FloorPtr floor;
  };
  std::vector<Kept> kept_;
};

// What a floor is drawn with where nothing else is given: the floor with this id, or the ground floor.
FloorPtr floorAt(const std::vector<FloorPtr>& floors, EntityId id);

}  // namespace aiocad::plan
