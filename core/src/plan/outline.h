// SPDX-License-Identifier: GPL-3.0-or-later
// What objects look like as plain lines, to show them where they would go while they are pasted or
// repeated: drawing entities, inserts and plan objects alike.
#pragma once

#include <vector>

#include "document/document.h"
#include "draw2d/font.h"
#include "geom2d/geom2d.h"

namespace aiocad::plan {

struct Outline {
  geom2d::Box2 box;                      // around them; exact for lines, circles, arcs and ellipses
  std::vector<draw2d::Stroke> strokes;   // letters and pictures as boxes, hatches by their edges
};
// Of `ids`, where they are drawn; all that is drawn and in no block if there are none. If they would take
// more than `maxPoints`, each is a box, or one box stands for all of them.
Outline outlineOf(const doc::Document& d, const std::vector<doc::EntityId>& ids, size_t maxPoints = 20'000);

}  // namespace aiocad::plan
