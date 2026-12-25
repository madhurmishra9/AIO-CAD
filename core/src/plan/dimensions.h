// SPDX-License-Identifier: GPL-3.0-or-later
// Automatic dimension strings (M3, G32): outside each straight run of the building's outer face, a
// chain through its corners, openings and the walls that meet it, and the run's whole length;
// around everything, the building's overall lengths. They are linear dimension entities that
// aren't in the document: the 2D view draws them while the document's auto_dimensions is on, and
// the PDF and Plan-to-Draft export use them too.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "document/value.h"
#include "draw2d/dimension.h"
#include "plan/plan.h"

namespace aiocad::doc {
class Document;
}

namespace aiocad::plan {

// The style automatic dimensions are drawn in: the document's, or for a style sized for paper
// (text under 50 mm) the same for the scale 1:`scale` it is drawn at (as the room labels).
draw2d::DimStyle planDimStyle(const doc::Entity* document, double scale = 100);

// What is at an end of an automatic dimension: the walls whose face it is (they cross the
// string), a wall that simply ends there, or an opening's jamb.
struct DimEnd {
  std::vector<EntityId> walls;
  EntityId wallEnd = 0;
  EntityId opening = 0;
};

struct AutoDimension {
  // Type "dimension", kind "linear", points and rotation, on the first wall's layer. Text that
  // doesn't fit has the property "text_row": how many rows above the line it goes.
  doc::Entity entity;
  DimEnd from, to;  // at the first and second point: left or bottom, then right or top
  double value = 0;
};

// The dimensions for `plan` (built from `in`), spaced for `style`.
std::vector<AutoDimension> autoDimensions(const Input& in, const Plan& plan, const draw2d::DimStyle& style);
// Those of the document's committed state; none if they are switched off.
std::vector<AutoDimension> autoDimensions(const doc::Document& d, EntityId floor = 0);

// The dimension drawn nearest to p, within `tolerance`: on its line or its text.
std::optional<size_t> dimensionAt(const std::vector<AutoDimension>& dims, const draw2d::DimStyle& style, Vec2 p,
                                  double tolerance);

// What typing a value into a dimension changes.
enum class DimEdit { None, Wall, Opening, Width, Thickness };
DimEdit editOf(const AutoDimension& dim, bool moveFrom);

// Gives the dimension the length `value` (mm), in the open transaction. Between two walls, the
// wall at `to` (or `from`) moves and the walls joined to it get longer or shorter; every wall
// keeps its direction, and openings their distance from the nearer end of their wall. Next to an
// opening, the opening moves; across an opening or a wall, its width or thickness changes.
// Throws Error(InvalidArgument) with the reason if that can't be done.
void setDimension(doc::Document& d, const AutoDimension& dim, double value, bool moveFrom);

}  // namespace aiocad::plan
