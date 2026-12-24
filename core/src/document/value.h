// SPDX-License-Identifier: GPL-3.0-or-later
// Typed property values of document entities (docs/ARCHITECTURE.md, "Document model").
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace aiocad::doc {

// Stable entity identifier: monotonic, never reused, persisted in files. 0 means "none".
using EntityId = uint64_t;
constexpr EntityId kNoEntity = 0;

// RGBA8 packed as 0xRRGGBBAA. For entities, 0 means "by layer".
struct Colour {
  uint32_t rgba = 0;
  bool operator==(const Colour&) const = default;
};

// Reference to another entity.
struct Ref {
  EntityId id = kNoEntity;
  bool operator==(const Ref&) const = default;
};

// A 2D point or vector, in millimetres.
struct Point {
  double x = 0, y = 0;
  bool operator==(const Point&) const = default;
};

// A point with a third value: the bulge of the segment to the next vertex (polyline vertices)
// or the weight (spline control points).
struct PointW {
  double x = 0, y = 0, w = 0;
  bool operator==(const PointW&) const = default;
};
using Points = std::vector<PointW>;
using Numbers = std::vector<double>;
inline bool samePlace(const PointW& a, const PointW& b) { return a.x == b.x && a.y == b.y; }

// A reference to a part of an entity (ADR-020, document/anchors.h): "start", "v3"...; "" is the
// whole entity.
struct Anchor {
  EntityId id = kNoEntity;
  std::string part;
  bool operator==(const Anchor&) const = default;
};
using Anchors = std::vector<Anchor>;
// A face or edge of a solid, or an area of a sketch, as a feature remembers it (ADR-012): by what
// made it, not by its number. `document/shapes.h` says what the texts mean.
struct ShapeRef {
  std::string kind;          // "face", "edge", "vertex" (schema 6) or "area"
  EntityId of = kNoEntity;   // the body, or the sketch of an area
  std::string name;          // what made it
  std::string around;        // what made its neighbours: tells pieces of one face apart
  std::vector<double> hint;  // its rough shape, for pieces with the same neighbours; may be empty
  bool operator==(const ShapeRef&) const = default;
};
using Shapes = std::vector<ShapeRef>;
using Strings = std::vector<std::string>;
// Several entities, in no particular order.
using Refs = std::vector<EntityId>;

// Index order matches ValueKind (used by the C ABI and the file format).
using Value = std::variant<double, int64_t, bool, std::string, Colour, Ref, Point, Points, Numbers, Anchors, Shapes, Strings,
                           Refs>;
enum class ValueKind : int {
  Number = 0,
  Int = 1,
  Bool = 2,
  String = 3,
  Colour = 4,
  Ref = 5,
  Point = 6,    // schema 2
  Points = 7,   // schema 2
  Numbers = 8,  // schema 2
  Anchors = 9,  // schema 4
  Shapes = 10,  // schema 5
  Strings = 11,  // schema 6
  Refs = 12,     // schema 6
};

inline ValueKind kindOf(const Value& v) { return static_cast<ValueKind>(v.index()); }
const char* kindName(ValueKind k);

// What a Number measures. Lengths are stored in millimetres and angles in degrees; display units
// are a UI concern (document setting "units").
enum class Unit { None, Length, Angle };

struct Entity {
  EntityId id = kNoEntity;
  std::string type;
  std::string name;
  std::map<std::string, Value, std::less<>> props;
  // Number properties bound to an expression (ADR-018): prop -> expression text. The bound
  // value is computed when a transaction commits, and kept in `props` as usual.
  std::map<std::string, std::string, std::less<>> exprs;
  bool operator==(const Entity&) const = default;
};

// Of a hatch and the objects around it. Free: not attached to any. Open: attached, but its outline
// isn't where its boundary is, because that no longer closes.
enum class HatchState { Free, Follows, Open };

}  // namespace aiocad::doc
