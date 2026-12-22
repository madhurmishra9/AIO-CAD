// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/schema.h"

namespace aiocad::doc {

const char* kindName(ValueKind k) {
  switch (k) {
    case ValueKind::Number: return "number";
    case ValueKind::Int: return "int";
    case ValueKind::Bool: return "bool";
    case ValueKind::String: return "string";
    case ValueKind::Colour: return "colour";
    case ValueKind::Ref: return "ref";
  }
  return "?";
}

const PropSpec* TypeSpec::prop(std::string_view n) const {
  for (const auto& p : props) {
    if (p.name == n) return &p;
  }
  return nullptr;
}

namespace {

PropSpec length(std::string name, double def, bool positive) {
  PropSpec p{std::move(name), ValueKind::Number, def, Unit::Length, std::nullopt, {}, {}};
  if (positive) p.minExclusive = 0.0;
  return p;
}

std::vector<TypeSpec> makeTypes() {
  std::vector<TypeSpec> t;
  t.push_back({"document", "Document", true,
               {
                   {"units", ValueKind::String, std::string("mm"), Unit::None, std::nullopt, {}, {"mm", "cm", "m", "in", "ft-in"}},
                   {"current_layer", ValueKind::Ref, Ref{kDefaultLayer}, Unit::None, std::nullopt, "layer", {}},
               }});
  t.push_back({"layer", "Layer", false,
               {
                   {"visible", ValueKind::Bool, true, Unit::None, std::nullopt, {}, {}},
                   {"locked", ValueKind::Bool, false, Unit::None, std::nullopt, {}, {}},
                   {"colour", ValueKind::Colour, Colour{0x5B7FB5FF}, Unit::None, std::nullopt, {}, {}},
               }});
  // M1 test primitive: an axis-aligned box. Width along X, depth along Y, height along Z;
  // (x, y, z) is its minimum corner.
  t.push_back({"box", "Box", false,
               {
                   length("width", 120.0, true),
                   length("depth", 80.0, true),
                   length("height", 40.0, true),
                   // Minimum corner; width runs along X, depth along Y, height along Z (up).
                   length("x", 0.0, false),
                   length("y", 0.0, false),
                   length("z", 0.0, false),
                   // Ref{0}: filled with the document's current layer when the box is created.
                   {"layer", ValueKind::Ref, Ref{kNoEntity}, Unit::None, std::nullopt, "layer", {}},
                   {"colour", ValueKind::Colour, Colour{0}, Unit::None, std::nullopt, {}, {}},
               }});
  return t;
}

}  // namespace

const std::vector<TypeSpec>& allTypes() {
  static const std::vector<TypeSpec> types = makeTypes();
  return types;
}

const TypeSpec* findType(std::string_view name) {
  for (const auto& t : allTypes()) {
    if (t.name == name) return &t;
  }
  return nullptr;
}

}  // namespace aiocad::doc
