// SPDX-License-Identifier: GPL-3.0-or-later
// Plan engine (ADR-019): wall joins, the wall mass, and openings.
#include <gtest/gtest.h>

#include <cmath>
#include <random>

#include "document/document.h"
#include "plan/plan.h"

using namespace aiocad;
using namespace aiocad::plan;

namespace {

constexpr double kIn = 25.4;
constexpr double kFt = 304.8;

Wall wall(EntityId id, Vec2 a, Vec2 b, double t = 230, Wall::Justification j = Wall::Justification::Centre) {
  Wall w;
  w.id = id;
  w.start = a;
  w.end = b;
  w.thickness = t;
  w.justification = j;
  return w;
}

// A closed chain of walls through the points, anticlockwise.
std::vector<Wall> loop(std::vector<Vec2> pts, double t = 230, Wall::Justification j = Wall::Justification::Centre,
                       EntityId first = 1) {
  std::vector<Wall> out;
  for (size_t i = 0; i < pts.size(); ++i) out.push_back(wall(first + i, pts[i], pts[(i + 1) % pts.size()], t, j));
  return out;
}

double holesArea(const Plan& p) {
  double a = 0;
  for (const auto& r : p.mass) {
    for (const auto& h : r.holes) a += std::abs(area(h));
  }
  return a;
}
size_t holeCount(const Plan& p) {
  size_t n = 0;
  for (const auto& r : p.mass) n += r.holes.size();
  return n;
}
double outerArea(const std::vector<Region>& rs) {
  double a = 0;
  for (const auto& r : rs) a += std::abs(area(r.outer));
  return a;
}
double massArea(const std::vector<Region>& rs) {
  double a = 0;
  for (const auto& r : rs) a += area(r);
  return a;
}

}  // namespace

TEST(Plan, ARectangleOfWallsEnclosesOneSpace) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  const Plan p = build(in);
  ASSERT_EQ(p.mass.size(), 1u);
  ASSERT_EQ(p.mass[0].holes.size(), 1u);
  EXPECT_NEAR(std::abs(area(p.mass[0].holes[0])), (6000 - 230) * (4000 - 230), 1);
  EXPECT_NEAR(std::abs(area(p.mass[0].outer)), (6000 + 230) * (4000 + 230), 1);
  EXPECT_EQ(p.mass[0].outer.size(), 4u);  // clean mitres: no notches or slivers at the corners
  EXPECT_EQ(p.mass[0].holes[0].size(), 4u);
}

TEST(Plan, FaceJustifiedWallsKeepTheDrawnLineOnTheirFace) {
  // Acceptance test 1: a 20 ft x 30 ft plot drawn by the outside face, 9-inch walls inside it.
  Input in;
  in.walls = loop({{0, 0}, {20 * kFt, 0}, {20 * kFt, 30 * kFt}, {0, 30 * kFt}}, 9 * kIn, Wall::Justification::Left);
  const Plan p = build(in);
  ASSERT_EQ(holeCount(p), 1u);
  EXPECT_NEAR(outerArea(p.mass), 20 * kFt * 30 * kFt, 1);
  EXPECT_NEAR(holesArea(p), (20 * kFt - 18 * kIn) * (30 * kFt - 18 * kIn), 1);
}

TEST(Plan, CornersAtAnyAngleAreMitred) {
  // Two walls at 60 degrees: the outline is a pentagon-free quadrilateral pair with no notch, and
  // its outer corner is where the outer faces meet.
  for (double deg : {30.0, 60.0, 90.0, 120.0, 150.0}) {
    const double r = deg * geom2d::kPi / 180;
    Input in;
    in.walls = {wall(1, {0, 0}, {3000, 0}), wall(2, {0, 0}, {3000 * std::cos(r), 3000 * std::sin(r)})};
    const Plan p = build(in);
    ASSERT_EQ(p.mass.size(), 1u) << deg;
    EXPECT_TRUE(p.mass[0].holes.empty()) << deg;
    // The outer faces: y = -115 for wall 1, and wall 2's right face.
    const double t = 115 / std::tan(r / 2);  // the outer mitre point is at x = -t... on wall 1's right face
    bool found = false;
    for (Vec2 v : p.mass[0].outer) found = found || geom2d::dist(v, {-t, -115}) < 0.01;
    EXPECT_TRUE(found) << deg;
    // No overlap between the two walls' own outlines: their areas add up to the mass.
    EXPECT_NEAR(std::abs(area(p.walls[0].outline)) + std::abs(area(p.walls[1].outline)), massArea(p.mass), 1) << deg;
  }
}

