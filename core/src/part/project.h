// SPDX-License-Identifier: GPL-3.0-or-later
// Edges of solids as curves of a sketch (M5 step 8). A projected edge is an ordinary curve with a
// `projection` entity that holds it to its edge; the builder moves it when the edge moves.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <TopoDS_Edge.hxx>

#include "document/document.h"
#include "geom2d/geom2d.h"
#include "part/build.h"

namespace aiocad::part {

// An edge seen square to a sketch's plane. None if only a point is left of it.
std::optional<geom2d::Curve> projected(const TopoDS_Edge& edge, const Frame& frame);

// Do two curves lie in the same place, whichever way they run?
bool samePlace(const geom2d::Curve& a, const geom2d::Curve& b);

// A sketch's entities after its projected curves followed their edges, and the rest them through
// the constraints. `bodies`: as the sketch finds them.
struct Followed {
  std::map<EntityId, doc::Entity> changed;
  std::string warning;  // what couldn't follow, and stays as it was
};
Followed follow(EntityId sketch, const std::map<EntityId, const doc::Entity*>& all, const Frame& frame,
                const std::map<EntityId, SolidPtr>& bodies, const std::function<bool()>& cancelled);

// Adds curves to a sketch that follow these edges; faces mean all of their edges. What the sketch
// already has is left out. Works inside the open transaction, or makes one. Returns the curves.
// Throws Error if the sketch isn't built, or nothing of the shapes can be seen in it.
std::vector<EntityId> project(doc::Document& d, const PartState& state, EntityId sketch, const doc::Shapes& refs,
                              const std::string& label = "Project edges");

}  // namespace aiocad::part
