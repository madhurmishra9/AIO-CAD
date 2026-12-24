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
  std::string refType;                 // Ref and Refs: required type of the target; several: "block|sketch"
  std::vector<std::string> choices;    // String: allowed values (empty = any); Shapes: allowed kinds
  std::optional<double> minInclusive;  // Number and Int
  std::optional<double> maxInclusive;  // Number and Int
  bool nullable = false;               // Ref only: kNoEntity allowed
  size_t maxItems = 0;                 // String (bytes) and lists: 0 = the default limit

  bool accepts(std::string_view type) const;  // Ref and Refs: may it point to an entity of this type?
};

struct TypeSpec {
  std::string name;         // "box"
  std::string displayName;  // "Box", used for default entity names
  bool singleton = false;   // exactly one per document, created with it, never removed
  std::vector<PropSpec> props;
  // Checks that need more than one property (a line's ends differ, a spline's knots fit its
  // control points...). Throws Error(InvalidArgument) with a message without the entity's name.
  void (*check)(const Entity&) = nullptr;
  bool drawable2d = false;  // a 2D drawing entity: has layer, colour, linetype, lineweight, block
  bool plan = false;        // a Plan mode object (ADR-019): has layer and colour; geometry is derived
  bool step = false;        // a step of a part's history (ADR-021): has order and suppressed

  const PropSpec* prop(std::string_view n) const;
};

// The fixed ids of the entities every document starts with.
constexpr EntityId kDocumentEntity = 1;  // type "document": settings
constexpr EntityId kDefaultLayer = 2;    // type "layer", name "0" (DXF convention)
constexpr uint32_t kLayerColour = 0x5B7FB5FF;  // what layers start with

// Largest magnitude accepted for any length (1000 km): keeps the kernel away from overflow.
constexpr double kMaxLength = 1e9;
// Default size limits for list values and strings (files are untrusted).
constexpr size_t kMaxListItems = 1'000'000;
constexpr size_t kMaxStringBytes = size_t(16) << 20;
// Constraints and driving dimensions in one document (ADR-020).
constexpr size_t kMaxConstraints = 100'000;
// Sketches and features in one document, and what one feature may refer to (ADR-021).
constexpr size_t kMaxSteps = 10'000;
constexpr size_t kMaxShapeRefs = 10'000;
constexpr size_t kMaxShapeName = 1024;  // bytes
// Sheets, and views on them, in one document (ADR-022); rows or columns of a table.
constexpr size_t kMaxSheets = 1000;
constexpr size_t kMaxViews = 10'000;
constexpr size_t kMaxTableLines = 1000;
// Floors in one document (ADR-023).
constexpr size_t kMaxLevels = 500;
constexpr size_t kMaxAssemblies = 500;
constexpr size_t kMaxInstances = 5000;
constexpr size_t kMaxMates = 20'000;

// The built-in line types (ADR-007); "" on an entity means "by layer".
const std::vector<std::string>& lineTypes();
// DXF line weights in 1/100 mm; -1 by layer, -2 by block, -3 default.
bool validLineWeight(int64_t w);

const TypeSpec* findType(std::string_view name);
const std::vector<TypeSpec>& allTypes();

}  // namespace aiocad::doc
