// SPDX-License-Identifier: GPL-3.0-or-later
// Sheets as they are drawn (ADR-022): views of drawings, plans and parts, and what is on them.
// The lines of the part are made by hand here; tests/part/view_test.cpp checks the real ones.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/edit.h"
#include "document/geometry.h"
#include "document/sheets.h"
#include "draw2d/annotate.h"
#include "draw2d/linetypes.h"
#include "sheet/attach.h"
#include "sheet/drawing.h"
#include "sheet/pieces.h"

using namespace aiocad;
using namespace aiocad::doc;
using geom2d::Box2;
using geom2d::Vec2;
using sheet::PartLine;
using sheet::PartView;
using sheet::Target;

namespace {

struct Paper {
  Document d;
  EntityId page;
  sheet::Drawer drawer;
  sheet::Options opt;
  Paper() {
    page = make("sheet", {});
  }
  EntityId make(const char* type, const std::map<std::string, Value>& props, const char* name = nullptr) {
    d.begin("make");
    const EntityId id = d.create(type);
    for (const auto& [k, v] : props) d.set(id, k, v);
    if (name) d.rename(id, name);
    d.commit();
    return id;
  }
  void set(EntityId id, const char* prop, Value v) {
    d.begin("set");
    d.set(id, prop, std::move(v));
    d.commit();
  }
  EntityId view(const char* kind, Vec2 at, double scale, Vec2 size = {}) {
    return make("view", {{"owner", Ref{page}}, {"kind", std::string(kind)}, {"position", Point{at.x, at.y}},
                         {"scale", scale}, {"width", size.x}, {"height", size.y}});
  }
  draw2d::Scene scene() const {
    draw2d::Scene s;
    for (const auto& e : d.snapshot()) s.put(e);
    return s;
  }
  // The latest drawing; nothing is remembered from the one before.
  std::shared_ptr<const sheet::Shown> shown(EntityId id) {
    drawer.modelChanged();
    for (const auto& s : drawer.draw(scene(), page, opt)) {
      if (s->id == id) return s;
    }
    return nullptr;
  }
  // A 60 x 40 plate with a hole of 10 at (30, 20), seen from the front; a bar through it from the side.
  void partView(EntityId v) {
    auto p = std::make_shared<PartView>();
    const Vec2 c[4] = {{0, 0}, {60, 0}, {60, 40}, {0, 40}};
    for (int i = 0; i < 4; ++i) p->lines.push_back({PartLine::Edge, false, geom2d::Line{c[i], c[(i + 1) % 4]}, {}, 0});
    p->lines.push_back({PartLine::Edge, false, geom2d::Circle{{30, 20}, 5}, {}, 0});
    p->lines.push_back({PartLine::Edge, true, geom2d::Line{{10, 0}, {10, 40}}, {}, 0});
    p->lines.push_back({PartLine::Smooth, false, geom2d::Line{{50, 0}, {50, 40}}, {}, 0});
    p->bounds = {{0, 0}, {60, 40}};
    p->spots.push_back({{60, 40}, {"vertex", 9, "1", "", {}}});
    auto all = opt.parts ? std::make_shared<sheet::PartViews>(*opt.parts) : std::make_shared<sheet::PartViews>();
    all->views[v] = p;
    opt.parts = all;
  }
  void targets(EntityId id, std::vector<std::optional<Target>> t) {
    auto all = std::make_shared<sheet::PartViews>(*opt.parts);
    all->targets[id] = std::move(t);
    opt.parts = all;
  }
};

double length(const draw2d::Item& item, const std::function<bool(const draw2d::Part&)>& which) {
  double out = 0;
  for (const auto& p : item.parts) {
    if (!which(p)) continue;
    for (const auto& s : p.strokes) {
      for (size_t i = 0; i + 1 < s.size(); ++i) out += geom2d::dist(s[i], s[i + 1]);
    }
  }
  return out;
}
bool any(const draw2d::Part&) { return true; }

void expectBox(const Box2& b, Box2 want, double tol = 1e-9) {
  EXPECT_NEAR(b.min.x, want.min.x, tol);
  EXPECT_NEAR(b.min.y, want.min.y, tol);
  EXPECT_NEAR(b.max.x, want.max.x, tol);
  EXPECT_NEAR(b.max.y, want.max.y, tol);
}

}  // namespace

