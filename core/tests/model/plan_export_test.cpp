// SPDX-License-Identifier: GPL-3.0-or-later
// Plan to Draft (M3 step 11): a plan as ordinary drawing entities on the standard layers, and
// DXF export of a plan through it.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "document/document.h"
#include "document/schema.h"
#include "io/dxf.h"
#include "plan/to_drawing.h"

using namespace aiocad;
using namespace aiocad::plan;

namespace {

template <class T>
const T& p(const doc::Entity& e, const char* k) {
  return std::get<T>(e.props.at(k));
}

struct House {
  doc::Document d;
  EntityId door = 0, window = 0, line = 0, insert = 0, block = 0;
  EntityId wall(Vec2 a, Vec2 b, double t = 230) {
    const EntityId id = d.create("wall", "");
    d.set(id, "start", doc::Point{a.x, a.y});
    d.set(id, "end", doc::Point{b.x, b.y});
    d.set(id, "thickness", t);
    return id;
  }
  House() {
    d.begin("plan");
    std::vector<EntityId> w = {wall({0, 0}, {6000, 0}), wall({6000, 0}, {6000, 4000}), wall({6000, 4000}, {0, 4000}),
                               wall({0, 4000}, {0, 0}), wall({3500, 0}, {3500, 4000}, 115)};
    door = d.create("opening", "");
    d.set(door, "wall", doc::Ref{w[0]});
    d.set(door, "offset", 1200.0);
    window = d.create("opening", "");
    d.set(window, "wall", doc::Ref{w[2]});
    d.set(window, "kind", std::string("window"));
    d.set(window, "width", 1500.0);
    d.set(window, "offset", 1500.0);
    const EntityId col = d.create("column", "");
    d.set(col, "centre", doc::Point{1500, 2000});
    const EntityId room = d.create("room", "");
    d.rename(room, "Living");
    d.set(room, "label", doc::Point{1700, 2500});
    const EntityId plot = d.create("plot", "");
    d.set(plot, "vertices", doc::Points{{-2000, -3000, 0}, {8000, -3000, 0}, {8000, 6000, 0}, {-2000, 6000, 0}});
    const EntityId north = d.create("north_arrow", "");
    d.set(north, "position", doc::Point{7000, 5000});
    // A library block and its insert, and an ordinary line: copied as they are.
    block = d.create("block", "Bed");
    d.set(block, "height", 500.0);
    const EntityId edge = d.create("line", "");
    d.set(edge, "owner", doc::Ref{block});
    d.set(edge, "end", doc::Point{1800, 0});
    insert = d.create("insert", "");
    d.set(insert, "block", doc::Ref{block});
    d.set(insert, "position", doc::Point{4000, 1000});
    line = d.create("line", "");
    d.set(line, "start", doc::Point{-1000, -1000});
    d.commit();
  }
};

std::map<std::string, EntityId> layersOf(const doc::Document& d) {
  std::map<std::string, EntityId> out;
  for (EntityId id : d.list("layer")) out[d.get(id)->name] = id;
  return out;
}

std::vector<doc::Entity> on(const doc::Document& d, EntityId layer, const char* type) {
  std::vector<doc::Entity> out;
  for (EntityId id : d.list(type)) {
    auto e = d.get(id);
    if (p<doc::Ref>(*e, "layer").id == layer) out.push_back(*e);
  }
  return out;
}

}  // namespace

