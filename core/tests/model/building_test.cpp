// SPDX-License-Identifier: GPL-3.0-or-later
// Buildings (ADR-023): floors on each other, stairs and their openings, roofs over any outline,
// walking up, and floors in drawings, sheets and DXF.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>

#include "document/building.h"
#include "document/document.h"
#include "draw2d/drawing.h"
#include "plan/building.h"
#include "plan/dimensions.h"
#include "plan/drawing.h"
#include "plan/mesh.h"
#include "plan/to_drawing.h"
#include "plan/walk.h"
#include "sheet/compose.h"
#include "sheet/drawing.h"
#include "sheet/pieces.h"

using namespace aiocad;
using namespace aiocad::plan;
using doc::Entity;
using doc::EntityId;
using doc::Point;
using doc::Ref;

namespace {

struct Building {
  doc::Document d;
  Building() { d.begin("house"); }
  EntityId add(const char* type, std::vector<std::pair<const char*, doc::Value>> props, EntityId on = 0) {
    const EntityId id = d.create(type);
    d.set(id, "owner", Ref{on});
    for (auto& [k, v] : props) d.set(id, k, std::move(v));
    return id;
  }
  EntityId level(int64_t order, const char* name, double height = 3150) {
    const EntityId id = d.create("level", name);
    d.set(id, "order", order);
    d.set(id, "height", height);
    return id;
  }
  // Walls around w × h, whose drawn line is their middle.
  std::vector<EntityId> box(double w, double h, EntityId on = 0, double height = 0) {
    const std::array<Point, 4> p{Point{0, 0}, {w, 0}, {w, h}, {0, h}};
    std::vector<EntityId> out;
    for (size_t i = 0; i < 4; ++i) out.push_back(add("wall", {{"start", p[i]}, {"end", p[(i + 1) % 4]}, {"height", height}}, on));
    return out;
  }
  std::vector<FloorPtr> floors() {
    if (d.inTransaction()) d.commit();
    return Floors().build(d.snapshot());
  }
};

double areaOf(const std::vector<Region>& all) {
  double a = 0;
  for (const Region& r : all) a += area(r);
  return a;
}

// Closed and facing outwards: every edge is met once in each direction, and the volume is `volume`.
double volumeOf(const geom::Mesh& m) {
  double v = 0;
  for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
    double p[3][3];
    for (size_t k = 0; k < 3; ++k) {
      for (size_t c = 0; c < 3; ++c) p[k][c] = m.positions[3 * size_t(m.indices[i + k]) + c];
    }
    v += (p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) - p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0]) +
          p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0])) / 6;
  }
  return v;
}

double cross2(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

}  // namespace

// ---- stairs

TEST(Stairs, StraightFlight) {
  Stair s;
  s.height = 3150;
  const StairGeometry g = stairOf(s);
  EXPECT_EQ(g.rises, 18);
  EXPECT_DOUBLE_EQ(g.rise, 175);
  ASSERT_EQ(g.steps.size(), 17u);
  EXPECT_DOUBLE_EQ(g.steps.back().top, 3150 - 175);
  EXPECT_EQ(g.warning, "");
  ASSERT_EQ(g.outline.size(), 1u);
  EXPECT_NEAR(area(g.outline[0]), 17 * 250 * 900, 1);
  s.steps = 12;
  EXPECT_NE(stairOf(s).warning.find("262 mm high"), std::string::npos);
  s.steps = 0, s.going = 200;
  EXPECT_NE(stairOf(s).warning.find("200 mm deep"), std::string::npos);
}

