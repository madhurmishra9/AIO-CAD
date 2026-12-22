// SPDX-License-Identifier: GPL-3.0-or-later
// Entity types and their properties. Every entity in a document conforms to one TypeSpec; the
// document validates against these on every commit and on load (files are untrusted).
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "document/value.h"

namespace aiocad::doc {

struct PropSpec {
  std::string name;
  ValueKind kind;
  Value def;                           // default for new entities
  Unit unit = Unit::None;              // Number only
  std::optional<double> minExclusive;  // Number only
  std::string refType;                 // Ref only: required type of the target
  std::vector<std::string> choices;    // String only: allowed values (empty = any)
};

struct TypeSpec {
  std::string name;         // "box"
  std::string displayName;  // "Box", used for default entity names
  bool singleton = false;   // exactly one per document, created with it, never removed
  std::vector<PropSpec> props;

  const PropSpec* prop(std::string_view n) const;
};

// The fixed ids of the entities every document starts with.
constexpr EntityId kDocumentEntity = 1;  // type "document": settings
constexpr EntityId kDefaultLayer = 2;    // type "layer", name "0" (DXF convention)

// Largest magnitude accepted for any length (1000 km): keeps the kernel away from overflow.
constexpr double kMaxLength = 1e9;

const TypeSpec* findType(std::string_view name);
const std::vector<TypeSpec>& allTypes();

}  // namespace aiocad::doc