TEST(SheetDrawing, DrawingAtScale) {
  Paper p;
  const EntityId hidden = p.make("layer", {}, "Hidden here");
  p.make("line", {{"start", Point{0, 0}}, {"end", Point{1000, 0}}});
  p.make("line", {{"start", Point{0, 0}}, {"end", Point{0, 5000}}, {"layer", Ref{hidden}}});
  p.make("line", {{"start", Point{0, 0}}, {"end", Point{0, 9000}}, {"construction", true}});
  const EntityId v = p.view("model", {100, 100}, 20, {600, 600});
  expectBox(p.shown(v)->item.bounds, {{100, 100}, {150, 350}});
  p.set(v, "hidden", Refs{hidden});
  p.set(v, "target", Point{500, 0});
  auto s = p.shown(v);
  expectBox(s->item.bounds, {{75, 100}, {125, 100}});
  // It can be snapped to, by what it is.
  ASSERT_EQ(s->snaps.size(), 1u);
  EXPECT_NE(s->snaps[0].of, v);
  EXPECT_NEAR(std::get<geom2d::Line>(s->snaps[0].geometry.curves.at(0)).b.x, 125, 1e-12);
  // White lines are black on paper.
  EXPECT_EQ(s->item.parts[0].style.rgba, 0x000000FFu);
  // What is on the sheet isn't in the drawing.
  p.make("line", {{"owner", Ref{p.page}}, {"start", Point{0, 0}}, {"end", Point{0, 77}}});
  expectBox(p.shown(v)->item.bounds, {{75, 100}, {125, 100}});
}

TEST(SheetDrawing, WindowCutsLinesAndAreas) {
  Paper p;
  p.make("circle", {{"centre", Point{0, 0}}, {"radius", 100.0}});
  p.make("hatch", {{"vertices", Points{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}}, {"loops", Numbers{4}}});
  const EntityId v = p.view("model", {100, 100}, 10, {40, 8});
  auto s = p.shown(v);
  // The circle of 10 leaves the window of 40 x 8 at its top and bottom: two arcs stay.
  expectBox(s->item.bounds, {{90, 96}, {110, 104}}, 0.03);
  const double arcs = 4 * 10 * std::asin(0.4);
  EXPECT_NEAR(length(s->item, any), arcs, 0.03);
  double area = 0;
  for (const auto& part : s->item.parts) {
    for (const auto& f : part.fills) area += draw2d::area(f);
  }
  EXPECT_NEAR(area, 10 * 8, 1e-6);
  expectBox(s->area, {{80, 96}, {120, 104}});
}

TEST(SheetDrawing, PlanTextsAreAsLargeOnPaperAtEveryScale) {
  Paper p;
  const auto wall = [&](Point a, Point b) { p.make("wall", {{"start", a}, {"end", b}}); };
  wall({0, 0}, {4000, 0}), wall({4000, 0}, {4000, 3000}), wall({4000, 3000}, {0, 3000}), wall({0, 3000}, {0, 0});
  p.make("room", {{"label", Point{2000, 1500}}}, "Study");
  p.set(kDocumentEntity, "auto_dimensions", false);
  const auto inside = [&](double scale) {
    const EntityId v = p.view("model", {200, 150}, scale, {600, 600});
    const auto s = p.shown(v);
    const Vec2 lo = Vec2{200, 150} + Vec2{300, 300} / scale, hi = Vec2{200, 150} + Vec2{3700, 2700} / scale;
    Box2 b;
    for (const auto& part : s->item.parts) {
      for (const auto& k : part.strokes) {
        if (std::all_of(k.begin(), k.end(), [&](Vec2 q) { return Box2{lo, hi}.contains(q); })) {
          for (Vec2 q : k) b.add(q);
        }
      }
    }
    return b;
  };
  const Box2 a = inside(50), b = inside(20);
  EXPECT_GT(a.max.y - a.min.y, 5);  // two lines: the name and the area
  EXPECT_NEAR(a.max.y - a.min.y, b.max.y - b.min.y, 0.01);
}