TEST(Stairs, TurnsKeepTheirSteps) {
  for (const auto kind : {Stair::Kind::L, Stair::Kind::U}) {
    for (const bool right : {false, true}) {
      for (const int first : {0, 1, 5, 17}) {
        Stair s;
        s.kind = kind;
        s.right = right;
        s.first = first;
        s.rotation = 30;
        s.position = {1000, 2000};
        const StairGeometry g = stairOf(s);
        ASSERT_EQ(g.steps.size(), size_t(g.rises - 1));
        double sum = 0;
        int landings = 0;
        for (size_t i = 0; i < g.steps.size(); ++i) {
          EXPECT_NEAR(g.steps[i].top, g.rise * double(i + 1), 1e-9);
          EXPECT_GT(area(g.steps[i].ring), 0);
          sum += area(g.steps[i].ring);
          landings += g.steps[i].landing;
        }
        EXPECT_EQ(landings, 1);
        EXPECT_NEAR(areaOf(g.outline), sum, 10);  // no step lies over another
        ASSERT_EQ(g.outline.size(), 1u);          // and all touch
        EXPECT_NEAR(geom2d::dist(g.path[0], s.position), 0, 1e-9);
      }
    }
  }
}

TEST(Stairs, OpenTheSlabAbove) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First");
  b.box(8000, 6000, up);
  b.add("stair", {{"kind", std::string("u")}, {"position", Point{2000, 1500}}, {"rotation", 0.0}});
  const auto f = b.floors();
  ASSERT_EQ(f.size(), 2u);
  EXPECT_TRUE(f[0]->wells.empty());
  const double whole = 8230.0 * 6230.0;
  EXPECT_NEAR(areaOf(f[0]->slab), whole, 100);
  // Open over every step with less than 2 m to the slab: those higher than 3000 - 2000.
  double open = 0;
  for (const Step& s : f[0]->stairs[0].steps) open += s.top > 1000 ? area(s.ring) : 0;
  EXPECT_GT(open, 1e6);
  EXPECT_NEAR(areaOf(f[1]->slab), whole - open, 100);
  // Walls of height 0 reach it.
  EXPECT_EQ(f[0]->in.walls[0].height, 3000);
}

// ---- floors

TEST(Floors, OnlyWhatChangedIsBuiltAgain) {
  Building b;
  b.box(8000, 6000);
  const EntityId one = b.level(1, "First"), two = b.level(2, "Second");
  b.box(8000, 6000, one);
  const auto top = b.box(8000, 6000, two);
  b.d.commit();
  Floors floors;
  const auto was = floors.build(b.d.snapshot());
  b.d.begin("move");
  b.d.set(top[0], "thickness", 115.0);
  b.d.commit();
  const auto now = floors.build(b.d.snapshot());
  EXPECT_EQ(now[0], was[0]);
  EXPECT_EQ(now[1], was[1]);
  EXPECT_NE(now[2], was[2]);
  // A stair opens the floor above, and no other.
  b.d.begin("stair");
  b.add("stair", {{"position", Point{2000, 1500}}});
  b.d.commit();
  const auto then = floors.build(b.d.snapshot());
  EXPECT_NE(then[0], now[0]);
  EXPECT_NE(then[1], now[1]);
  EXPECT_EQ(then[2], now[2]);
}

TEST(Floors, InThreeDimensions) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First");
  b.box(5000, 6000, up);
  b.add("beam", {{"start", Point{0, 3000}}, {"end", Point{8000, 3000}}, {"drop", 0.0}});
  b.add("slab", {{"vertices", doc::Points{{8115, 0, 0}, {9500, 0, 0}, {9500, 2000, 0}, {8115, 2000, 0}}}}, up);
  const auto f = b.floors();
  Model3D all;
  for (const auto& x : f) append(all, model3d(*x, {}), x->storey.floor);
  EXPECT_FLOAT_EQ(all[Surface::Wall].boundsMax[2], 3150 + 3000);
  EXPECT_FLOAT_EQ(all[Surface::Beam].boundsMax[2], 3000);
  EXPECT_FLOAT_EQ(all[Surface::Beam].boundsMin[2], 2550);
  EXPECT_NEAR(volumeOf(all[Surface::Beam]), 8000.0 * 230 * 450, 1e4);
  // The upper slab covers all of the floor below, not only what has walls on it; with the balcony.
  EXPECT_NEAR(volumeOf(all[Surface::Slab]) / 150, 2 * 8230.0 * 6230.0 + 1385.0 * 2000, 1e3);
}