TEST(Plan, AnInternalWallMakesATAndTwoSpaces) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  in.walls.push_back(wall(10, {2500, 0}, {2500, 4000}, 115));  // ends on both long walls' centre lines
  const Plan p = build(in);
  ASSERT_EQ(holeCount(p), 2u);
  EXPECT_NEAR(holesArea(p), (6000 - 230) * (4000 - 230) - 115 * (4000 - 230), 1);
  // Drawn to the inside face instead, it joins just the same.
  in.walls.back() = wall(10, {2500, 115}, {2500, 4000 - 115}, 115);
  const Plan q = build(in);
  ASSERT_EQ(holeCount(q), 2u);
  EXPECT_NEAR(holesArea(q), holesArea(p), 1);
}

TEST(Plan, CrossingsLeaveNoGapAtTheJunction) {
  // Four walls meeting at one point (an X), inside a square.
  Input in;
  in.walls = loop({{-3000, -3000}, {3000, -3000}, {3000, 3000}, {-3000, 3000}});
  EntityId id = 10;
  for (Vec2 d : {Vec2{1, 0}, Vec2{0, 1}, Vec2{-1, 0}, Vec2{0, -1}}) in.walls.push_back(wall(id++, {0, 0}, d * 3000, 115));
  const Plan p = build(in);
  ASSERT_EQ(holeCount(p), 4u);  // four rooms, and no sliver hole in the middle
  for (const auto& r : p.mass) {
    for (const auto& h : r.holes) EXPECT_NEAR(std::abs(area(h)), (3000 - 115 - 57.5) * (3000 - 115 - 57.5), 1);
  }
}

TEST(Plan, MixedThicknesses) {
  // 9-inch outer walls, a 4.5-inch internal wall: areas as measured by hand.
  const double W = 20 * kFt, H = 30 * kFt, t = 9 * kIn, ti = 4.5 * kIn;
  Input in;
  in.walls = loop({{0, 0}, {W, 0}, {W, H}, {0, H}}, t, Wall::Justification::Left);
  in.walls.push_back(wall(10, {t, 12 * kFt}, {W - t, 12 * kFt}, ti));
  const Plan p = build(in);
  ASSERT_EQ(holeCount(p), 2u);
  double small = 1e300, big = 0;
  for (const auto& r : p.mass) {
    for (const auto& h : r.holes) {
      small = std::min(small, std::abs(area(h)));
      big = std::max(big, std::abs(area(h)));
    }
  }
  EXPECT_NEAR(small, (W - 2 * t) * (12 * kFt - t - ti / 2), 1);
  EXPECT_NEAR(big, (W - 2 * t) * (H - 12 * kFt - t - ti / 2), 1);
}

TEST(Plan, OpeningsAreCutWhenTheyFit) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  Opening door;
  door.id = 20;
  door.wall = 1;
  door.offset = 1500;
  door.width = 900;
  Opening win = door;
  win.id = 21;
  win.kind = "window";
  win.offset = 4000;
  win.width = 1200;
  Opening tooWide = door;
  tooWide.id = 22;
  tooWide.wall = 2;
  tooWide.offset = 2000;
  tooWide.width = 3900;  // longer than the wall's clear stretch (4000 - 230)
  Opening overlapping = door;
  overlapping.id = 23;
  overlapping.offset = 1900;  // overlaps the door
  Opening orphan = door;
  orphan.id = 24;
  orphan.wall = 99;
  in.openings = {door, win, tooWide, overlapping, orphan};
  const Plan p = build(in);
  ASSERT_EQ(p.openings.size(), 5u);
  EXPECT_TRUE(p.openings[0].fits);
  EXPECT_TRUE(p.openings[1].fits);
  EXPECT_FALSE(p.openings[2].fits);
  EXPECT_EQ(p.openings[2].problem, "it doesn't fit in its wall");
  EXPECT_FALSE(p.openings[3].fits);
  EXPECT_EQ(p.openings[3].problem, "it overlaps another opening");
  EXPECT_FALSE(p.openings[4].fits);
  EXPECT_EQ(p.openings[4].problem, "its wall is missing");
  // The plan view loses exactly the cut parts of the wall.
  EXPECT_NEAR(massArea(p.mass) - massArea(p.drawn), (900 + 1200) * 230, 1);
  // The mass (for rooms and areas) keeps the wall whole.
  EXPECT_EQ(holeCount(p), 1u);
}