TEST(PlanExport, PlanObjectsBecomeDrawingEntitiesOnStandardLayers) {
  House h;
  const DrawingExport x = asDrawing(h.d);
  ASSERT_TRUE(x.document);
  const doc::Document& g = *x.document;
  EXPECT_EQ(x.planObjects, 11u);  // 5 walls, 2 openings, column, room, plot, north arrow
  EXPECT_FALSE(g.dirty());
  EXPECT_FALSE(g.canUndo());
  for (const auto& e : g.snapshot()) EXPECT_FALSE(doc::findType(e.type)->plan) << e.type;

  const auto layers = layersOf(g);
  for (const char* name : {"0", "A-WALL", "A-WALL-PATT", "A-DOOR", "A-GLAZ", "A-COLS", "A-AREA-IDEN", "C-PROP",
                           "A-ANNO-SYMB", "A-ANNO-DIMS"}) {
    EXPECT_TRUE(layers.count(name)) << name;
  }
  // Walls: face lines, heavy, and the poché as solid hatches in its blended colour.
  const auto faces = on(g, layers.at("A-WALL"), "line");
  EXPECT_GE(faces.size(), 12u);
  for (const auto& e : faces) EXPECT_EQ(p<int64_t>(e, "lineweight"), 50);
  const auto poche = on(g, layers.at("A-WALL-PATT"), "hatch");
  ASSERT_FALSE(poche.empty());
  EXPECT_EQ(p<std::string>(poche[0], "pattern"), "SOLID");
  EXPECT_NE(p<doc::Colour>(poche[0], "colour").rgba, 0u);
  // The door: its leaf (800 = 900 less two 50 frames) and a quarter-circle swing.
  const auto arcs = on(g, layers.at("A-DOOR"), "arc");
  ASSERT_EQ(arcs.size(), 1u);
  EXPECT_NEAR(p<double>(arcs[0], "radius"), 800, 1e-6);
  double sweep = p<double>(arcs[0], "end_angle") - p<double>(arcs[0], "start_angle");
  if (sweep < 0) sweep += 360;
  EXPECT_NEAR(sweep, 90, 1e-6);
  bool leaf = false;
  for (const auto& e : on(g, layers.at("A-DOOR"), "line")) {
    const auto a = p<doc::Point>(e, "start"), b = p<doc::Point>(e, "end");
    leaf = leaf || std::abs(std::hypot(b.x - a.x, b.y - a.y) - 800) < 1e-6;
  }
  EXPECT_TRUE(leaf);
  // The window: two sills and two glass lines, the length of the opening.
  const auto glaz = on(g, layers.at("A-GLAZ"), "line");
  EXPECT_EQ(glaz.size(), 4u);
  // The room: its name and carpet area, centred on the label point.
  const auto texts = on(g, layers.at("A-AREA-IDEN"), "text");
  ASSERT_EQ(texts.size(), 1u);
  EXPECT_EQ(p<std::string>(texts[0], "text").rfind("Living\n", 0), 0u);
  EXPECT_NE(p<std::string>(texts[0], "text").find("m\xC2\xB2"), std::string::npos);
  EXPECT_TRUE(p<bool>(texts[0], "multiline"));
  EXPECT_EQ(p<std::string>(texts[0], "halign"), "center");
  EXPECT_DOUBLE_EQ(p<double>(texts[0], "height"), 250);
  // The automatic dimensions as linear dimensions, in a style sized for 1:100.
  const auto dims = on(g, layers.at("A-ANNO-DIMS"), "dimension");
  EXPECT_GE(dims.size(), 8u);
  for (const auto& e : dims) EXPECT_EQ(p<std::string>(e, "kind"), "linear");
  EXPECT_DOUBLE_EQ(p<double>(*g.get(doc::kDocumentEntity), "dim_text_height"), 250);
  // The north arrow: a circle and the N.
  EXPECT_EQ(on(g, layers.at("A-ANNO-SYMB"), "circle").size(), 1u);
  EXPECT_EQ(on(g, layers.at("A-ANNO-SYMB"), "text").size(), 1u);
  EXPECT_EQ(on(g, layers.at("C-PROP"), "line").size(), 4u);
  EXPECT_EQ(on(g, layers.at("A-COLS"), "hatch").size(), 1u);

  // Everything else is copied, ids and all.
  ASSERT_TRUE(g.get(h.line));
  EXPECT_EQ(*g.get(h.line), *h.d.get(h.line));
  ASSERT_TRUE(g.get(h.insert));
  EXPECT_EQ(p<doc::Ref>(*g.get(h.insert), "block").id, h.block);
  EXPECT_DOUBLE_EQ(p<double>(*g.get(h.block), "height"), 500);
  EXPECT_EQ(g.list("block").size(), 1u);

  // A drawing has no plan objects: converting it again changes nothing.
  const DrawingExport again = asDrawing(g);
  EXPECT_EQ(again.planObjects, 0u);
  EXPECT_EQ(again.entities, 0u);
  EXPECT_EQ(again.document->snapshot(), g.snapshot());
}

TEST(PlanExport, ColoursAndLayersFollowTheObjectsLayers) {
  House h;
  h.d.begin("layers");
  const EntityId red = h.d.create("layer", "Red walls");
  h.d.set(red, "colour", doc::Colour{0xC03030FF});
  for (EntityId w : h.d.list("wall")) h.d.set(w, "layer", doc::Ref{red});
  // An A-DOOR layer of the user's own: used, not duplicated.
  const EntityId doors = h.d.create("layer", "a-door");
  h.d.set(doors, "colour", doc::Colour{0x208020FF});
  h.d.set(h.door, "layer", doc::Ref{doors});
  h.d.commit();
  const DrawingExport x = asDrawing(h.d);
  const doc::Document& g = *x.document;
  const auto layers = layersOf(g);
  EXPECT_FALSE(layers.count("A-DOOR"));
  EXPECT_EQ(p<doc::Colour>(*g.get(layers.at("A-WALL")), "colour").rgba, 0xC03030FFu);
  // Face lines by layer; the door's symbols on the user's layer, by layer too.
  for (const auto& e : on(g, layers.at("A-WALL"), "line")) EXPECT_EQ(p<doc::Colour>(e, "colour").rgba, 0u);
  EXPECT_EQ(on(g, doors, "arc").size(), 1u);
  for (const auto& e : on(g, doors, "arc")) EXPECT_EQ(p<doc::Colour>(e, "colour").rgba, 0u);
}

