// SPDX-License-Identifier: GPL-3.0-or-later
// Making, copying and ordering the floors of a building (ADR-023). Each is one transaction, or part
// of the open one.
#pragma once

#include <string>

#include "document/document.h"

namespace aiocad::doc {

// A floor right above or right below another one (0: the ground floor), as high as that one.
EntityId addFloor(Document& d, const std::string& name, EntityId beside, bool above);

struct FloorCopy {
  bool rooms = false;    // the rooms' names
  bool stairs = false;
  bool drawing = false;  // furniture, lines, text, dimensions and hatches
  bool roofs = false;    // roofs move to the new floor: they are on top of it now
};
// A floor right above `source` with its walls, their doors and windows, columns, beams and slabs, and
// what `with` says. Constraints go with what they join.
EntityId copyFloor(Document& d, EntityId source, const std::string& name, const FloorCopy& with);

// Moves a level up (steps > 0) or down among the floors. The ground floor can be passed.
void moveFloor(Document& d, EntityId level, int steps);

}  // namespace aiocad::doc