TEST(Floors, StepsInThreeDimensions) {
  for (const char* kind : {"straight", "l", "u"}) {
    Building b;
    b.add("stair", {{"kind", std::string(kind)}, {"rotation", 90.0}});
    const auto f = b.floors();
    const Model3D m = model3d(*f[0], {});
    const geom::Mesh& s = m[Surface::Stair];
    EXPECT_FLOAT_EQ(s.boundsMin[2], 0) << kind;
    EXPECT_NEAR(s.boundsMax[2], 3150 - 175, 0.01) << kind;
    double least = 0, most = 0;
    for (const Step& st : f[0]->stairs[0].steps) least += area(st.ring) * 150, most += area(st.ring) * st.top;
    EXPECT_GT(volumeOf(s), least) << kind;
    EXPECT_LT(volumeOf(s), most) << kind;
  }
}

// ---- roofs

namespace {

double relative(const Ring& outline, const std::vector<double>& speeds) {
  const auto faces = skeletonFaces(outline, speeds);
  if (faces.empty()) return 1;
  double sum = 0;
  for (const Ring& r : faces) sum += area(r);
  // Together they are the outline, and no two overlap.
  return std::fabs(sum - area(outline)) / area(outline) + std::fabs(areaOf(difference(faces, {})) - area(outline)) / area(outline);
}

}  // namespace

TEST(Roofs, KnownShapes) {
  const Ring rect{{0, 0}, {10000, 0}, {10000, 6000}, {0, 6000}};
  const auto hip = skeletonFaces(rect, {1, 1, 1, 1});
  ASSERT_EQ(hip.size(), 4u);
  EXPECT_NEAR(area(hip[1]), 9e6, 100);   // the triangles at the ends
  EXPECT_NEAR(area(hip[0]), 21e6, 100);  // and the trapezia
  const auto gable = skeletonFaces(rect, {1, 0, 1, 0});
  ASSERT_EQ(gable.size(), 4u);
  EXPECT_NEAR(area(gable[0]), 30e6, 100);
  EXPECT_LT(area(gable[1]), 1);
  EXPECT_TRUE(skeletonFaces(rect, {0, 0, 0, 0}).empty());  // it would rise for ever
}

TEST(Roofs, RandomOutlinesClose) {
  std::mt19937 rng(4);
  const auto random = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
  int bad = 0;
  for (int q = 0; q < 1500; ++q) {
    Ring r;
    if (q % 2) {  // stars
      const int k = 3 + int(rng() % 12);
      for (int i = 0; i < k; ++i) r.push_back(geom2d::polar(geom2d::kTwoPi * (i + random(0, 0.8)) / k, random(3000, 10000)));
      if (area(r) < 1e6) continue;
    } else {  // wings of different depths
      const int k = 1 + int(rng() % 5);
      std::vector<double> x{0, 40000};
      while (x.size() < size_t(k) + 2) {
        const double v = 1000.0 * (1 + rng() % 39);
        if (std::find(x.begin(), x.end(), v) == x.end()) x.push_back(v);
      }
      std::sort(x.begin(), x.end());
      r = {{0, 0}, {40000, 0}};
      double last = -1;
      for (size_t i = x.size() - 1; i > 0; --i) {
        const double h = 1000.0 * (4 + rng() % 27);
        if (h == last) r.pop_back();
        else r.push_back({x[i], h});
        r.push_back({x[i - 1], h});
        last = h;
      }
      if (geom2d::dist(r.back(), r.front()) < 1) r.pop_back();
    }
    if (relative(r, std::vector<double>(r.size(), 1)) > 1e-4) ++bad;
  }
  EXPECT_EQ(bad, 0);
}

