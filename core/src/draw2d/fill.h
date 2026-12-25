// SPDX-License-Identifier: GPL-3.0-or-later
// Filled areas for the 2D renderer (ADR-007 amendment): solid fills as triangles, and hatch
// patterns as families of dashed lines clipped to their boundary. CPU only.
#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <vector>

#include "draw2d/font.h"
#include "geom2d/geom2d.h"

namespace aiocad::draw2d {

// A simple polygon: the outer ring first, then its holes. Rings are closed implicitly.
using Polygon = std::vector<Stroke>;

struct Marks {
  std::vector<Stroke> strokes;
  std::vector<Polygon> fills;
  void append(Marks more) {
    std::move(more.strokes.begin(), more.strokes.end(), std::back_inserter(strokes));
    std::move(more.fills.begin(), more.fills.end(), std::back_inserter(fills));
  }
};

// Any set of closed loops (they may cross or nest) as simple polygons, by the even-odd rule:
// nested loops alternate between filled and empty, as DXF hatch islands do. Coordinates are
// rounded to `resolution` (mm).
std::vector<Polygon> fillPolygons(const std::vector<Stroke>& loops, double resolution = 1e-3);
// The same for polygons that may overlap one another (each is filled; overlaps once).
std::vector<Polygon> unitePolygons(const std::vector<Polygon>& polys, double resolution = 1e-3);

// The same for loops as the outlines of letters have them: filled is what they wind around.
std::vector<Polygon> woundPolygons(const std::vector<Stroke>& loops, double resolution);

// Lines of a real width (mm), with square ends and sharp corners (cut off when very acute), as
// areas: `closed` ones have no ends.
std::vector<Polygon> widePolygons(const std::vector<Stroke>& lines, bool closed, double width);

double area(const Polygon& p);  // outer minus holes
bool contains(const Polygon& p, geom2d::Vec2 q);

// One family of a hatch pattern, in world units as DXF stores them: lines in direction `angle`
// (degrees) through `base`, repeated every `offset` (a vector), each drawn with `dashes`
// (> 0 dash, < 0 gap, 0 dot; empty = continuous), the pattern starting at the line's origin.
struct PatternFamily {
  double angle = 0;
  geom2d::Vec2 base, offset;
  std::vector<double> dashes;
};

// Parses a hatch's `pattern_lines` numbers: per family angle, base x, base y, offset x,
// offset y, dash count, dashes. Malformed tails are ignored.
std::vector<PatternFamily> parsePatternLines(const std::vector<double>& numbers);

// The pattern's strokes inside `area`. Returns false, with no strokes, when it would take more
// than `maxSegments` segments (a pattern far too fine for its area); the caller shows a tint.
bool patternStrokes(const std::vector<Polygon>& area, const std::vector<PatternFamily>& families,
                    size_t maxSegments, std::vector<Stroke>& out);
constexpr size_t kMaxPatternSegments = 200000;

// Triangles of filled polygons, relative to `origin` (float coordinates stay small).
struct FillMesh {
  geom2d::Vec2 origin;
  std::vector<float> xy;  // two floats per vertex
  std::vector<uint32_t> indices;
  geom2d::Box2 bounds;  // world
  void append(const Polygon& p);
  size_t triangles() const { return indices.size() / 3; }
};

}  // namespace aiocad::draw2d
