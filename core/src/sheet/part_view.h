// SPDX-License-Identifier: GPL-3.0-or-later
// What a view of a part shows (ADR-022), as the part engine works it out: lines in the view's
// coordinates, each with a reference to what it is. No OCCT here.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::sheet {

struct PartLine {
  enum Kind : uint8_t {
    Edge,     // two faces meet at an angle
    Smooth,   // they go over into each other
    Outline,  // a curved face turns away from the viewer; the source is the face
    Cut,      // the edge of a cut face of a section
  } kind = Edge;
  bool hidden = false;
  geom2d::Curve curve;
  std::vector<geom2d::Vec2> points;  // not empty: it is this polyline instead
  uint32_t source = 0;               // PartView::sources

  std::vector<geom2d::Vec2> stroke(double tolerance) const {
    return points.empty() ? geom2d::tessellate(curve, tolerance, 100000) : points;
  }
};

// What a reference means in a view: something to measure from.
struct Target {
  enum Kind : uint8_t { Point, Line, Circle } kind = Point;
  geom2d::Vec2 a, b;  // a: the point, or a circle's centre; a to b: the line
  double radius = 0;  // of a circle; of a line that is the axis of a round face, that face's
  bool operator==(const Target&) const = default;
};

struct PartView {
  std::vector<PartLine> lines;
  std::vector<doc::ShapeRef> sources;
  std::vector<std::optional<Target>> meanings;  // of the sources
  // Corners and centres that can be seen, to snap to.
  struct Spot {
    geom2d::Vec2 at;
    doc::ShapeRef ref;  // a vertex, or a round edge for its centre
    std::optional<uint32_t> source;  // of the round edge
  };
  std::vector<Spot> spots;
  struct CutArea {
    doc::EntityId body = 0;
    std::vector<std::vector<geom2d::Vec2>> loops;  // closed; even-odd
  };
  std::vector<CutArea> cuts;
  geom2d::Box2 bounds;
  std::string message;  // what couldn't be shown
};
using PartViewPtr = std::shared_ptr<const PartView>;

// Everything on the sheets that were asked for.
struct PartViews {
  std::map<doc::EntityId, PartViewPtr> views;
  // What dimensions, leaders and centre marks refer to, in the order of their shapes; nothing where
  // it is gone or can't be told.
  std::map<doc::EntityId, std::vector<std::optional<Target>>> targets;
  // Of the bodies, in mm³, if a parts list on one of the sheets says what they weigh.
  std::map<doc::EntityId, double> volumes;
  // How many holes like the one that a leader's note is about the part has, drilled the same way.
  // None: it is gone.
  std::map<doc::EntityId, int> holes;
};
using PartViewsPtr = std::shared_ptr<const PartViews>;

}  // namespace aiocad::sheet