TEST(Roofs, RandomGablesClose) {
  const std::vector<Ring> shapes{{{0, 0}, {10, 0}, {10, 6}, {0, 6}},
                                 {{0, 0}, {12, 0}, {12, 5}, {5, 5}, {5, 11}, {0, 11}},
                                 {{0, 0}, {15, 0}, {15, 9}, {11, 9}, {11, 4}, {4, 4}, {4, 9}, {0, 9}},
                                 {{0, 0}, {12, 0}, {12, 4}, {8, 4}, {8, 9}, {4, 9}, {4, 4}, {0, 4}},
                                 {{0, 0}, {9, 0}, {9, 3}, {14, 3}, {14, 8}, {3, 8}, {3, 12}, {0, 12}}};
  std::mt19937 rng(9);
  const auto random = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
  int bad = 0;
  for (int q = 0; q < 2000; ++q) {
    Ring r = shapes[rng() % shapes.size()];
    const double sx = rng() % 2 ? 1000 : random(500, 2000), sy = rng() % 2 ? 1000 : random(500, 2000);
    const geom2d::Affine turn = geom2d::Affine::rotate(rng() % 2 ? 0 : random(0, 6));
    for (Vec2& p : r) p = turn.apply({p.x * sx, p.y * sy});
    const size_t n = r.size();
    std::vector<double> speed(n, 1);
    const auto convex = [&](size_t i) { return cross2(r[i] - r[(i + n - 1) % n], r[(i + 1) % n] - r[i]) > 0; };
    for (size_t i = 0; i < n; ++i) {
      if (convex(i) && convex((i + 1) % n) && speed[(i + n - 1) % n] == 1 && speed[(i + 1) % n] == 1 && random(0, 1) < 0.6) speed[i] = 0;
    }
    if (relative(r, speed) > 1e-4) ++bad;
  }
  EXPECT_EQ(bad, 0);
}

TEST(Roofs, OnAHouse) {
  Building b;
  b.box(10000, 6000);
  const EntityId id = b.add("roof", {{"kind", std::string("gable")}, {"pitch", 45.0}, {"overhang", 500.0}});
  auto f = b.floors();
  ASSERT_EQ(f[0]->roofs.size(), 1u);
  RoofGeometry g = f[0]->roofs[0];
  EXPECT_EQ(g.problem, "");
  ASSERT_EQ(g.faces.size(), 2u);
  EXPECT_NEAR(g.base, 3000, 1e-9);
  // Its underside is on the walls at their outer face, and rises to the ridge at 45°.
  for (const RoofFace& face : g.faces) {
    EXPECT_NEAR(face.under.at({5000, face.ring[0].y > 0 && face.under.slope.y < 0 ? 6115.0 : -115.0}), 3000, 0.01);
    EXPECT_NEAR(face.under.at({5000, 3000}), 3000 + 3115, 0.01);
  }
  ASSERT_EQ(g.eaves.size(), 1u);
  EXPECT_NEAR(area(g.eaves[0]), (10230.0 + 1000) * (6230 + 1000), 100);
  // The walls go up to it: a gable of 230 mm at each end, and what fills up over the others.
  const Model3D with = model3d(*f[0], {});
  EXPECT_NEAR(with[Surface::Wall].boundsMax[2], 3000 + 3115, 1);
  EXPECT_NEAR(with[Surface::Roof].boundsMax[2], g.top, 1);
  const auto kind = [&](const char* k) {
    b.d.begin("kind");
    b.d.set(id, "kind", std::string(k));
    b.d.commit();
    return b.floors()[0]->roofs[0];
  };
  EXPECT_EQ(kind("hip").faces.size(), 4u);
  g = kind("flat");
  ASSERT_EQ(g.faces.size(), 1u);
  EXPECT_NEAR(g.top, 3150, 1e-9);
  g = kind("shed");
  ASSERT_EQ(g.faces.size(), 1u);
  EXPECT_NEAR(g.faces[0].under.at({5000, -115}), 3000, 0.01);  // it falls towards -y
  EXPECT_NEAR(g.faces[0].under.at({5000, 6115}), 3000 + 6230, 0.01);
}

