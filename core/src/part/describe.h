// SPDX-License-Identifier: GPL-3.0-or-later
// What a face or edge of the solids is, for offering what can be done with it, and where the
// handles of features go.
#pragma once

#include <string>

#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include "part/build.h"

namespace aiocad::part {

struct ShapeInfo {
  std::string type = "other";  // plane, cylinder, cone, sphere or torus; line or circle
  // A plane: the middle of the face, and out of the solid. A line: its middle, and along it. Others:
  // their centre or a point on their axis, and the axis. Not for "other" (spheres have no direction).
  gp_Pnt point;
  gp_Dir direction;
  double radius = 0;  // of a cylinder, sphere or circle; of a torus, its tube's
};

ShapeInfo describe(const TopoDS_Shape& faceOrEdge);
// Throws Error(NotFound) if the solids don't have it.
ShapeInfo describe(const PartState& state, const ShapeRef& ref);

// How many holes of the step `hole`, its copies included, a solid has whose axes go the way of the one
// that `ref` belongs to. 0: that isn't there. A hole through two walls is one.
int holesLike(const Solid& solid, const ShapeRef& ref, EntityId hole, double diameter);

// Where a handle for a step's main size goes. A length: `value * scale` from `point` along
// `direction`. An angle: `point` turned by `value * scale` about the axis through `axis` along
// `direction`. Kind "": it has none, or what it works on isn't there.
struct Handle {
  std::string kind;      // length, angle or ""
  std::string property;  // the size
  gp_Pnt point, axis;
  gp_Dir direction;
  double scale = 1;
};
// `step`: as it is in the document, which may be newer than the state.
Handle handleOf(const PartState& state, const doc::Entity& step);

}  // namespace aiocad::part
