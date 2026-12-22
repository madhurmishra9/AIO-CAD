// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/schema.h"

#include <algorithm>
#include <cmath>

#include "document/geometry.h"
#include "error.h"

namespace aiocad::doc {

const char* kindName(ValueKind k) {
  switch (k) {
    case ValueKind::Number: return "number";
    case ValueKind::Int: return "int";
    case ValueKind::Bool: return "bool";
    case ValueKind::String: return "string";
    case ValueKind::Colour: return "colour";
    case ValueKind::Ref: return "ref";
    case ValueKind::Point: return "point";
    case ValueKind::Points: return "points";
    case ValueKind::Numbers: return "numbers";
  }
  return "?";
}

const PropSpec* TypeSpec::prop(std::string_view n) const {
  for (const auto& p : props) {
    if (p.name == n) return &p;
  }
  return nullptr;
}

const std::vector<std::string>& lineTypes() {
  static const std::vector<std::string> t{"continuous", "dashed", "dotted", "dashdot", "center", "hidden", "phantom"};
  return t;
}

bool validLineWeight(int64_t w) {
  static constexpr int64_t kWeights[] = {-3, -2, -1, 0,  5,  9,  13, 15,  18,  20,  25,  30,  35, 40,
                                         50, 53, 60, 70, 80, 90, 100, 106, 120, 140, 158, 200, 211};
  return std::find(std::begin(kWeights), std::end(kWeights), w) != std::end(kWeights);
}

namespace {

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

PropSpec length(std::string name, double def, bool positive = false) {
  PropSpec p{std::move(name), ValueKind::Number, def, Unit::Length};
  if (positive) p.minExclusive = 0.0;
  return p;
}

PropSpec nonNegativeLength(std::string name, double def) {
  PropSpec p = length(std::move(name), def);
  p.minInclusive = 0.0;
  return p;
}

PropSpec angle(std::string name, double def) { return {std::move(name), ValueKind::Number, def, Unit::Angle}; }

PropSpec number(std::string name, double def, std::optional<double> lo = {}, std::optional<double> hi = {}) {
  PropSpec p{std::move(name), ValueKind::Number, def};
  p.minInclusive = lo;
  p.maxInclusive = hi;
  return p;
}

PropSpec integer(std::string name, int64_t def, std::optional<double> lo = {}, std::optional<double> hi = {}) {
  PropSpec p{std::move(name), ValueKind::Int, def};
  p.minInclusive = lo;
  p.maxInclusive = hi;
  return p;
}

PropSpec boolean(std::string name, bool def) { return {std::move(name), ValueKind::Bool, def}; }

PropSpec string(std::string name, std::string def, std::vector<std::string> choices = {}, size_t maxBytes = 0) {
  PropSpec p{std::move(name), ValueKind::String, std::move(def)};
  p.choices = std::move(choices);
  p.maxItems = maxBytes;
  return p;
}

PropSpec colour(std::string name, uint32_t def) { return {std::move(name), ValueKind::Colour, Colour{def}}; }
PropSpec point(std::string name, Point def) { return {std::move(name), ValueKind::Point, def}; }
PropSpec points(std::string name, Points def) { return {std::move(name), ValueKind::Points, std::move(def)}; }
PropSpec numbers(std::string name, Numbers def) { return {std::move(name), ValueKind::Numbers, std::move(def)}; }

PropSpec ref(std::string name, std::string type, bool nullable, EntityId def = kNoEntity) {
  PropSpec p{std::move(name), ValueKind::Ref, Ref{def}};
  p.refType = std::move(type);
  p.nullable = nullable;
  return p;
}

// Properties every 2D drawing entity has (ADR-017), after its own.
TypeSpec drawable(std::string name, std::string display, std::vector<PropSpec> own, void (*check)(const Entity&)) {
  own.push_back(ref("layer", "layer", false));   // Ref{0}: the current layer, filled in on create
  own.push_back(colour("colour", 0));            // 0: by layer
  own.push_back(string("linetype", "", {}, 64));  // "": by layer
  own.push_back(integer("lineweight", -1));      // 1/100 mm (DXF values); -1: by layer
  own.push_back(boolean("construction", false));
  own.push_back(ref("owner", "block", true));  // the block it belongs to; 0: model space
  TypeSpec t{std::move(name), std::move(display), false, std::move(own)};
  t.check = check;
  t.drawable2d = true;
  return t;
}

bool samePoint(const PointW& a, const PointW& b) { return a.x == b.x && a.y == b.y; }

void checkLine(const Entity& e) {
  if (std::get<Point>(e.props.at("start")) == std::get<Point>(e.props.at("end"))) {
    bad("its start and end are the same point");
  }
}

void checkEllipse(const Entity& e) {
  const Point m = std::get<Point>(e.props.at("major"));
  if (m.x == 0 && m.y == 0) bad("its major axis has zero length");
}

void checkPolyline(const Entity& e) {
  const Points& v = std::get<Points>(e.props.at("vertices"));
  if (v.size() < 2) bad("a polyline needs at least 2 vertices");
  for (const auto& p : v) {
    if (std::abs(p.w) > 1e6) bad("a bulge is out of range");
  }
}

void checkSpline(const Entity& e) { geom2d::validate(toCurve(e)); }

void checkText(const Entity& e) {
  if (std::get<std::string>(e.props.at("text")).empty()) bad("its text is empty");
}

void checkDimension(const Entity& e) {
  const std::string& kind = std::get<std::string>(e.props.at("kind"));
  const size_t need = kind == "angular" ? 4 : 3;
  const Points& p = std::get<Points>(e.props.at("points"));
  if (p.size() != need) bad("a " + kind + " dimension needs " + std::to_string(need) + " points");
  if (kind == "angular") {
    if (samePoint(p[1], p[0]) || samePoint(p[2], p[0])) bad("an angle's legs need points apart from its vertex");
  } else if (samePoint(p[0], p[1])) {
    bad("its two measured points are the same");
  }
}

void checkInsert(const Entity& e) {
  for (const char* k : {"scale_x", "scale_y"}) {
    if (std::get<double>(e.props.at(k)) == 0) bad(std::string(k) + " can't be 0");
  }
}

PropSpec ratio() {
  PropSpec r = number("ratio", 0.5, {}, 1.0);
  r.minExclusive = 0.0;
  return r;
}

std::vector<TypeSpec> makeTypes() {
  std::vector<TypeSpec> t;
  t.push_back({"document",
               "Document",
               true,
               {
                   string("units", "mm", {"mm", "cm", "m", "in", "ft-in"}),
                   ref("current_layer", "layer", false, kDefaultLayer),
                   // schema 2: drawing settings and the dimension style (one per document in M2)
                   length("grid", 10.0, true),
                   number("ltscale", 1.0, 1e-6, 1e6),
                   length("dim_text_height", 2.5, true),
                   length("dim_arrow_size", 2.5, true),
                   nonNegativeLength("dim_ext_offset", 0.625),
                   nonNegativeLength("dim_ext_beyond", 1.25),
                   nonNegativeLength("dim_text_gap", 0.625),
                   integer("dim_precision", 2, 0, 8),
               }});
  t.push_back({"layer",
               "Layer",
               false,
               {
                   boolean("visible", true),
                   boolean("locked", false),
                   colour("colour", 0x5B7FB5FF),
                   string("linetype", "continuous", {}, 64),  // schema 2
                   integer("lineweight", -3),                // schema 2; -3: the default weight
               }});
  // M1 test primitive: an axis-aligned box. Width along X, depth along Y, height along Z (up);
  // (x, y, z) is its minimum corner. Part mode replaces it in M5.
  t.push_back({"box",
               "Box",
               false,
               {
                   length("width", 120.0, true),
                   length("depth", 80.0, true),
                   length("height", 40.0, true),
                   length("x", 0.0),
                   length("y", 0.0),
                   length("z", 0.0),
                   ref("layer", "layer", false),  // Ref{0}: the current layer, filled in on create
                   colour("colour", 0),
               }});

  // ---- schema 2: 2D drawing entities (ADR-017)
  t.push_back(drawable("point", "Point", {point("position", {0, 0})}, nullptr));
  t.push_back(drawable("line", "Line", {point("start", {0, 0}), point("end", {100, 0})}, checkLine));
  t.push_back(drawable("circle", "Circle", {point("centre", {0, 0}), length("radius", 50, true)}, nullptr));
  t.push_back(drawable(
      "arc", "Arc",
      {point("centre", {0, 0}), length("radius", 50, true), angle("start_angle", 0), angle("end_angle", 90)},
      nullptr));
  t.push_back(drawable(
      "ellipse", "Ellipse",
      {point("centre", {0, 0}), point("major", {100, 0}), ratio(), angle("start_param", 0), angle("end_param", 360)},
      checkEllipse));
  t.push_back(drawable("spline", "Spline",
                       {integer("degree", 3, 1, 10),
                        points("poles", {{0, 0, 1}, {30, 40, 1}, {70, -40, 1}, {100, 0, 1}}),  // w: weight
                        numbers("knots", {0, 0, 0, 0, 1, 1, 1, 1}), points("fit", {}), boolean("closed", false)},
                       checkSpline));
  t.push_back(drawable("polyline", "Polyline",
                       {points("vertices", {{0, 0, 0}, {100, 0, 0}}),  // w: bulge to the next vertex
                        boolean("closed", false), nonNegativeLength("width", 0)},
                       checkPolyline));
  t.push_back(drawable("text", "Text",
                       {point("position", {0, 0}), length("height", 2.5, true), angle("rotation", 0),
                        string("text", "Text", {}, 65536), boolean("multiline", false),
                        string("halign", "left", {"left", "center", "right"}),
                        string("valign", "baseline", {"baseline", "bottom", "middle", "top"}),
                        string("font", "standard", {}, 64), nonNegativeLength("width", 0)},
                       checkText));
  t.push_back(drawable("dimension", "Dimension",
                       {string("kind", "aligned", {"linear", "aligned", "angular", "radial", "diameter"}),
                        points("points", {{0, 0, 0}, {100, 0, 0}, {50, 10, 0}}),
                        angle("rotation", 0),           // linear: the direction of the dimension line
                        string("text", "", {}, 1024)},  // "": the measured value; "<>" stands for it
                       checkDimension));
  t.push_back(drawable("insert", "Insert",
                       {ref("block", "block", false), point("position", {0, 0}), number("scale_x", 1, -1e6, 1e6),
                        number("scale_y", 1, -1e6, 1e6), angle("rotation", 0)},
                       checkInsert));
  // A block definition: its entities have owner = the block. The entity name is the block name.
  t.push_back({"block", "Block", false, {point("base", {0, 0})}});
  // DXF content AIO-CAD doesn't model, kept verbatim for export (ADR-016).
  t.push_back({"dxf_raw",
               "DXF data",
               false,
               {
                   string("section", "ENTITIES",
                          {"HEADER", "CLASSES", "TABLES", "BLOCKS", "ENTITIES", "OBJECTS", "SECTION"}),
                   string("record", "", {}, 255),                 // e.g. "HATCH"
                   string("data", "", {}, kMaxStringBytes),  // group code / value lines
                   ref("layer", "layer", true),
                   ref("owner", "block", true),
               }});
  // A named value for expressions (ADR-018). The entity name is the variable name.
  t.push_back({"variable",
               "Variable",
               false,
               {
                   string("expression", "0", {}, 4096),
                   number("value", 0),  // computed on commit
                   integer("length", 0, -6, 6),
                   integer("angle", 0, -6, 6),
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
