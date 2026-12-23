// SPDX-License-Identifier: GPL-3.0-or-later
// Object snaps (M2 acceptance 4): endpoint, midpoint, centre, quadrant, intersection,
// perpendicular, tangent, insertion, node, nearest and grid. The geometry of each entity is kept
// exact (curves, not strokes); inserts contribute their members, transformed.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "draw2d/drawing.h"

namespace aiocad::draw2d {

// Bit values match AC_SNAP_* in bindings/aiocad_core.h.
enum SnapKind : uint32_t {
  kSnapNone = 0,
  kSnapEndpoint = 1u << 0,
  kSnapMidpoint = 1u << 1,
  kSnapCentre = 1u << 2,
  kSnapQuadrant = 1u << 3,
  kSnapIntersection = 1u << 4,
  kSnapPerpendicular = 1u << 5,
  kSnapTangent = 1u << 6,
  kSnapInsertion = 1u << 7,  // text and insert positions
  kSnapNode = 1u << 8,       // point entities
  kSnapNearest = 1u << 9,
  kSnapGrid = 1u << 10,
  kSnapAll = (1u << 11) - 1,
};

struct SnapGeometry {
  std::vector<geom2d::Curve> curves;  // world
  struct Point {
    geom2d::Vec2 p;
    SnapKind kind;
  };
  std::vector<Point> points;  // vertices, insertion points, nodes
};

// The snap geometry of an entity (inserts: their members' too, transformed; depth-limited).
SnapGeometry snapGeometry(const Scene& scene, const doc::Entity& e);

struct SnapQuery {
  geom2d::Vec2 cursor;
  double aperture = 1;  // world mm: how far from the cursor a snap may be
  uint32_t kinds = kSnapAll & ~kSnapGrid;
  std::optional<geom2d::Vec2> from;  // the previous point (perpendicular, tangent)
  double grid = 10;                  // grid spacing (mm), for kSnapGrid
};

struct SnapResult {
  SnapKind kind = kSnapNone;
  geom2d::Vec2 point;  // the cursor when kind is none
  EntityId id = 0, id2 = 0;  // id2: the other entity of an intersection
};

struct SnapCandidate {
  EntityId id;
  const SnapGeometry* geometry;
};

// The best snap: the closest of the specific kinds within the aperture (a centre counts while
// the cursor is on its curve), else the nearest point on a curve, else the grid point.
SnapResult snap(const std::vector<SnapCandidate>& near, const SnapQuery& q);

}  // namespace aiocad::draw2d