TEST(Plan, OpeningsCantSitWhereAWallJoins) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  in.walls.push_back(wall(10, {2500, 0}, {2500, 4000}, 115));
  Opening o;
  o.id = 20;
  o.wall = 1;
  o.offset = 2600;
  o.width = 900;
  in.openings = {o};
  EXPECT_EQ(build(in).openings[0].problem, "it overlaps a wall that joins here");
  in.openings[0].offset = 3500;
  EXPECT_TRUE(build(in).openings[0].fits);
}

TEST(Plan, RandomGridsOfRoomsAreClosedAndConserveArea) {
  // Property: a grid of rooms with random spacing and thicknesses has one space per cell, each
  // containing its cell's centre, and the spaces plus the walls fill the building exactly.
  std::mt19937 rng(20261222);
  for (int trial = 0; trial < 40; ++trial) {
    std::uniform_int_distribution<int> cells(1, 4);
    std::uniform_real_distribution<double> size(2500, 5000);
    std::uniform_real_distribution<double> thick(100, 300);
    const int nx = cells(rng), ny = cells(rng);
    std::vector<double> xs{0}, ys{0};
    for (int i = 0; i < nx; ++i) xs.push_back(xs.back() + size(rng));
    for (int i = 0; i < ny; ++i) ys.push_back(ys.back() + size(rng));
    Input in;
    EntityId id = 1;
    // Each grid line is split at every crossing, so junctions are nodes (L, T and X) or Ts.
    for (int j = 0; j <= ny; ++j) {
      const double t = thick(rng);
      for (int i = 0; i < nx; ++i) in.walls.push_back(wall(id++, {xs[i], ys[j]}, {xs[i + 1], ys[j]}, t));
    }
    for (int i = 0; i <= nx; ++i) {
      const double t = thick(rng);
      const bool through = rng() % 2;  // a whole line drawn as one wall: Ts on the walls it crosses
      if (through) {
        in.walls.push_back(wall(id++, {xs[i], ys[0]}, {xs[i], ys[ny]}, t));
      } else {
        for (int j = 0; j < ny; ++j) in.walls.push_back(wall(id++, {xs[i], ys[j]}, {xs[i], ys[j + 1]}, t));
      }
    }
    const Plan p = build(in);
    ASSERT_EQ(p.mass.size(), 1u) << trial;
    EXPECT_EQ(holeCount(p), size_t(nx * ny)) << trial;
    for (int i = 0; i < nx; ++i) {
      for (int j = 0; j < ny; ++j) {
        const Vec2 c{(xs[i] + xs[i + 1]) / 2, (ys[j] + ys[j + 1]) / 2};
        int inside = 0;
        for (const auto& h : p.mass[0].holes) inside += contains(h, c);
        EXPECT_EQ(inside, 1) << trial << " cell " << i << "," << j;
      }
    }
    EXPECT_NEAR(massArea(p.mass) + holesArea(p), outerArea(p.mass), 1e-3 * outerArea(p.mass)) << trial;
  }
}

TEST(Plan, InputFromTheDocument) {
  doc::Document d;
  d.begin("plan");
  const EntityId w = d.create("wall", "");
  d.set(w, "start", doc::Point{0, 0});
  d.set(w, "end", doc::Point{5000, 0});
  d.set(w, "justification", std::string("right"));
  const EntityId o = d.create("opening", "");
  d.set(o, "wall", doc::Ref{w});
  d.set(o, "hinge", std::string("end"));
  d.set(o, "side", std::string("right"));
  d.set(d.create("room", "Hall"), "label", doc::Point{1, 2});
  d.create("column", "");
  d.commit();
  const Input in = inputFrom(d);
  ASSERT_EQ(in.walls.size(), 1u);
  EXPECT_EQ(in.walls[0].justification, Wall::Justification::Right);
  ASSERT_EQ(in.openings.size(), 1u);
  EXPECT_EQ(in.openings[0].wall, w);
  EXPECT_TRUE(in.openings[0].hingeAtEnd);
  EXPECT_FALSE(in.openings[0].openLeft);
  ASSERT_EQ(in.rooms.size(), 1u);
  EXPECT_EQ(in.rooms[0].name, "Hall");
  EXPECT_EQ(in.columns.size(), 1u);
  const Plan p = build(in);
  EXPECT_TRUE(p.openings[0].fits);
  EXPECT_NEAR(p.walls[0].right, -230, 1e-12);  // the body lies to the right of the drawn line
}