TEST(Roofs, ChosenEdgesAreGables) {
  Building b;
  // Clockwise, and with a corner that isn't one.
  b.add("roof", {{"kind", std::string("gable")},
                 {"vertices", doc::Points{{0, 0, 0}, {0, 3000, 0}, {0, 6000, 0}, {10000, 6000, 0}, {10000, 0, 0}}},
                 {"gables", doc::Numbers{1}}});
  const RoofGeometry g = b.floors()[0]->roofs[0];
  EXPECT_EQ(g.problem, "");
  EXPECT_EQ(g.faces.size(), 3u);  // one gable, at x = 0
  double left = 1e9;
  for (const auto& [p, q] : g.folds) left = std::min({left, p.x, q.x});
  EXPECT_NEAR(left, -600, 0.01);  // the ridge runs out to that end
}

TEST(Roofs, WithoutWallsOrThatDontClose) {
  Building b;
  b.add("roof", {});
  EXPECT_NE(b.floors()[0]->roofs[0].problem, "");
  Building c;
  c.box(10000, 6000);
  c.add("roof", {{"kind", std::string("gable")}, {"gables", doc::Numbers{0, 1, 2, 3}}});
  const RoofGeometry g = c.floors()[0]->roofs[0];
  EXPECT_NE(g.problem, "");
  ASSERT_EQ(g.faces.size(), 1u);  // shown flat
}

// ---- walking

TEST(WalkOnFloors, UpTheStairsAndBack) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First");
  b.box(8000, 6000, up);
  b.add("stair", {{"position", Point{1500, 3000}}, {"rotation", 0.0}});
  const Walkway way = walkwayOf(b.floors());
  Walker w{{1000, 3000}, 0};
  double most = 0;
  for (int i = 0; i < 60; ++i) {
    const Walker n = walkStep(way, w, {100, 0});
    EXPECT_GE(n.feet, w.feet - 1e-6);
    EXPECT_LE(n.feet - w.feet, 250);  // no jumps
    w = n;
    most = std::max(most, w.feet);
  }
  EXPECT_NEAR(w.feet, 3150, 1e-6);
  EXPECT_NEAR(most, 3150, 1e-6);
  EXPECT_GT(w.at.x, 5750);
  // Back down the same way.
  for (int i = 0; i < 60; ++i) w = walkStep(way, w, {-100, 0});
  EXPECT_NEAR(w.feet, 0, 1e-6);
  // The edge of the opening holds one back upstairs.
  Walker edge{{4000, 4500}, 3150};
  for (int i = 0; i < 30; ++i) edge = walkStep(way, edge, {0, -100});
  EXPECT_NEAR(edge.feet, 3150, 1e-6);
  EXPECT_GT(edge.at.y, 3449);
  // And upstairs, walls hold one back as below.
  Walker wall{{7000, 5000}, 3150};
  for (int i = 0; i < 30; ++i) wall = walkStep(way, wall, {100, 0});
  EXPECT_LT(wall.at.x, 7700);
}

TEST(WalkOnFloors, NotUnderTheStairsNorOffTheRoof) {
  Building b;
  b.add("stair", {{"position", Point{0, 0}}});
  const Walkway way = walkwayOf(b.floors());
  Walker w{{2000, 2000}, 0};
  for (int i = 0; i < 40; ++i) w = walkStep(way, w, {0, -100});
  EXPECT_GT(w.at.y, 400);  // beside the high steps
  EXPECT_EQ(w.feet, 0);
}

// ---- drawings

TEST(FloorDrawings, EachFloorHasItsOwn) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First");
  const auto walls = b.box(8000, 6000, up);
  const EntityId stair = b.add("stair", {{"position", Point{2000, 3000}}});
  b.add("beam", {}, up);
  b.add("roof", {}, up);
  b.add("slab", {{"opening", true}}, up);
  b.d.commit();
  draw2d::Scene scene;
  for (const Entity& e : b.d.snapshot()) scene.put(e);
  std::map<EntityId, std::set<EntityId>> on;
  for (EntityId floor : {EntityId(0), up}) {
    const Input in = inputFrom(b.d, floor);
    for (const auto& x : draw(scene, in, build(in), {})) {
      EXPECT_FALSE(x.item.parts.empty()) << x.id;
      EXPECT_TRUE(on[floor].insert(x.id).second) << "twice: " << x.id;
    }
  }
  EXPECT_TRUE(on[0].count(stair));
  EXPECT_FALSE(on[up].count(stair));  // seen from above, it is in the floor's notes
  EXPECT_TRUE(on[up].count(up));
  EXPECT_EQ(on[0].size(), 4 + 1 + 1u);
  EXPECT_EQ(on[up].size(), 4 + 3 + 1u);
  EXPECT_FALSE(autoDimensions(b.d, up).empty());
}

