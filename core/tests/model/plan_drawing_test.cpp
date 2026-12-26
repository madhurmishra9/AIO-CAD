// SPDX-License-Identifier: GPL-3.0-or-later
// Plan symbols (ADR-019): walls without seams, openings, columns, room labels, plots, north.
#include <gtest/gtest.h>

#include <cmath>

#include "document/document.h"
#include "draw2d/fill.h"
#include "plan/drawing.h"
#include "plan/outline.h"

using namespace aiocad;
using namespace aiocad::plan;

namespace {

struct Fixture {
  doc::Document d;
  draw2d::Scene scene;
  Input in;
  Plan plan;
  std::vector<Drawing> drawn;
  EntityId wall(Vec2 a, Vec2 b, double t = 230) {
    const EntityId id = d.create("wall", "");
    d.set(id, "start", doc::Point{a.x, a.y});
    d.set(id, "end", doc::Point{b.x, b.y});
    d.set(id, "thickness", t);
    return id;
  }
  void build() {
    for (const auto& e : d.snapshot()) scene.put(e);
    in = inputFrom(d);
    plan = plan::build(in);
    drawn = plan::draw(scene, in, plan, {});
  }
  const Drawing* of(EntityId id) const {
    for (const auto& x : drawn) {
      if (x.id == id) return &x;
    }
    return nullptr;
  }
};

size_t strokeCount(const draw2d::Item& it, float weight = -1) {
  size_t n = 0;
  for (const auto& p : it.parts) {
    if (weight < 0 || p.style.weight == weight) n += p.strokes.size();
  }
  return n;
}
double fillArea(const draw2d::Item& it) {
  double a = 0;
  for (const auto& p : it.parts) {
    for (const auto& f : p.fills) a += draw2d::area(f);
  }
  return a;
}

}  // namespace

TEST(PlanDrawing, WallsShareTheMassWithoutSeams) {
  Fixture f;
  f.d.begin("plan");
  std::vector<EntityId> w = {f.wall({0, 0}, {6000, 0}), f.wall({6000, 0}, {6000, 4000}),
                             f.wall({6000, 4000}, {0, 4000}), f.wall({0, 4000}, {0, 0}),
                             f.wall({2500, 0}, {2500, 4000}, 115)};
  const EntityId door = f.d.create("opening", "");
  f.d.set(door, "wall", doc::Ref{w[0]});
  f.d.set(door, "offset", 1200.0);
  const EntityId win = f.d.create("opening", "");
  f.d.set(win, "wall", doc::Ref{w[2]});
  f.d.set(win, "kind", std::string("window"));
  f.d.set(win, "width", 1500.0);
  f.d.set(win, "offset", 4500.0);  // clear of the internal wall at x = 2500
  f.d.commit();
  f.build();
  // Every boundary edge of the drawn mass belongs to exactly one wall: the face lines are the
  // boundary, with no seams where walls join.
  size_t boundary = 0;
  for (const auto& r : f.plan.drawn) {
    boundary += r.outer.size();
    for (const auto& h : r.holes) boundary += h.size();
  }
  size_t faces = 0;
  double poche = 0;
  for (EntityId id : w) {
    const Drawing* x = f.of(id);
    ASSERT_TRUE(x);
    faces += strokeCount(x->item, 0.5f);
    poche += fillArea(x->item);
    EXPECT_FALSE(x->snap.curves.empty());
  }
  EXPECT_EQ(faces, boundary);
  double mass = 0;
  for (const auto& r : f.plan.drawn) mass += area(r);
  EXPECT_NEAR(poche, mass, 1);

  // The door: a leaf of the clear width (900 - 2 x 50) and its swing.
  const Drawing* dx = f.of(door);
  ASSERT_TRUE(dx);
  bool leaf = false;
  for (const auto& p : dx->item.parts) {
    for (const auto& s : p.strokes) {
      if (s.size() == 2 && std::abs(geom2d::dist(s[0], s[1]) - 800) < 1e-6) leaf = true;
    }
  }
  EXPECT_TRUE(leaf);
  bool swing = false;
  for (const auto& c : dx->snap.curves) swing = swing || std::holds_alternative<geom2d::Arc>(c);
  EXPECT_TRUE(swing);
  // The window: sills on both faces and two glass lines.
  EXPECT_EQ(strokeCount(f.of(win)->item), 4u);
}

TEST(PlanDrawing, OpeningsThatDontFitAreFlagged) {
  Fixture f;
  f.d.begin("plan");
  const EntityId w = f.wall({0, 0}, {2000, 0});
  const EntityId o = f.d.create("opening", "");
  f.d.set(o, "wall", doc::Ref{w});
  f.d.set(o, "width", 3000.0);
  f.d.commit();
  f.build();
  const Drawing* x = f.of(o);
  ASSERT_TRUE(x);
  ASSERT_EQ(x->item.parts.size(), 1u);
  EXPECT_EQ(x->item.parts[0].style.rgba, kProblemColour);
}

