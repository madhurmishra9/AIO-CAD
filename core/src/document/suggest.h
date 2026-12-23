// SPDX-License-Identifier: GPL-3.0-or-later
// Which constraints fit a selection, and which part of an object a pick means.
#pragma once

#include <string>
#include <vector>

#include "document/anchors.h"
#include "document/document.h"

namespace aiocad::doc {

struct Suggestion {
  std::string kind;           // a constraint kind
  std::vector<Anchors> each;  // one constraint per entry
};

// The constraints that fit these entities, in the order they are offered. Ends are joined where
// they are nearest. Ones that are there already aren't offered.
std::vector<Suggestion> suggestRules(const Document& d, const std::vector<EntityId>& ids);

// The point (`curve` false) or line, circle, arc or ellipse of `id` nearest `at`: a part name.
// Throws Error(InvalidArgument) if it has none.
std::string nearestPart(const Document& d, EntityId id, geom2d::Vec2 at, bool curve);

}  // namespace aiocad::doc