TEST(FloorDrawings, OtherFloorsBecomeBlocks) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First"), down = b.level(-1, "Cellar");
  b.box(8000, 6000, up);
  const EntityId note = b.add("text", {{"text", std::string("Bedroom")}, {"position", Point{4000, 3000}}}, up);
  const EntityId line = b.add("line", {}, up), dim = b.add("dimension", {}, up);
  b.d.set(dim, "anchors", doc::Anchors{{line, "start"}, {line, "end"}});
  b.d.commit();
  const EntityId sheet = sheet::addSheet(b.d, {.content = "model", .floors = {0, up, down}}, std::nullopt);
  ASSERT_EQ(b.d.listIn("view", sheet).size(), 2u);  // the cellar is empty
  EXPECT_EQ(b.d.get(b.d.listIn("view", sheet)[1])->name, "First");
  const auto x = asDrawing(b.d);
  EXPECT_FALSE(hasPlanObjects(x.document->snapshot()));
  EXPECT_TRUE(x.document->list("level").empty());
  const auto block = std::get<Ref>(x.document->get(note)->props.at("owner")).id;
  EXPECT_EQ(x.document->get(block)->name, "First");
  EXPECT_TRUE(std::get<doc::Anchors>(x.document->get(dim)->props.at("anchors")).empty());
  EXPECT_GT(x.document->listIn("line", block).size(), 8u);
  ASSERT_EQ(x.floors.size(), 1u);
  const double off = x.floors.at(up).x;
  EXPECT_GT(off, 12000);
  // Its view still shows it.
  const auto target = [&](const doc::Document& d) { return std::get<Point>(d.get(b.d.listIn("view", sheet)[1])->props.at("target")).x; };
  EXPECT_NEAR(target(*x.document) - target(b.d), off, 1e-6);
  // One floor alone.
  const auto one = asDrawing(b.d.snapshot(), b.d.nextId(), up);
  EXPECT_TRUE(one.document->list("sheet").empty());
  EXPECT_TRUE(one.document->list("block").empty() || !one.document->get(note)->props.empty());
  EXPECT_EQ(std::get<Ref>(one.document->get(note)->props.at("owner")).id, 0u);
  EXPECT_EQ(std::get<doc::Anchors>(one.document->get(dim)->props.at("anchors")).size(), 2u);
}

TEST(FloorDrawings, ARoomTableListsAllFloors) {
  Building b;
  b.box(8000, 6000);
  const EntityId up = b.level(1, "First");
  b.box(4000, 4000, up);
  const EntityId sheet = b.d.create("sheet");
  const EntityId t = b.d.create("table");
  b.d.set(t, "owner", Ref{sheet});
  b.d.set(t, "source", std::string("rooms"));
  b.d.set(t, "columns", doc::Numbers{40, 30, 30});
  b.d.set(t, "rows", doc::Numbers{8, 6});
  b.d.set(t, "cells", doc::Strings(6));
  b.d.commit();
  draw2d::Scene scene;
  for (const Entity& e : b.d.snapshot()) scene.put(e);
  const auto filled = sheet::filledIn(scene, *b.d.get(t));
  ASSERT_TRUE(filled);
  const auto& cells = std::get<doc::Strings>(filled->props.at("cells"));
  ASSERT_EQ(cells.size(), 18u);  // heading, two floors with a room each, total
  EXPECT_EQ(cells[3], "Ground floor");
  EXPECT_EQ(cells[9], "First");
  EXPECT_EQ(cells[15], "Total");
}
