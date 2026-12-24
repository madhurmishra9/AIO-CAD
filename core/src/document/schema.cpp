// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/schema.h"

#include <algorithm>
#include <cmath>

#include "document/building.h"
#include "document/features.h"
#include "document/geometry.h"
#include "document/sheets.h"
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
    case ValueKind::Anchors: return "anchors";
    case ValueKind::Shapes: return "shapes";
    case ValueKind::Strings: return "strings";
    case ValueKind::Refs: return "refs";
  }
  return "?";
}

bool PropSpec::accepts(std::string_view type) const {
  if (refType.empty()) return true;
  for (size_t i = 0; i <= refType.size();) {
    const size_t end = std::min(refType.find('|', i), refType.size());
    if (std::string_view(refType).substr(i, end - i) == type) return true;
    i = end + 1;
  }
  return false;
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

PropSpec anchors(size_t max) {
  PropSpec p{"anchors", ValueKind::Anchors, Anchors{}};
  p.maxItems = max;
  return p;
}

PropSpec shapes(std::string name, std::vector<std::string> kinds, size_t max = kMaxShapeRefs) {
  PropSpec p{std::move(name), ValueKind::Shapes, Shapes{}};
  p.choices = std::move(kinds);
  p.maxItems = max;
  return p;
}

PropSpec strings(std::string name, size_t max) {
  PropSpec p{std::move(name), ValueKind::Strings, Strings{}};
  p.maxItems = max;
  return p;
}

PropSpec refs(std::string name, std::string type, size_t max) {
  PropSpec p{std::move(name), ValueKind::Refs, Refs{}};
  p.refType = std::move(type);
  p.maxItems = max;
  return p;
}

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
  // the block, sketch, sheet or floor it is in; 0: the drawing itself, or the ground floor
  own.push_back(ref("owner", "block|sketch|sheet|level", true));
  TypeSpec t{std::move(name), std::move(display), false, std::move(own)};
  t.check = check;
  t.drawable2d = true;
  return t;
}

// Plan mode objects (ADR-019, schema 3): semantic; the plan engine derives their geometry.
TypeSpec planObject(std::string name, std::string display, std::vector<PropSpec> own, void (*check)(const Entity&)) {
  own.push_back(ref("layer", "layer", false));  // Ref{0}: the current layer, filled in on create
  own.push_back(colour("colour", 0));           // 0: by layer
  own.push_back(ref("owner", "level", true));   // schema 7: the floor it is on; 0: the ground floor
  TypeSpec t{std::move(name), std::move(display), false, std::move(own)};
  t.check = check;
  t.plan = true;
  return t;
}

// Steps of a part's history (ADR-021, schema 5). They run in the order of `order`, then of id.
constexpr const char* kSteps =
    "sketch|extrude|revolve|fillet|chamfer|shell|combine|hole|pattern|mirror|sweep|loft|draft|imported";

TypeSpec step(std::string name, std::string display, std::vector<PropSpec> own, void (*check)(const Entity&)) {
  own.push_back(number("order", 0, -1e9, 1e9));
  own.push_back(boolean("suppressed", false));
  TypeSpec t{std::move(name), std::move(display), false, std::move(own)};
  t.check = check;
  t.step = true;
  return t;
}

// What a new solid does to its body: starts it, joins it, is cut from it, or only the overlap stays.
PropSpec result() { return string("result", "new", {"new", "add", "cut", "keep"}); }

size_t shapeCount(const Entity& e, const char* prop) { return std::get<Shapes>(e.props.at(prop)).size(); }

void checkSketch(const Entity& e) {
  if (std::get<std::string>(e.props.at("plane")) == "face" && shapeCount(e, "face") != 1) {
    bad("it needs the face it is drawn on");
  }
}

void checkExtrude(const Entity& e) {
  if (std::get<std::string>(e.props.at("extent")) == "to_face" && shapeCount(e, "target") != 1) {
    bad("it needs the face it goes up to");
  }
}

void checkRevolve(const Entity& e) {
  if (std::get<std::string>(e.props.at("axis")) == "line" && std::get<Ref>(e.props.at("axis_line")).id == kNoEntity) {
    bad("it needs the line it turns about");
  }
}

