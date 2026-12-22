// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode geometry (ADR-019): wall outlines and joins, openings, and the spaces they enclose,
// derived from the semantic plan objects in a document. Nothing here is stored.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {
class Document;
}

namespace aiocad::plan {

using doc::EntityId;
using geom2d::Vec2;

// Drawn wall ends closer than this join (mm).
constexpr double kJoinTolerance = 1.0;

// ---- input: the plan objects, as the engine needs them

struct Wall {
  EntityId id = 0;
  Vec2 start, end;  // the drawn line
  double thickness = 230;
  double height = 3000;
  enum class Justification { Centre, Left, Right } justification = Justification::Centre;  // where the body lies
  std::string fill = "solid";
  EntityId layer = 0;
};

struct Opening {
  EntityId id = 0;
  EntityId wall = 0;
  std::string kind = "door";
  double offset = 1000;  // along the drawn line, from its start to the opening's centre
  double width = 900, height = 2100, sill = 0, frame = 50;
  bool hingeAtEnd = false;  // the leaf turns on the end of the opening nearer the wall's end
  bool openLeft = true;     // it opens to the wall's left side
  EntityId layer = 0;
  bool isDoor() const;
  bool isWindow() const;
};

struct Column {
  EntityId id = 0;
  Vec2 centre;
  bool round = false;
  double width = 300, depth = 300, rotation = 0;  // rotation in degrees
  double height = 3000;
  EntityId layer = 0;
};

struct Room {
  EntityId id = 0;
  std::string name;
  Vec2 label;
};

struct Input {
  std::vector<Wall> walls;
  std::vector<Opening> openings;
  std::vector<Column> columns;
  std::vector<Room> rooms;
};

Input inputFrom(const doc::Document& d);
Input inputFrom(const std::vector<doc::Entity>& entities);

// ---- output

using Ring = std::vector<Vec2>;  // a closed polygon, no repeated last point
struct Region {                  // an outer ring (anticlockwise) with holes (clockwise)
  Ring outer;
  std::vector<Ring> holes;
};

struct WallGeometry {
  EntityId id = 0;
  Vec2 u;            // unit direction of the drawn line
  Vec2 n;            // unit left normal
  double left = 0;   // offset of the left face from the drawn line (along n)
  double right = 0;  // offset of the right face (along n; <= left)
  Ring outline;      // the wall's own polygon after joins (anticlockwise)
  // Along the drawn line, the stretch where nothing joins: openings must stay inside it.
  double clearFrom = 0, clearTo = 0;
  double length = 0;
};

struct OpeningGeometry {
  EntityId id = 0;
  EntityId wall = 0;
  bool fits = false;   // inside its wall's clear stretch and not overlapping another opening
  std::string problem;  // why not, for the UI
  double from = 0, to = 0;  // along the wall's drawn line
  Ring cut;            // the rectangle taken out of the wall (when it fits)
};

struct Plan {
  std::vector<WallGeometry> walls;  // in input order
  std::vector<OpeningGeometry> openings;
  std::vector<Region> mass;      // all walls united, openings not cut: areas, rooms, 3D
  std::vector<Region> drawn;     // the mass with the fitting openings cut out: the plan view
  const WallGeometry* wall(EntityId id) const;
};

Plan build(const Input& in);

// Signed area (anticlockwise positive) and length of a ring.
double area(const Ring& r);
double perimeter(const Ring& r);
double area(const Region& r);  // outer minus holes
bool contains(const Ring& r, Vec2 p);  // even-odd, boundary counts as inside

}  // namespace aiocad::plan
