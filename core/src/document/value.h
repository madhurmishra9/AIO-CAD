// SPDX-License-Identifier: GPL-3.0-or-later
// Typed property values of document entities (docs/ARCHITECTURE.md, "Document model").
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <variant>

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

// Index order matches ValueKind (used by the C ABI and the file format).
using Value = std::variant<double, int64_t, bool, std::string, Colour, Ref>;
enum class ValueKind : int { Number = 0, Int = 1, Bool = 2, String = 3, Colour = 4, Ref = 5 };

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
  bool operator==(const Entity&) const = default;
};

}  // namespace aiocad::doc