void checkEdges(const Entity& e) {
  if (shapeCount(e, "edges") == 0) bad("it needs at least one edge");
}

void checkShell(const Entity& e) {
  if (shapeCount(e, "faces") == 0) bad("it needs at least one face to open");
}

void checkCombine(const Entity& e) {
  if (std::get<Ref>(e.props.at("body")) == std::get<Ref>(e.props.at("tool"))) bad("it needs two different bodies");
}

void checkProjection(const Entity& e) {
  if (std::get<Anchors>(e.props.at("anchors")).size() != 1 || shapeCount(e, "source") != 1) {
    bad("it needs one curve and the edge it comes from");
  }
}

void checkWall(const Entity& e) {
  if (std::get<Point>(e.props.at("start")) == std::get<Point>(e.props.at("end"))) {
    bad("its start and end are the same point");
  }
}

void checkPlot(const Entity& e) {
  const Points& v = std::get<Points>(e.props.at("vertices"));
  if (v.size() < 3) bad("a plot boundary needs at least 3 corners");
  const Numbers& s = std::get<Numbers>(e.props.at("setbacks"));
  if (!s.empty() && s.size() != v.size()) bad("it needs one setback per boundary edge, or none");
  for (double x : s) {
    if (!(x >= 0) || x > kMaxLength) bad("a setback is out of range");
  }
}

void checkHatch(const Entity& e) {
  const Points& v = std::get<Points>(e.props.at("vertices"));
  const Numbers& loops = std::get<Numbers>(e.props.at("loops"));
  if (loops.empty()) bad("a hatch needs a boundary");
  if (loops.size() > 100000) bad("a hatch has too many boundary loops");
  double total = 0;
  for (double n : loops) {
    if (!(n >= 1) || n != std::floor(n) || n > double(kMaxListItems)) bad("a boundary loop's vertex count is invalid");
    total += n;
  }
  if (total != double(v.size())) bad("its boundary loops don't add up to its vertices");
  for (const auto& p : v) {
    if (std::abs(p.w) > 1e6) bad("a bulge is out of range");
  }
  // DXF pattern line families: angle, base x, base y, offset x, offset y, dash count, dashes...
  const Numbers& lines = std::get<Numbers>(e.props.at("pattern_lines"));
  for (size_t i = 0; i < lines.size();) {
    if (lines.size() - i < 6) bad("its pattern lines are incomplete");
    const double n = lines[i + 5];
    if (!(n >= 0) || n != std::floor(n) || n > 64 || lines.size() - i - 6 < n) bad("its pattern lines are invalid");
    i += 6 + size_t(n);
  }
}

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
    if (samePlace(p[1], p[0]) || samePlace(p[2], p[0])) bad("an angle's legs need points apart from its vertex");
  } else if (kind != "ordinate" && samePlace(p[0], p[1])) {
    bad("its two measured points are the same");
  }
}

void checkInsert(const Entity& e) {
  if (std::get<Strings>(e.props.at("fields")).size() % 2) bad("its fields need a name and a text each");
  for (const char* k : {"scale_x", "scale_y"}) {
    if (std::get<double>(e.props.at(k)) == 0) bad(std::string(k) + " can't be 0");
  }
}

void checkField(const Entity& e) {
  if (std::get<std::string>(e.props.at("tag")).empty()) bad("a field needs a name");
}

void checkLeader(const Entity& e) {
  const Points& p = std::get<Points>(e.props.at("points"));
  if (p.size() < 2 || p.size() > 1000) bad("a leader needs at least 2 points");
  if (samePlace(p[0], p[1])) bad("its first two points are the same");
}

void checkCentreMark(const Entity& e) {
  const Points& p = std::get<Points>(e.props.at("points"));
  if (p.size() != 2) bad("a centre mark needs 2 points");
  if (samePlace(p[0], p[1])) bad("its two points are the same");
}

