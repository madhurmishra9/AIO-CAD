// SPDX-License-Identifier: GPL-3.0-or-later
// A box as a part: a body, a sketch with a rectangle of two driving dimensions, and an extrude.
// Used by the Box tool, and to open files whose boxes were objects of their own (schemas 1 to 4).
#pragma once

#include <map>
#include <string>
#include <vector>

#include "document/document.h"

namespace aiocad::doc {

struct BoxShape {
  double x = 0, y = 0, z = 0;  // its corner nearest the origin's side
  double width = 120, depth = 80, height = 40;  // along X, Y and Z, above 0
};

// What a box is made of, besides its body: in order, with ids from `first` on. Only properties
// that differ from the defaults are given; names, `order` and `layer` are left to the caller.
// `exprs`: the expressions of the box's numbers, by their names in BoxShape.
std::vector<Entity> boxParts(EntityId body, EntityId first, const BoxShape& box,
                             const std::map<std::string, std::string, std::less<>>& exprs = {});

// Adds a box, in the open transaction or one of its own. Returns its body.
EntityId addBox(Document& d, const BoxShape& box, const std::string& name = {}, const std::string& label = "Add box");

}  // namespace aiocad::doc
