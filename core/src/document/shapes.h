// SPDX-License-Identifier: GPL-3.0-or-later
// References to faces, edges and sketch areas (ADR-012), as features store them.
//
// A face is named after what made it, with the step's id first:
//   "7/12"        the side that step 7 made from curve 12 of its sketch ("7/12:s2": segment 2 of a
//                 polyline)
//   "7/start"     its two ends ("7/end")
//   "9<A&B>"      the face step 9 made from the edge between faces A and B (a rounding)
//   "9<A>"        the face step 9 made from face A (the inside of a shell)
// An edge is named after the faces that meet there: "A&B". Names that would be longer than
// kMaxShapeName are shortened with a hash, the same on every device.
// An area is named after the curves around it and the side of each it lies on: "12+ 15-".
#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "document/schema.h"
#include "document/value.h"

namespace aiocad::doc {

// Values in a hint: surface or curve type, centre (3), size, direction (3).
constexpr size_t kShapeHintSize = 8;

// Checks what one property refers to. Throws Error(InvalidArgument) with a message without the
// entity's name.
void checkShapes(const PropSpec& prop, const Shapes& shapes, const std::function<const Entity*(EntityId)>& find);

// The steps whose ids a name holds, ascending. (A shortened one still tells its first.)
std::vector<EntityId> stepsNamedIn(std::string_view name);

// As JSON text, for the C ABI: [{"kind", "of", "name", "around", "hint"}]. parse throws
// Error(InvalidArgument).
std::string shapesText(const Shapes& shapes);
Shapes parseShapes(std::string_view text);

}  // namespace aiocad::doc