void checkTable(const Entity& e) {
  const Numbers &c = std::get<Numbers>(e.props.at("columns")), &r = std::get<Numbers>(e.props.at("rows"));
  if (c.empty() || r.empty()) bad("a table needs a row and a column");
  for (const Numbers* n : {&c, &r}) {
    for (double x : *n) {
      if (!(x > 0)) bad("a table's rows and columns need a size greater than 0");
    }
  }
  if (std::get<Strings>(e.props.at("cells")).size() != c.size() * r.size()) bad("a table needs a text per cell");
}

PropSpec ratio() {
  PropSpec r = number("ratio", 0.5, {}, 1.0);
  r.minExclusive = 0.0;
  return r;
}

// How dimensions look: the document has these for those without a style, and so has each style.
std::vector<PropSpec> dimensionLook() {
  return {string("dim_tip", "arrow", {"arrow", "tick", "dot", "none"}),
          nonNegativeLength("dim_rounding", 0),   // to multiples of this, in mm; 0: only to its decimals
          number("dim_factor", 1, 1e-6, 1e6),     // what lengths are multiplied by before they are written
          string("dim_suffix", "", {}, 64), string("dim_font", "standard", {}, 64)};
}

void checkFont(const Entity& e) {
  const std::string& m = std::get<std::string>(e.props.at("media"));
  if (m.empty()) return;  // none yet: its texts look as without it
  if (m.size() != 64 || m.find_first_not_of("0123456789abcdef") != std::string::npos) bad("its file has no valid name");
}