TEST(SheetDrawing, LinesOfAPart) {
  Paper p;
  const EntityId v = p.view("part", {100, 100}, 2);
  EXPECT_FALSE(p.shown(v)->area.empty());  // before its lines are there it can be picked
  p.partView(v);
  const auto dashed = [](const draw2d::Part& q) { return q.style.lineType == draw2d::lineTypeIndex("dashed"); };
  const auto thin = [&](const draw2d::Part& q) { return !dashed(q) && q.style.weight < 0.2f; };
  auto s = p.shown(v);
  expectBox(s->area, {{100, 100}, {130, 120}});
  EXPECT_NEAR(length(s->item, dashed), 20, 1e-9);
  EXPECT_NEAR(length(s->item, thin), 20, 1e-9);
  EXPECT_NEAR(length(s->item, any), 40 + 100 + geom2d::kPi * 5, 0.05);
  p.set(v, "hidden_lines", std::string("none"));
  p.set(v, "tangent_edges", false);
  EXPECT_NEAR(length(p.shown(v)->item, any), 100 + geom2d::kPi * 5, 0.05);
  // Its caption stands below it.
  p.set(v, "caption", true);
  EXPECT_LT(p.shown(v)->item.bounds.min.y, 97);
  expectBox(p.shown(v)->area, {{100, 100}, {130, 120}});
}

TEST(SheetDrawing, SectionsAreHatched) {
  Paper p;
  const EntityId v = p.view("part", {100, 100}, 1);
  auto part = std::make_shared<PartView>();
  const auto box = [](double x) { return std::vector<Vec2>{{x, 0}, {x + 20, 0}, {x + 20, 20}, {x, 20}, {x, 0}}; };
  part->cuts = {{7, {box(0)}}, {8, {box(20)}}};
  auto all = std::make_shared<sheet::PartViews>();
  all->views[v] = part;
  p.opt.parts = all;
  auto s = p.shown(v);
  double down = 0, up = 0;
  for (const auto& q : s->item.parts) {
    for (const auto& k : q.strokes) {
      const Vec2 d = k.back() - k.front();
      ASSERT_NEAR(std::abs(d.x), std::abs(d.y), 1e-6);
      (d.x * d.y > 0 ? up : down) += geom2d::norm(d);
      EXPECT_EQ(d.x * d.y > 0, k.front().x < 120 - 1e-9 || k.back().x < 120 - 1e-9);
    }
  }
  EXPECT_NEAR(up, 400 / 2.5, 12);
  EXPECT_NEAR(down, 400 / 2.5, 12);
}

TEST(SheetDrawing, CuttingLineOnTheParent) {
  Paper p;
  const EntityId front = p.view("part", {100, 100}, 1);
  const EntityId cut = p.make("view", {{"owner", Ref{p.page}}, {"parent", Ref{front}}, {"letter", std::string("A")},
                                       {"cut", Points{{30, 50, 0}, {30, -10, 0}}}, {"position", Point{200, 100}}});
  const auto s = p.shown(cut);
  EXPECT_NEAR(length(s->item, [](const draw2d::Part& q) { return q.style.lineType == draw2d::lineTypeIndex("center"); }), 60, 1e-9);
  // The arrows point the way the section looks: towards the part of it that stays.
  const Vec3 z = axesOf(*p.d.get(cut)).z;
  const double look = -axesOf(*p.d.get(front)).seen(z).x;
  ASSERT_NEAR(std::abs(look), 1, 1e-12);
  for (const auto& q : s->item.parts) {
    for (const auto& f : q.fills) EXPECT_NEAR(f[0][0].x, 130 + look * 7.5, 1e-9);
  }
}