TEST(PlanDrawing, RoomLabelsShowTheCarpetArea) {
  EXPECT_EQ(formatArea(12.345e6, "mm"), "12.35 m\xC2\xB2");
  EXPECT_EQ(formatArea(304.8 * 304.8 * 120.04, "ft-in"), "120.0 ft\xC2\xB2");
  Fixture f;
  f.d.begin("plan");
  f.wall({0, 0}, {4000, 0});
  f.wall({4000, 0}, {4000, 3000});
  f.wall({4000, 3000}, {0, 3000});
  f.wall({0, 3000}, {0, 0});
  const EntityId room = f.d.create("room", "Study");
  f.d.set(room, "label", doc::Point{2000, 1500});
  const EntityId lost = f.d.create("room", "Lost");
  f.d.set(lost, "label", doc::Point{9000, 9000});
  f.d.commit();
  f.build();
  const Drawing* x = f.of(room);
  ASSERT_TRUE(x);
  EXPECT_GT(strokeCount(x->item), 10u);  // "Study" and "8.98 m²"
  EXPECT_NEAR(x->item.bounds.centre().x, 2000, 100);
  EXPECT_NEAR(x->item.bounds.centre().y, 1500, 100);
  EXPECT_LT(x->item.bounds.max.y - x->item.bounds.min.y, 1000);
  EXPECT_EQ(f.of(lost)->item.parts[0].style.rgba, kProblemColour);
}

TEST(PlanDrawing, PlotSetbacksAndNorth) {
  Fixture f;
  f.d.begin("plan");
  const EntityId plot = f.d.create("plot", "");
  // Clockwise on purpose: the setbacks still go inwards, edge by edge.
  f.d.set(plot, "vertices", doc::Points{{0, 0, 0}, {0, 15000, 0}, {10000, 15000, 0}, {10000, 0, 0}});
  f.d.set(plot, "setbacks", doc::Numbers{1000, 2000, 1000, 3000});  // left, back, right, front
  const EntityId north = f.d.create("north_arrow", "");
  f.d.set(north, "position", doc::Point{12000, 14000});
  f.d.set(doc::kDocumentEntity, "north_angle", 45.0);
  f.d.commit();
  f.build();
  const Drawing* p = f.of(plot);
  ASSERT_TRUE(p);
  // The setback line is the dashed closed stroke: x in [1000, 9000], y in [3000, 13000].
  const draw2d::Stroke* setback = nullptr;
  for (const auto& part : p->item.parts) {
    if (part.style.lineType != 0) setback = &part.strokes.at(0);
  }
  ASSERT_TRUE(setback);
  geom2d::Box2 b;
  for (Vec2 v : *setback) b.add(v);
  EXPECT_NEAR(b.min.x, 1000, 1e-6);
  EXPECT_NEAR(b.max.x, 9000, 1e-6);
  EXPECT_NEAR(b.min.y, 3000, 1e-6);
  EXPECT_NEAR(b.max.y, 13000, 1e-6);
  const Drawing* n = f.of(north);
  ASSERT_TRUE(n);
  EXPECT_GT(fillArea(n->item), 0);
  // The "N" sits beyond the circle towards north-east.
  EXPECT_GT(n->item.bounds.max.x, 12000 + 500);
  EXPECT_GT(n->item.bounds.max.y, 14000 + 500);
}

TEST(PlanDrawing, OutlinesForPreviews) {
  doc::Document d;
  d.begin("draw");
  const EntityId w = d.create("wall"), beside = d.create("wall"), door = d.create("opening"), c = d.create("circle"), t = d.create("text");
  d.set(beside, "start", doc::Point{0, 0});
  d.set(beside, "end", doc::Point{0, 5000});
  d.set(door, "wall", doc::Ref{w});
  d.set(c, "centre", doc::Point{0, 0});
  d.set(c, "radius", 10.0);
  const EntityId block = d.create("block", "B"), inside = d.create("line"), ins = d.create("insert");
  d.set(inside, "owner", doc::Ref{block});
  d.set(ins, "block", doc::Ref{block});
  d.set(ins, "position", doc::Point{500, 500});
  d.commit();
  // A circle's box is exact, though it is shown as a polygon.
  Outline o = outlineOf(d, {c});
  EXPECT_EQ(o.box.min.x, -10);
  EXPECT_EQ(o.box.max.y, 10);
  ASSERT_EQ(o.strokes.size(), 1u);
  EXPECT_GT(o.strokes[0].size(), 30u);
  // A wall alone, with its door: its end isn't cut to its neighbour.
  o = outlineOf(d, {w});
  EXPECT_NEAR(o.box.max.y, 1000, 500);  // the door's swing
  EXPECT_NEAR(o.box.max.x, 3000, 1);
  EXPECT_NEAR(o.box.min.x, 0, 1);
  EXPECT_GT(o.strokes.size(), 2u);
  // Text and what is in a block; the block's own line isn't drawn by itself.
  EXPECT_EQ(outlineOf(d, {t}).strokes.size(), 1u);
  o = outlineOf(d, {ins});
  EXPECT_NEAR(o.box.min.x, 500, 1e-9);
  // All of it; too much is boxes, or one box.
  EXPECT_GT(outlineOf(d, {}).strokes.size(), 6u);
  EXPECT_EQ(outlineOf(d, {}, 40).strokes.size(), 6u);
  EXPECT_EQ(outlineOf(d, {}, 10).strokes.size(), 1u);
  EXPECT_TRUE(outlineOf(doc::Document(), {}).box.empty());
}