std::vector<TypeSpec> makeTypes() {
  std::vector<TypeSpec> t;
  const std::vector<PropSpec> dimensionSizes{length("dim_text_height", 2.5, true), length("dim_arrow_size", 2.5, true),
                                             nonNegativeLength("dim_ext_offset", 0.625), nonNegativeLength("dim_ext_beyond", 1.25),
                                             nonNegativeLength("dim_text_gap", 0.625), integer("dim_precision", 2, 0, 8)};
  t.push_back({"document",
               "Document",
               true,
               {
                   string("units", "mm", {"mm", "cm", "m", "in", "ft-in"}),
                   ref("current_layer", "layer", false, kDefaultLayer),
                   // schema 2: drawing settings and the dimension style (one per document in M2)
                   length("grid", 10.0, true),
                   number("ltscale", 1.0, 1e-6, 1e6),
                   dimensionSizes[0], dimensionSizes[1], dimensionSizes[2], dimensionSizes[3], dimensionSizes[4],
                   dimensionSizes[5],
                   // schema 3: Plan mode (ADR-019)
                   angle("north_angle", 90),  // the direction of north, from +X anticlockwise
                   length("wall_height", 3000, true),
                   length("wall_thickness", 230, true),
                   nonNegativeLength("slab_thickness", 150),
                   boolean("auto_dimensions", true),
                   // schema 5: the rollback bar (ADR-021): the first step that isn't built; 0: all are
                   ref("rollback", kSteps, true),
                   // schema 7: the ground floor (ADR-023)
                   string("ground_name", "Ground floor", {}, 255), length("storey_height", 3150, true),
               }});
  for (PropSpec& p : dimensionLook()) t.back().props.push_back(std::move(p));  // schema 9
  // schema 9 (ADR-025): another look for dimensions. The entity name is the style's name.
  std::vector<PropSpec> look = dimensionSizes;
  for (PropSpec& p : dimensionLook()) look.push_back(std::move(p));
  t.push_back({"dim_style", "Dimension style", false, std::move(look)});
  // schema 9: a font file kept in the document. Texts name it by the entity's name.
  t.push_back({"font", "Font", false, {string("media", "", {}, 64), string("file", "", {}, 255)}, checkFont});
  t.push_back({"layer",
               "Layer",
               false,
               {
                   boolean("visible", true),
                   boolean("locked", false),
                   colour("colour", kLayerColour),
                   string("linetype", "continuous", {}, 64),  // schema 2
                   integer("lineweight", -3),                // schema 2; -3: the default weight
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
                       {string("kind", "aligned", {"linear", "aligned", "angular", "radial", "diameter", "ordinate"}),
                        points("points", {{0, 0, 0}, {100, 0, 0}, {50, 10, 0}}),
                        angle("rotation", 0),           // linear: the direction of the dimension line;
                                                         // ordinate: 0 measures across, 90 up
                        string("text", "", {}, 1024),  // "": the measured value; "<>" stands for it
                        // schema 4 (ADR-020): what it measures, and whether it drives that to
                        // `length` (mm; a diameter for "diameter") or `angle`
                        anchors(2), boolean("driving", false), nonNegativeLength("length", 0), angle("angle", 0),
                        // schema 6 (ADR-022): the view it is on (its points are then in the
                        // view's coordinates), what it measures there, and whether that was deleted
                        ref("view", "view", true), shapes("shapes", {"edge", "vertex", "face"}, 2),
                        boolean("lost", false),
                        ref("style", "dim_style", true)},  // schema 9; 0: the document's own
                       checkDimension));
  t.push_back(drawable("insert", "Insert",
                       {ref("block", "block", false), point("position", {0, 0}), number("scale_x", 1, -1e6, 1e6),
                        number("scale_y", 1, -1e6, 1e6), angle("rotation", 0),
                        strings("fields", 2000)},  // schema 6: name, text, name, text...
                       checkInsert));
  // A block definition: its entities have owner = the block. The entity name is the block name.
  t.push_back({"block",
               "Block",
               false,
               {point("base", {0, 0}),
                string("source", "", {}, 4096),  // schema 3: "library:<id>"; schema 7: "link:<path>", another file
                nonNegativeLength("height", 0),   // schema 3: the 3D preview's height; 0: none
                string("stamp", "", {}, 64)}});   // schema 7: the checksum of the linked file as read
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
                   string("handle", "", {}, 16),  // schema 3: the original handle (hex); "" if none
               }});
  // DWG content AIO-CAD doesn't model, kept DWG-encoded for a DWG export of the same version
  // (schema 3, ADR-005 revision).
  t.push_back({"dwg_raw",
               "DWG data",
               false,
               {
                   string("record", "", {}, 255),
                   string("version", "", {}, 16),            // e.g. "AC1027"
                   string("data", "", {}, kMaxStringBytes),  // base64
                   ref("layer", "layer", true),
                   ref("owner", "block", true),
               }});
  // ---- schema 3: hatches (ADR-007 amendment) and Plan mode objects (ADR-019)
  t.push_back(drawable("hatch", "Hatch",
                       {points("vertices", {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}}),  // w: bulge
                        numbers("loops", {4}),  // vertex count of each closed loop; the first is the outside
                        string("pattern", "SOLID", {}, 64), number("scale", 1, {}, 1e6), angle("angle", 0),
                        numbers("pattern_lines", {}),  // a DXF hatch's own pattern; empty: by name
                        anchors(10000)},  // schema 4: the objects that bound it; empty: it keeps its shape
                       checkHatch));
  t.push_back(planObject("wall", "Wall",
                         {point("start", {0, 0}), point("end", {3000, 0}), length("thickness", 230, true),
                          nonNegativeLength("height", 3000),  // schema 7: 0 reaches the floor above
                          string("justification", "centre", {"centre", "left", "right"}),
                          string("fill", "solid", {}, 64),  // "none", "solid" or a hatch pattern name
                          number("fill_scale", 1, 1e-3, 1e6)},  // the pattern's scale
                         checkWall));
  t.push_back(planObject("opening", "Opening",
                         {ref("wall", "wall", false),
                          string("kind", "door",
                                 {"door", "double_door", "sliding_door", "opening", "window", "sliding_window",
                                  "fixed_window", "ventilator"}),
                          nonNegativeLength("offset", 1000),  // from the wall's start to the opening's centre
                          length("width", 900, true), length("height", 2100, true), nonNegativeLength("sill", 0),
                          string("hinge", "start", {"start", "end"}),  // the end of the opening the leaf turns on
                          string("side", "left", {"left", "right"}),   // the side of the wall it opens to
                          nonNegativeLength("frame", 50)},
                         nullptr));
  // A named space; the entity name is the room name. Its polygon is the enclosed space that
  // contains `label`.
  t.push_back(planObject("room", "Room", {point("label", {0, 0}), string("finish", "", {}, 256)}, nullptr));
  t.push_back(planObject("column", "Column",
                         {point("centre", {0, 0}), string("shape", "rectangle", {"rectangle", "round"}),
                          length("width", 300, true), length("depth", 300, true), angle("rotation", 0),
                          nonNegativeLength("height", 3000)},  // schema 7: 0 reaches the floor above
                         nullptr));
  t.push_back(planObject("plot", "Plot",
                         {points("vertices", {{0, 0, 0}, {10000, 0, 0}, {10000, 15000, 0}, {0, 15000, 0}}),
                          numbers("setbacks", {})},  // per edge, from vertex i to i+1; the first edge is the front
                         checkPlot));
  t.push_back(planObject("north_arrow", "North arrow", {point("position", {0, 0}), length("size", 1000, true)},
                         nullptr));
  // ---- schema 7: buildings (ADR-023). A floor above or below the ground floor, which is the drawing
  // itself. It owns what is on it.
  t.push_back({"level",
               "Floor",
               false,
               {integer("order", 1, -1000, 1000), length("height", 3150, true), nonNegativeLength("slab_thickness", 150),
                boolean("below", true)},  // show the floor below it, faintly
               checkLevel});
  // A stair starts at `position`, the middle of its first step's edge, and goes up along `rotation`.
  t.push_back(planObject("stair", "Stair",
                         {string("kind", "straight", {"straight", "l", "u"}), point("position", {0, 0}), angle("rotation", 0),
                          length("width", 900, true), length("going", 250, true),
                          integer("steps", 0, 0, 200),  // 0: as many as are comfortable
                          integer("first", 0, 0, 199),  // how many before the turn; 0: half
                          string("turn", "left", {"left", "right"}), nonNegativeLength("gap", 100),  // between a U's flights
                          nonNegativeLength("height", 0)},  // 0: up to the floor above
                         checkStair));
  t.push_back(planObject("beam", "Beam",
                         {point("start", {0, 0}), point("end", {3000, 0}), length("width", 230, true), length("depth", 450, true),
                          nonNegativeLength("drop", 0)},  // of its top below the slab above
                         checkBeam));
  t.push_back(planObject("slab", "Slab",
                         {points("vertices", {{0, 0, 0}, {3000, 0, 0}, {3000, 1500, 0}, {0, 1500, 0}}),
                          length("thickness", 150, true), length("top", 0),  // above the floor
                          boolean("opening", false)},  // a hole in the floor instead
                         checkSlab));
  t.push_back(planObject("roof", "Roof",
                         {string("kind", "hip", {"flat", "shed", "gable", "hip"}),
                          points("vertices", {}),  // empty: the outside of the walls below it
                          [] {
                            PropSpec p = angle("pitch", 30);
                            p.minExclusive = 0.0;
                            p.maxInclusive = 80.0;
                            return p;
                          }(),
                          angle("fall", 270),  // of a shed: the way its water runs
                          nonNegativeLength("overhang", 600), length("thickness", 150, true),
                          numbers("gables", {}),       // of a gable roof: the edges with one; empty: chosen
                          nonNegativeLength("base", 0)},  // above the floor; 0: on the walls
                         checkRoof));
  // A picture to trace, or on a sheet: its lower left corner, and its size here.
  PropSpec opacity = number("opacity", 0.5, 0, 1);
  t.push_back(drawable("image", "Picture",
                       {string("media", "", {}, 64), point("position", {0, 0}), length("width", 1000, true),
                        length("height", 1000, true), angle("rotation", 0), std::move(opacity)},
                       checkImage));
  // ---- schema 4: a geometric rule (ADR-020). Rules with a number are driving dimensions.
  t.push_back({"constraint",
               "Constraint",
               false,
               {
                   string("kind", "coincident",
                          {"coincident", "point_on_curve", "horizontal", "vertical", "parallel", "perpendicular",
                           "tangent", "equal", "concentric", "symmetric", "midpoint", "fixed"}),
                   anchors(3),
               }});
  // ---- schema 5: parts (ADR-021). Solids are derived, never stored.
  t.push_back({"body",
               "Body",
               false,
               {
                   ref("layer", "layer", false),  // Ref{0}: the current layer, filled in on create
                   colour("colour", 0),           // 0: by layer
                   boolean("visible", true),
                   // schema 8: what it is made of, by name, and its kg/m³ (0: not known)
                   string("material", "", {}, 255), number("density", 0, 0, 1e6),
               }});
  // A plane with drawing entities on it (their owner). On a face, its origin is the point of the
  // face's plane nearest the part's origin, moved by x and y.
  t.push_back(step("sketch", "Sketch",
                   {string("plane", "xy", {"xy", "xz", "yz", "face"}), shapes("face", {"face"}, 1),
                    length("offset", 0), boolean("flip", false), length("x", 0), length("y", 0),
                    boolean("visible", true)},
                   checkSketch));
  t.push_back(step("extrude", "Extrude",
                   {ref("sketch", "sketch", false),
                    shapes("areas", {"area"}),  // empty: every closed outline, with its holes
                    result(), ref("body", "body", false),
                    string("extent", "length", {"length", "symmetric", "through", "to_face"}),
                    length("length", 10, true),  // symmetric: in total
                    boolean("reverse", false), shapes("target", {"face"}, 1)},
                   checkExtrude));
  PropSpec turn = angle("angle", 360);
  turn.minExclusive = 0.0;
  turn.maxInclusive = 360.0;
  t.push_back(step("revolve", "Revolve",
                   {ref("sketch", "sketch", false), shapes("areas", {"area"}), result(), ref("body", "body", false),
                    string("axis", "x", {"x", "y", "line"}), ref("axis_line", "line", true), turn,
                    boolean("symmetric", false), boolean("reverse", false)},
                   checkRevolve));
  t.push_back(step("fillet", "Fillet",
                   {ref("body", "body", false), shapes("edges", {"edge"}), length("radius", 2, true)}, checkEdges));
  t.push_back(step("chamfer", "Chamfer",
                   {ref("body", "body", false), shapes("edges", {"edge"}), length("distance", 1, true)}, checkEdges));
  t.push_back(step("shell", "Shell",
                   {ref("body", "body", false), shapes("faces", {"face"}), length("thickness", 2, true)}, checkShell));
  t.push_back(step("combine", "Combine",
                   {ref("body", "body", false), ref("tool", "body", false),
                    string("result", "add", {"add", "cut", "keep"}), boolean("keep_tool", false)},
                   checkCombine));
  // A sketch curve that follows an edge of the solid.
  t.push_back({"projection", "Projection", false, {anchors(1), shapes("source", {"edge"}, 1)}, checkProjection});
  // ---- schema 8: more steps, imported parts and assemblies (ADR-024)
  // At every point and circle of a sketch, against its normal: into the face it is drawn on.
  PropSpec headAngle = angle("head_angle", 90), tip = angle("tip", 118), turned = angle("angle", 360), slant = angle("angle", 2);
  headAngle.minInclusive = 10.0, headAngle.maxInclusive = 170.0;
  tip.minInclusive = 10.0, tip.maxInclusive = 180.0;  // of the drill; 180: a flat bottom
  turned.minExclusive = 0.0, turned.maxInclusive = 360.0;
  slant.minExclusive = 0.0, slant.maxInclusive = 80.0;
  t.push_back(step("hole", "Hole",
                   {ref("sketch", "sketch", false), ref("body", "body", false),
                    string("kind", "plain", {"plain", "counterbore", "countersink"}), length("diameter", 5.5, true),
                    string("extent", "through", {"through", "depth"}), length("depth", 10, true),  // to where the tip begins
                    std::move(tip), nonNegativeLength("head_diameter", 10), nonNegativeLength("head_depth", 5.4),
                    std::move(headAngle), string("thread", "", {}, 64),    // "M6", "M6x0.75"; not modelled
                    nonNegativeLength("thread_depth", 0),                  // 0: as deep as the hole
                    boolean("reverse", false)},
                   checkHole));
  // Copies of what some steps added or cut, or of the whole body. `count` has the original in it.
  t.push_back(step("pattern", "Pattern",
                   {ref("body", "body", false), refs("steps", kRepeatable, 100), string("kind", "linear", {"linear", "circular"}),
                    string("axis", "x", {"x", "y", "z", "shape"}), shapes("along", {"edge", "face"}, 1),
                    integer("count", 3, 1, double(kMaxCopies)), length("distance", 20, true), boolean("reverse", false),
                    string("axis2", "y", {"x", "y", "z", "shape"}), shapes("along2", {"edge", "face"}, 1),
                    integer("count2", 1, 1, double(kMaxCopies)), length("distance2", 20, true), boolean("reverse2", false),
                    std::move(turned)},  // circular: from the first to the last, or a full turn with even gaps
                   checkPattern));
  t.push_back(step("mirror", "Mirror",
                   {ref("body", "body", false), refs("steps", kRepeatable, 100),
                    string("plane", "yz", {"xy", "xz", "yz", "face"}), shapes("face", {"face"}, 1), length("offset", 0)},
                   checkMirror));
  t.push_back(step("sweep", "Sweep",
                   {ref("sketch", "sketch", false), shapes("areas", {"area"}), ref("path", "sketch", false), result(),
                    ref("body", "body", false)},
                   checkSweep));
  t.push_back(step("loft", "Loft",
                   {refs("sections", "sketch", kMaxSections), boolean("ruled", false), result(), ref("body", "body", false)},
                   checkLoft));
  t.push_back(step("draft", "Draft",
                   {ref("body", "body", false), shapes("faces", {"face"}), string("plane", "xy", {"xy", "xz", "yz", "face"}),
                    shapes("neutral", {"face"}, 1), length("offset", 0), std::move(slant), boolean("reverse", false)},
                   checkDraft));
  // Where something from a file lies: moved, and turned about X, then Y, then Z.
  const auto placed = [](std::vector<PropSpec> own) {
    for (const char* p : {"x", "y", "z"}) own.push_back(length(p, 0));
    for (const char* p : {"rx", "ry", "rz"}) own.push_back(angle(p, 0));
    own.push_back(number("scale", 1, 1e-6, 1e6));
    return own;
  };
  // One solid of a STEP or IGES file, which is kept in the document under its checksum.
  t.push_back(step("imported", "Imported part",
                   placed({ref("body", "body", false), string("media", "", {}, 64), string("format", "step", {"step", "iges"}),
                           string("file", "", {}, 255), integer("index", 1, 1, 100000)}),
                   checkImported));
  // A mesh from an STL or OBJ file: to look at and measure, not to work on.
  t.push_back({"mesh", "Mesh", false,
               placed({ref("layer", "layer", false), colour("colour", 0), boolean("visible", true), string("media", "", {}, 64),
                       string("format", "stl", {"stl", "obj"}), string("file", "", {}, 255)}),
               checkMesh});
  // Parts put together. What is in it has it as its owner, as on a sheet.
  t.push_back({"assembly", "Assembly", false, {number("order", 0, -1e9, 1e9)}});
  t.push_back({"instance", "Part", false,
               {ref("owner", "assembly", false), ref("body", "body", false),
                numbers("place", {0, 0, 0, 0, 0, 0, 1}),  // where its origin is, and how it is turned (x, y, z, w)
                boolean("fixed", false), boolean("visible", true), colour("colour", 0)},  // 0: the body's
               checkInstance});
  // The first shape's part and the second's: faces against each other or level with each other, or
  // on one axis.
  t.push_back({"mate", "Mate", false,
               {ref("owner", "assembly", false), string("kind", "against", {"against", "level", "axis"}),
                shapes("shapes", {"edge", "face"}, 2), length("offset", 0), boolean("flip", false),
                boolean("suppressed", false)},
               checkMate});
  // ---- schema 6: drawing sheets (ADR-022). Lengths on a sheet are millimetres of paper, from its
  // lower left corner.
  t.push_back({"sheet",
               "Sheet",
               false,
               {
                   string("paper", "A3", paperNames()), boolean("landscape", true),
                   nonNegativeLength("margin", 10),   // from the edge to the frame...
                   nonNegativeLength("binding", 20),  // ...and on the left, where it is filed
                   boolean("frame", true), string("projection", "first", {"first", "third"}),
                   length("text_height", 2.5, true),  // of its dimensions; arrows and gaps go with it
                   number("order", 0, -1e9, 1e9),
               },
               checkSheet});
  // A frame that shows the drawing, or the part from one side. `target`, in the coordinates of what
  // is shown, lies at `position` on the sheet.
  t.push_back({"view",
               "View",
               false,
               {
                   ref("owner", "sheet", false), ref("layer", "layer", false),
                   string("kind", "part", {"model", "part", "assembly"}), point("position", {0, 0}), point("target", {0, 0}),
                   number("scale", 1, 1e-6, 1e6),  // 1:scale
                   nonNegativeLength("width", 0), nonNegativeLength("height", 0),  // on paper; 0: all of a part
                   refs("hidden", "layer|body|instance", 10000),
                   ref("floor", "level", true),  // schema 7: of a drawing view; 0: the ground floor
                   ref("assembly", "assembly", true),  // schema 8: of an assembly's view
                   boolean("caption", false),  // its name and scale below it
                   // of a part: where the sheet's right and up point in space
                   numbers("axes", {1, 0, 0, 0, 0, 1}), string("hidden_lines", "dashed", {"dashed", "none"}),
                   boolean("tangent_edges", true),
                   // a view beside another keeps in line with it, at its scale
                   ref("parent", "view", true), string("align", "none", {"none", "horizontal", "vertical"}),
                   // a section: the line it is cut along on its parent, its letter, and where the
                   // cut lies along the view's direction
                   points("cut", {}), boolean("flip", false), string("letter", "", {}, 16), length("cut_at", 0),
               },
               checkView});
  // A text of a block that each insert fills in; its own `text` stands where an insert has none.
  t.push_back(drawable("field", "Field",
                       {point("position", {0, 0}), length("height", 2.5, true), angle("rotation", 0),
                        string("tag", "FIELD", {}, 255), string("prompt", "", {}, 1024), string("text", "", {}, 65536),
                        string("halign", "left", {"left", "center", "right"}),
                        string("valign", "baseline", {"baseline", "bottom", "middle", "top"}),
                        string("font", "standard", {}, 64), nonNegativeLength("width", 0)},  // squeezed into it; 0: any
                       checkField));
  t.push_back(drawable("leader", "Leader",
                       {points("points", {{0, 0, 0}, {10, 10, 0}}), string("text", "", {}, 65536),
                        length("height", 2.5, true), string("tip", "arrow", {"arrow", "dot", "none"}),
                        string("note", "", {"", "hole"}),  // schema 8: its text says what the hole is
                        ref("view", "view", true), shapes("shapes", {"edge", "vertex", "face"}, 1),
                        string("font", "standard", {}, 64)},  // schema 9
                       checkLeader));
  t.push_back(drawable("centre_mark", "Centre mark",
                       {string("kind", "mark", {"mark", "line"}),
                        points("points", {{0, 0, 0}, {5, 0, 0}}),  // mark: the centre, a point of the circle
                        ref("view", "view", true), shapes("shapes", {"edge", "face"}, 2)},
                       checkCentreMark));
  PropSpec columns = numbers("columns", {30, 30}), rows = numbers("rows", {7, 7});
  columns.maxItems = rows.maxItems = kMaxTableLines;
  PropSpec cells = strings("cells", 100'000);
  cells.def = Strings(4);
  t.push_back(drawable("table", "Table",
                       {point("position", {0, 0}),  // its upper left corner
                        std::move(columns), std::move(rows), std::move(cells),  // row by row
                        length("height", 2.5, true), boolean("header", true),
                        string("source", "", {"", "rooms", "bodies", "assembly"}),  // filled in from these, or by hand
                        ref("of", "assembly", true),  // schema 8: whose parts it lists
                        string("font", "standard", {}, 64)},  // schema 9
                       checkTable));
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
  // schema 9 (ADR-025): objects that are selected and moved as one. Each is in one group at most.
  std::string groupable = "view";
  for (const TypeSpec& s : t) {
    if (s.drawable2d || s.plan) groupable += "|" + s.name;
  }
  t.push_back({"group", "Group", false, {refs("members", groupable, 100'000)}});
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