TEST(SheetDrawing, DimensionsFollowThePart) {
  Paper p;
  const EntityId v = p.view("part", {100, 100}, 2);
  p.partView(v);
  const EntityId body = p.make("body", {});
  const EntityId dim = p.make("dimension", {{"owner", Ref{p.page}}, {"view", Ref{v}}, {"kind", std::string("linear")},
                                            {"points", Points{{0, 0, 0}, {60, 0, 0}, {30, -20, 0}}},
                                            {"shapes", Shapes{{"edge", body, "a", "", {}}}}});
  const auto count = [&] {
    size_t n = 0;
    for (const auto s = p.shown(dim); const auto& q : s->item.parts) n += q.strokes.size();
    return n;
  };
  // Before the engine is done it stands where it was, 10 mm of paper below, as thin lines.
  expectBox({{p.shown(dim)->item.bounds.min.x, 0}, {p.shown(dim)->item.bounds.max.x, 0}}, {{100, 0}, {130, 0}}, 0.6);
  EXPECT_FLOAT_EQ(p.shown(dim)->item.parts[0].style.weight, 0.18f);
  p.targets(dim, {Target{Target::Line, {0, 0}, {90, 0}, 0}});
  EXPECT_NEAR(p.shown(dim)->item.bounds.max.x, 145, 0.6);
  EXPECT_NEAR(p.shown(dim)->item.bounds.min.x, 100, 0.6);
  const size_t before = count();
  // Its edge is gone: it stays where it was, marked.
  p.targets(dim, {std::nullopt});
  EXPECT_GT(count(), before);
  EXPECT_EQ(p.shown(dim)->item.parts[0].style.rgba, 0xD02020FFu);
  EXPECT_NEAR(p.shown(dim)->item.bounds.max.x, 130, 0.6);
}

TEST(SheetDrawing, SaysTrueSizes) {
  Paper p;
  const EntityId v = p.view("model", {100, 100}, 50, {200, 200});
  const auto dim = [&](EntityId view, Point a, Point b, const char* text) {
    std::map<std::string, Value> props{{"owner", Ref{p.page}}, {"points", Points{{a.x, a.y, 0}, {b.x, b.y, 0}, {a.x, a.y + 1000, 0}}}, {"text", std::string(text)}};
    if (view) props["view"] = Ref{view};
    return p.make("dimension", props);
  };
  const auto strokes = [&](EntityId id) {
    size_t n = 0;
    for (const auto s = p.shown(id); const auto& q : s->item.parts) n += q.strokes.size();
    return n;
  };
  EXPECT_EQ(strokes(dim(v, {0, 0}, {3000, 0}, "")), strokes(dim(v, {0, 0}, {3000, 0}, "3000")));
  EXPECT_EQ(strokes(dim(v, {0, 0}, {3000, 0}, "2x <>")), strokes(dim(v, {0, 0}, {3000, 0}, "2x 3000")));
}