TEST(PlanExport, DxfOfAPlanIsItsDrawing) {
  House h;
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/plan_export.dxf";
  const io::DxfReport rep = io::exportDxf(h.d, path, "AC1027");
  ASSERT_FALSE(rep.notes.empty());
  EXPECT_NE(rep.notes[0].find("11 plan objects were written"), std::string::npos) << rep.notes[0];
  EXPECT_TRUE(rep.leftOut.empty());
  const io::DxfImport back = io::importDxfFile(path);
  const doc::Document& g = *back.document;
  const auto layers = layersOf(g);
  for (const char* name : {"A-WALL", "A-WALL-PATT", "A-DOOR", "A-GLAZ", "A-AREA-IDEN", "A-ANNO-DIMS"}) {
    EXPECT_TRUE(layers.count(name)) << name;
  }
  EXPECT_EQ(on(g, layers.at("A-DOOR"), "arc").size(), 1u);
  EXPECT_FALSE(on(g, layers.at("A-WALL-PATT"), "hatch").empty());
  EXPECT_GE(on(g, layers.at("A-ANNO-DIMS"), "dimension").size(), 8u);
  EXPECT_EQ(on(g, layers.at("A-AREA-IDEN"), "text").size(), 1u);
  EXPECT_EQ(g.list("insert").size(), 1u);
}

// DWG (experimental) holds the same drawing as DXF: the same entities on the same layers, with
// the same geometry.
TEST(PlanExport, DwgOfAPlanIsItsDrawing) {
  House h;
  const std::string dxf = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/plan_export.dxf";
  const std::string dwg = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/plan_export.dwg";
  io::exportDxf(h.d, dxf, "AC1027");
  const io::DxfReport rep = io::exportDwg(h.d, dwg, "AC1027");
  ASSERT_FALSE(rep.notes.empty());
  EXPECT_NE(rep.notes[0].find("11 plan objects were written"), std::string::npos) << rep.notes[0];
  EXPECT_TRUE(rep.leftOut.empty()) << rep.toJson();
  const io::DxfImport a = io::importDxfFile(dxf), b = io::importDwgFile(dwg);
  EXPECT_TRUE(b.report.leftOut.empty()) << b.report.toJson();
  // Per layer and type: how many, and a sum of their numbers (points, sizes, angles, text).
  auto summary = [](const doc::Document& g) {
    std::map<std::string, std::pair<size_t, double>> out;
    const auto layers = layersOf(g);
    for (const auto& [name, id] : layers) {
      for (const char* type : {"line", "arc", "circle", "polyline", "hatch", "text", "dimension", "insert"}) {
        for (const auto& e : on(g, id, type)) {
          auto& [n, sum] = out[name + "/" + type];
          ++n;
          for (const auto& [k, v] : e.props) {
            if (k == "layer" || k == "owner" || k == "block" || k == "pattern_lines") continue;
            if (auto x = std::get_if<double>(&v)) sum += *x;
            if (auto x = std::get_if<doc::Point>(&v)) sum += x->x + 2 * x->y;
            if (auto x = std::get_if<doc::Points>(&v)) {
              for (const auto& q : *x) sum += q.x + 2 * q.y + 3 * q.w;
            }
            if (auto x = std::get_if<std::string>(&v)) sum += double(x->size());
          }
        }
      }
    }
    return out;
  };
  const auto sa = summary(*a.document), sb = summary(*b.document);
  EXPECT_GE(sa.size(), 8u);
  ASSERT_EQ(sa.size(), sb.size());
  for (const auto& [key, v] : sa) {
    SCOPED_TRACE(key);
    ASSERT_TRUE(sb.count(key));
    EXPECT_EQ(v.first, sb.at(key).first);
    EXPECT_NEAR(v.second, sb.at(key).second, 1e-6 * std::max(1.0, std::fabs(v.second)));
  }
}

// A plan no deeper than its one thin wall: no overall depth, rather than one of zero length, which
// a drawing can't hold (found by the plan fuzzer).
TEST(PlanExport, AThinWallAlone) {
  doc::Document d;
  d.begin("wall");
  const EntityId w = d.create("wall");
  d.set(w, "start", doc::Point{0, 0});
  d.set(w, "end", doc::Point{3000, 0});
  d.set(w, "thickness", 1.0);
  d.commit();
  const DrawingExport x = asDrawing(d);
  const auto dims = x.document->list("dimension");
  EXPECT_FALSE(dims.empty());  // its length
  for (EntityId id : dims) EXPECT_EQ(std::get<double>(x.document->get(id)->props.at("rotation")), 0);
}
