// SPDX-License-Identifier: GPL-3.0-or-later
// Anchors: references to a part of an entity (ADR-020), and which parts each constraint and
// dimension accepts.
//
// Parts: "" the whole entity; "start", "end" (lines, arcs, elliptical arcs, open splines and
// polylines); "centre" (circles, arcs, ellipses); "mid" (lines); "v<n>" a polyline vertex and
// "s<n>" the polyline segment from vertex n to the next, both from 0; "origin", "xaxis", "yaxis" (sketches).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {

enum class PartKind { Whole, Start, End, Centre, Mid, Vertex, Segment, Origin, XAxis, YAxis };
struct Part {
  PartKind kind = PartKind::Whole;
  size_t index = 0;  // Vertex, Segment
  bool operator==(const Part&) const = default;
};
// nullopt: not a part name. Numbers are canonical (no leading zeros or sign).
std::optional<Part> parsePart(std::string_view text);
std::string partName(const Part& part);

// The point an anchor names, or nullopt if it doesn't name a point of `e`.
std::optional<geom2d::Vec2> anchorPoint(const Entity& e, const Part& part);
// The line, circle, arc or ellipse an anchor names (a polyline segment included), or nullopt.
// `reversed`, if given: a polyline arc that runs clockwise from its vertex to the next.
std::optional<geom2d::Curve> anchorCurve(const Entity& e, const Part& part, bool* reversed = nullptr);

using FindEntity = std::function<const Entity*(EntityId)>;

// Can geometry in `e` be anchored to at all? (Drawn in model space or a sketch, with geometry of its
// own; or a sketch, for its origin and axes.)
bool anchorable(const Entity& e);
// Where it is drawn: its sketch, or kNoEntity for model space (ADR-021). What is attached together
// must be in the same place.
EntityId spaceOf(const Entity& e);
// Does the anchor still name something?
bool resolves(const Anchor& a, const FindEntity& find);

// Checks the anchors of a constraint, dimension or hatch against its kind. Throws
// Error(InvalidArgument) with a message without the entity's name.
void checkAnchors(const Entity& e, const FindEntity& find);

// "12:start 15:v3 9": the anchors as text (the C ABI). parse throws Error(InvalidArgument).
std::string anchorsText(const Anchors& anchors);
Anchors parseAnchors(std::string_view text);

}  // namespace aiocad::doc