// Every way a dimension, leader or centre mark can hold on to a part, by hand.
TEST(SheetAttach, Points) {
  Entity e;
  e.type = "dimension";
  e.props = {{"kind", std::string("linear")}, {"rotation", 0.0}, {"points", Points{{0, 0, 0}, {10, 0, 0}, {5, 20, 0}}}};
  const auto points = [&](std::vector<std::optional<Target>> on) { return sheet::attachedPoints(e, on); };
  const auto is = [](const std::optional<Points>& p, std::vector<Vec2> want) {
    ASSERT_TRUE(p);
    ASSERT_EQ(p->size(), want.size());
    for (size_t i = 0; i < want.size(); ++i) {
      EXPECT_NEAR((*p)[i].x, want[i].x, 1e-9) << i;
      EXPECT_NEAR((*p)[i].y, want[i].y, 1e-9) << i;
    }
  };
  const auto point = [](Vec2 a) { return Target{Target::Point, a, {}, 0}; };
  const auto line = [](Vec2 a, Vec2 b, double r = 0) { return Target{Target::Line, a, b, r}; };
  const auto circle = [](Vec2 a, double r) { return Target{Target::Circle, a, {}, r}; };
  is(points({line({0, 0}, {20, 0})}), {{0, 0}, {20, 0}, {10, 20}});
  is(points({point({1, 1}), point({21, 1})}), {{1, 1}, {21, 1}, {11, 21}});
  // Between two circles: between their centres.
  is(points({circle({1, 1}, 3), circle({21, 1}, 4)}), {{1, 1}, {21, 1}, {11, 21}});
  // Between two upright lines: from their ends nearer to the dimension line.
  is(points({line({0, -5}, {0, 5}), line({30, 5}, {30, -5})}), {{0, 5}, {30, 5}, {15, 25}});
  is(points({line({0, -5}, {0, 5}), point({30, 5})}), {{0, 5}, {30, 5}, {15, 25}});
  // Across a round face seen from the side.
  is(points({line({5, 0}, {5, 12}, 8)}), {{-3, 12}, {13, 12}, {5, 32}});
  is(points({circle({5, 0}, 8)}), {{-3, 0}, {13, 0}, {5, 20}});
  EXPECT_FALSE(points({point({1, 1}), std::nullopt}));
  EXPECT_FALSE(points({}));
  EXPECT_FALSE(points({point({1, 1})}));
  e.props["kind"] = std::string("aligned");
  is(points({line({0, 0}, {40, 0}), line({0, 30}, {40, 30})}), {{0, 0}, {0, 30}, {-20, 15}});
  EXPECT_FALSE(points({line({0, 0}, {40, 0}), line({0, 30}, {40, 31})}));  // not one distance
  e.props["kind"] = std::string("diameter");
  is(points({circle({5, 0}, 8)}), {{5, -8}, {5, 8}, {5, 23}});
  e.props["kind"] = std::string("radial");
  EXPECT_FALSE(points({line({0, 0}, {40, 0})}));
  e.props["kind"] = std::string("angular");
  e.props["points"] = Points{{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {5, 5, 0}};
  is(points({line({0, 0}, {20, 0}), line({0, 0}, {20, 20})}),
     {{0, 0}, {20, 0}, {20, 20}, geom2d::polar(geom2d::kPi / 8, std::sqrt(50))});

  e = {};
  e.type = "leader";
  e.props = {{"points", Points{{0, 0, 0}, {10, 10, 0}, {20, 10, 0}}}};
  is(points({point({3, 3})}), {{3, 3}, {10, 10}, {20, 10}});
  is(points({line({-5, 1}, {5, 1})}), {{0, 1}, {10, 10}, {20, 10}});
  is(points({circle({10, 0}, 4)}), {{10, 4}, {10, 10}, {20, 10}});
  e = {};
  e.type = "centre_mark";
  e.props = {{"kind", std::string("mark")}, {"points", Points{{0, 0, 0}, {5, 0, 0}}}};
  is(points({circle({10, 0}, 4)}), {{10, 0}, {14, 0}});
  EXPECT_FALSE(points({line({0, 0}, {1, 0})}));
  e.props["kind"] = std::string("line");
  is(points({line({0, 0}, {0, 9}, 4)}), {{0, 0}, {0, 9}});
  is(points({circle({0, 0}, 4), circle({0, 9}, 2)}), {{0, 0}, {0, 9}});
  is(points({line({0, 0}, {0, 9}), line({10, 9}, {10, 1})}), {{5, 0.5}, {5, 9}});
}

TEST(SheetDrawing, TitleBlockTexts) {
  Paper p;
  p.d.begin("name");
  p.d.rename(p.page, "Enclosure");
  p.d.commit();
  p.make("sheet", {{"order", -1.0}}, "Cover");
  p.view("part", {100, 100}, 0.5);
  const auto t = sheet::textsOf(p.scene(), p.page);
  EXPECT_EQ(t.at("sheet"), "Enclosure");
  EXPECT_EQ(t.at("number"), "2");
  EXPECT_EQ(t.at("count"), "2");
  EXPECT_EQ(t.at("scale"), "2:1");
  EXPECT_EQ(draw2d::filled("{number}/{count} {what} {", t), "2/2 {what} {");

  const EntityId block = p.make("block", {}, "Title");
  p.make("field", {{"owner", Ref{block}}, {"tag", std::string("TITLE")}, {"text", std::string("{sheet}")}, {"width", 20.0}});
  const EntityId insert = p.make("insert", {{"owner", Ref{p.page}}, {"block", Ref{block}}, {"position", Point{100, 10}}});
  const double w = p.shown(insert)->item.bounds.max.x - 100;
  EXPECT_NEAR(w, draw2d::textWidth("Enclosure", 2.5), 0.6);
  // Its own text, squeezed into the field's width.
  p.set(insert, "fields", Strings{"TITLE", "A title that is far too long for it"});
  EXPECT_NEAR(p.shown(insert)->item.bounds.max.x, 120, 0.6);
}

TEST(SheetDrawing, Tables) {
  Paper p;
  for (const char* n : {"Bolt", "Plate", "Bolt"}) p.make("body", {}, n);
  const EntityId t = p.make("table", {{"owner", Ref{p.page}}, {"position", Point{50, 200}}, {"columns", Numbers{10, 40, 20}},
                                      {"rows", Numbers{8, 6}}, {"cells", Strings(6)}, {"source", std::string("bodies")}});
  // A header of 8 and two rows of 6.
  expectBox(p.shown(t)->item.bounds, {{50, 180}, {120, 200}});
  p.make("body", {}, "Nut");
  expectBox(p.shown(t)->item.bounds, {{50, 174}, {120, 200}});
}

TEST(SheetDrawing, PartsListWithMass) {
  Paper p;
  const auto body = [&](const char* name, const char* material, double density) {
    return p.make("body", {{"material", std::string(material)}, {"density", density}}, name);
  };
  const EntityId bolt = body("Bolt", "Steel", 7850), plate = body("Plate", "Aluminium", 2700), other = body("Bolt", "Steel", 7850);
  const auto cells = [&](size_t columns, const sheet::PartViews* parts, const char* source = "bodies", EntityId of = 0) {
    doc::Entity t{0, "table", "", {}};
    t.props = {{"source", std::string(source)}, {"columns", Numbers(columns, 10)}, {"rows", Numbers{8, 6}}, {"of", Ref{of}}};
    return std::get<Strings>(sheet::filledIn(p.scene(), t, parts)->props.at("cells"));
  };
  EXPECT_EQ(cells(3, nullptr), (Strings{"Item", "Name", "Quantity", "1", "Bolt", "2", "2", "Plate", "1"}));
  sheet::PartViews parts;
  parts.volumes = {{bolt, 1000}, {plate, 1e6}, {other, 1000}};
  EXPECT_EQ(cells(5, &parts), (Strings{"Item", "Name", "Quantity", "Material", "Mass", "1", "Bolt", "2", "Steel", "15.7 g", "2",
                                       "Plate", "1", "Aluminium", "2.7 kg", "", "Total", "3", "", "2.716 kg"}));
  parts.volumes.erase(plate);  // it has no solid
  EXPECT_EQ(cells(5, &parts), (Strings{"Item", "Name", "Quantity", "Material", "Mass", "1", "Bolt", "2", "Steel", "15.7 g", "2",
                                       "Plate", "1", "Aluminium", ""}));
  // Of an assembly: what is in it, as often as it is.
  const EntityId assembly = p.make("assembly", {}), empty = p.make("assembly", {});
  for (int i = 0; i < 3; ++i) p.make("instance", {{"owner", Ref{assembly}}, {"body", Ref{plate}}});
  p.make("instance", {{"owner", Ref{empty}}, {"body", Ref{bolt}}});
  EXPECT_EQ(cells(3, nullptr, "assembly", assembly), (Strings{"Item", "Name", "Quantity", "1", "Plate", "3"}));
}

TEST(SheetDrawing, HoleNotes) {
  Paper p;
  const EntityId hole = p.make("hole", {{"sketch", Ref{p.make("sketch", {})}}, {"body", Ref{p.make("body", {})}}});
  const auto note = [&](int times) { return sheet::holeNote(*p.d.get(hole), times, {}); };
  EXPECT_EQ(note(1), "⌀5.5 THRU");
  p.set(hole, "extent", std::string("depth"));
  p.set(hole, "depth", 12.0);
  EXPECT_EQ(note(4), "4 × ⌀5.5 ↧ 12");
  p.set(hole, "kind", std::string("counterbore"));
  EXPECT_EQ(note(4), "4 × ⌀5.5 ↧ 12\n⌴ ⌀10 ↧ 5.4");
  p.set(hole, "kind", std::string("countersink"));
  EXPECT_EQ(note(1), "⌀5.5 ↧ 12\n⌵ ⌀10 × 90°");
  p.set(hole, "kind", std::string("plain"));
  p.set(hole, "thread", std::string("M5"));
  EXPECT_EQ(note(2), "2 × M5 ↧ 12");
  p.set(hole, "thread_depth", 9.0);
  EXPECT_EQ(note(1), "⌀5.5 ↧ 12\nM5 ↧ 9");
  // Both fonts have its signs.
  for (const char* font : {"standard", "simplex"}) {
    for (char32_t c : U"⌀↧⌴⌵×°") EXPECT_TRUE(!c || draw2d::StrokeFont::named(font).has(c)) << font << " " << uint32_t(c);
  }

  // On a sheet, with what the part says of it.
  const EntityId view = p.view("part", {100, 100}, 1), body = p.make("body", {});
  const std::string name = std::to_string(hole) + "/7";
  const EntityId l = p.make("leader", {{"owner", Ref{p.page}}, {"view", Ref{view}}, {"note", std::string("hole")},
                                       {"points", Points{{0, 0, 0}, {20, 20, 0}}}, {"shapes", Shapes{{"edge", body, name + "&3/end", "", {}}}}});
  const auto says = [&](const sheet::PartViews* parts) {
    const auto placed = sheet::placedOnSheet(p.scene(), *p.d.get(p.page), *p.d.get(l), parts);
    return std::pair(std::get<std::string>(placed.entity.props.at("text")), placed.lost);
  };
  EXPECT_EQ(says(nullptr), std::pair(note(1), false));  // not counted yet
  sheet::PartViews parts;
  parts.targets[l] = {Target{Target::Circle, {0, 0}, {}, 2.75}};
  parts.holes[l] = 3;
  EXPECT_EQ(says(&parts), std::pair(note(3), false));
  p.set(l, "text", std::string("DEBURR"));
  EXPECT_EQ(says(&parts).first, note(3) + "\nDEBURR");
  parts.holes.clear();
  parts.targets[l] = {std::nullopt};
  EXPECT_EQ(says(&parts), std::pair(note(1) + " (?)\nDEBURR", true));
}

TEST(SheetDrawing, LeadersAndCentreMarks) {
  Paper p;
  const EntityId l = p.make("leader", {{"owner", Ref{p.page}}, {"points", Points{{0, 0, 0}, {20, 20, 0}}}, {"text", std::string("M6")}});
  auto s = p.shown(l);
  size_t fills = 0;
  for (const auto& q : s->item.parts) fills += q.fills.size();
  EXPECT_EQ(fills, 1u);
  EXPECT_NEAR(s->item.bounds.min.x, 0, 1e-9);
  EXPECT_GT(s->item.bounds.max.x, 24);
  // Text on the other side ends where the leader does.
  p.set(l, "points", Points{{0, 0, 0}, {-20, 20, 0}});
  EXPECT_LT(p.shown(l)->item.bounds.min.x, -24);
  EXPECT_NEAR(p.shown(l)->item.bounds.max.x, 0, 1e-9);
  const EntityId m = p.make("centre_mark", {{"owner", Ref{p.page}}, {"points", Points{{50, 50, 0}, {58, 50, 0}}}});
  expectBox(p.shown(m)->item.bounds, {{39.5, 39.5}, {60.5, 60.5}});
}

// Views move whole; what is on them goes with them, and moves on them in mm of paper.
TEST(SheetEdit, MovesViewsAndWhatIsOnThem) {
  Paper p;
  const EntityId v = p.view("part", {100, 100}, 2);
  const EntityId body = p.make("body", {});
  const Points at{{0, 0, 0}, {60, 0, 0}, {30, -20, 0}};
  const EntityId dim = p.make("dimension", {{"owner", Ref{p.page}}, {"view", Ref{v}}, {"points", at}});
  const EntityId held = p.make("dimension", {{"owner", Ref{p.page}}, {"view", Ref{v}}, {"points", at}, {"shapes", Shapes{{"edge", body, "a", "", {}}}}});
  const auto points = [&](EntityId id) { return std::get<Points>(p.d.get(id)->props.at("points")); };
  edit::transform(p.d, {dim, held}, geom2d::Affine::translate({0, -5}), false, "Move");
  EXPECT_NEAR(points(dim)[0].y, -10, 1e-12);
  EXPECT_NEAR(points(held)[0].y, 0, 1e-12);  // what it measures stays
  EXPECT_NEAR(points(held)[2].y, -30, 1e-12);
  // With its view: nothing on the view changes.
  edit::transform(p.d, {dim, v}, geom2d::Affine::translate({30, 0}), false, "Move");
  EXPECT_NEAR(points(dim)[0].y, -10, 1e-12);
  EXPECT_NEAR(std::get<Point>(p.d.get(v)->props.at("position")).x, 130, 1e-12);
  const auto copies = edit::transform(p.d, {dim, v}, geom2d::Affine::translate({0, 50}), true, "Copy");
  ASSERT_EQ(copies.size(), 2u);
  EXPECT_EQ(std::get<Ref>(p.d.get(copies[1])->props.at("view")).id, copies[0]);
}
