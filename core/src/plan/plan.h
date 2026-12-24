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
  double fillScale = 1;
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

// ---- a building's other parts (M6b, ADR-023)

struct Stair {
  EntityId id = 0;
  enum class Kind { Straight, L, U } kind = Kind::Straight;
  Vec2 position;        // the middle of the first step's edge
  double rotation = 0;  // the way up, degrees
  double width = 900, going = 250, gap = 100;
  int steps = 0, first = 0;  // 0: chosen
  bool right = false;        // it turns right
  double height = 3150;      // from floor to floor
  EntityId layer = 0;
};

struct Beam {
  EntityId id = 0;
  Vec2 start, end;
  double width = 230, depth = 450, drop = 0;
  EntityId layer = 0;
};

struct Slab {
  EntityId id = 0;
  std::vector<Vec2> outline;
  double thickness = 150, top = 0;
  bool opening = false;
  EntityId layer = 0;
};

struct Roof {
  EntityId id = 0;
  enum class Kind { Flat, Shed, Gable, Hip } kind = Kind::Hip;
  std::vector<Vec2> outline;  // empty: around the walls
  double pitch = 30, fall = 270, overhang = 600, thickness = 150, base = 0;
  std::vector<int> gables;  // edges of the outline; empty: chosen
  EntityId layer = 0;
};

struct Input {
  EntityId floor = 0;      // the level, 0: the ground floor
  double ceiling = 3000;   // the underside of the slab above, from the floor
  double slabAbove = 150;  // that slab
  std::vector<Stair> stairs, stairsBelow;  // on this floor, and those that arrive from the one below
  double belowCeiling = 3000;              // of the floor below
  std::vector<Beam> beams;
  std::vector<Slab> slabs;
  std::vector<Roof> roofs;
  std::vector<Wall> walls;
  std::vector<Opening> openings;
  std::vector<Column> columns;
  std::vector<Room> rooms;
  std::vector<Vec2> plot;  // the plot boundary (straight edges), empty if none
};

// What is on one floor. Heights of 0 become those to the slab or floor above. The entities have to
// include the document's own and its levels.
Input inputFrom(const doc::Document& d, EntityId floor = 0);
Input inputFrom(const std::vector<doc::Entity>& entities, EntityId floor = 0);
// The types inputFrom reads: plan objects, the document and its levels.
bool isPlanInput(const std::string& type);

// ---- output

using Ring = std::vector<Vec2>;  // a closed polygon, no repeated last point
struct Region {                  // an outer ring (anticlockwise) with holes (clockwise)
  Ring outer;
  std::vector<Ring> holes;
  int level = 0;  // 0: top level; 1: an island inside another region's hole; ...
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

// A space: the floor area bounded by wall faces (enclosed), or by walls and the plot boundary
// (open: the land around the building). Areas follow Decision 4 of docs/plans/M3.md.
struct Space {
  Ring ring;                   // the carpet boundary, inside the wall faces (anticlockwise)
  std::vector<Region> carpet;  // the ring less wall islands and columns inside it
  bool enclosed = true;
  double carpetArea = 0;       // area of `carpet`
  double perimeter = 0;        // of `ring`
  // The ring pushed out over each wall: half of a wall shared with another enclosed space, all
  // of a wall with the outside. Open spaces get no share of the walls.
  Ring builtUp;
  double builtUpArea = 0;
  EntityId room = 0;  // the room object whose label is inside, if any
};

struct RoomGeometry {
  EntityId id = 0;
  int space = -1;       // index into Plan::spaces, or -1
  std::string problem;  // why it has no space, or shares one
};

// The space between the corners where three or more walls meet: it belongs to the junction.
struct Junction {
  Ring ring;
  std::vector<size_t> walls;  // indices into Plan::walls, ascending
};

struct Plan {
  std::vector<WallGeometry> walls;  // in input order
  std::vector<Junction> junctions;
  std::vector<OpeningGeometry> openings;
  std::vector<Ring> columns;     // in input order
  std::vector<Region> mass;      // all walls united, openings not cut: areas, rooms, 3D
  std::vector<Region> drawn;     // the mass with the fitting openings cut out: the plan view
  std::vector<Space> spaces;     // enclosed spaces first, then open ones
  std::vector<RoomGeometry> rooms;  // in input order
  double floorBuiltUpArea = 0;   // inside the building's outer faces
  const WallGeometry* wall(EntityId id) const;
};

// The room schedule: one row per room object with a space, then one per enclosed space without
// a room ("Unnamed space"). Areas in mm²; the UI converts to the document's units.
struct ScheduleRow {
  EntityId room = 0;
  std::string name;
  double carpetArea = 0, builtUpArea = 0, perimeter = 0;
};
struct Schedule {
  std::vector<ScheduleRow> rows;
  double carpetArea = 0, builtUpArea = 0;  // totals of the rows
  double floorBuiltUpArea = 0;
};
Schedule schedule(const Plan& p);

Plan build(const Input& in);

// Signed area (anticlockwise positive) and length of a ring.
double area(const Ring& r);
double perimeter(const Ring& r);
double area(const Region& r);  // outer minus holes
bool contains(const Ring& r, Vec2 p);  // even-odd, boundary counts as inside
// Polygon booleans on the engine's 1 µm grid (non-zero fill): the subjects united, less the clips.
std::vector<Region> difference(const std::vector<Ring>& subjects, const std::vector<Ring>& clips);
std::vector<Region> intersection(const std::vector<Ring>& subjects, const std::vector<Ring>& clips);
// The rings united and moved outwards (by > 0) or inwards, with sharp corners.
std::vector<Region> offset(const std::vector<Ring>& rings, double by);

}  // namespace aiocad::plan
