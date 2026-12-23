// SPDX-License-Identifier: GPL-3.0-or-later
// Plan engine (ADR-019): wall joins, the wall mass, and openings.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

#include "document/document.h"
#include "draw2d/dimension.h"
#include "plan/dimensions.h"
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

// ---- spaces, areas and the schedule

namespace {
const Space* spaceAt(const Plan& p, Vec2 q) {
  for (const auto& s : p.spaces) {
    if (s.enclosed && contains(s.ring, q)) return &s;
  }
  return nullptr;
}
}  // namespace

TEST(PlanAreas, TwoRoomsMeasuredByHand) {
  // 20 ft x 30 ft outside, 9-inch outer walls drawn by the outside face, a 4.5-inch wall across
  // at 12 ft (its centre line). Decision 4: carpet inside the faces; a room's built-up area takes
  // half of the shared wall and all of each outside wall; the floor's is inside the outer faces.
  const double W = 20 * kFt, H = 30 * kFt, t = 9 * kIn, ti = 4.5 * kIn, y = 12 * kFt;
  Input in;
  in.walls = loop({{0, 0}, {W, 0}, {W, H}, {0, H}}, t, Wall::Justification::Left);
  in.walls.push_back(wall(10, {t, y}, {W - t, y}, ti));
  in.rooms = {{20, "Living", {W / 2, y / 2}}, {21, "Bedroom", {W / 2, (y + H) / 2}}};
  const Plan p = build(in);
  const Space* living = spaceAt(p, {W / 2, y / 2});
  const Space* bed = spaceAt(p, {W / 2, (y + H) / 2});
  ASSERT_TRUE(living && bed);
  EXPECT_NEAR(living->carpetArea, (W - 2 * t) * (y - t - ti / 2), 1);
  EXPECT_NEAR(living->perimeter, 2 * ((W - 2 * t) + (y - t - ti / 2)), 1e-3);
  EXPECT_NEAR(living->builtUpArea, W * y, 1);  // to the outer faces and the shared wall's centre
  EXPECT_NEAR(bed->builtUpArea, W * (H - y), 1);
  EXPECT_NEAR(p.floorBuiltUpArea, W * H, 1);
  EXPECT_EQ(living->room, 20u);
  EXPECT_EQ(bed->room, 21u);

  const Schedule s = schedule(p);
  ASSERT_EQ(s.rows.size(), 2u);
  EXPECT_EQ(s.rows[0].room, 20u);
  EXPECT_NEAR(s.rows[0].carpetArea, living->carpetArea, 1e-9);
  EXPECT_NEAR(s.builtUpArea, s.floorBuiltUpArea, 1);
}

TEST(PlanAreas, BuiltUpSharesAddUpToTheFloor) {
  // Property over random grids (L, T and X junctions, mixed thicknesses).
  std::mt19937 rng(7);
  for (int trial = 0; trial < 40; ++trial) {
    std::uniform_int_distribution<int> cells(1, 4);
    std::uniform_real_distribution<double> size(2500, 5000), thick(100, 300);
    const int nx = cells(rng), ny = cells(rng);
    std::vector<double> xs{0}, ys{0};
    for (int i = 0; i < nx; ++i) xs.push_back(xs.back() + size(rng));
    for (int i = 0; i < ny; ++i) ys.push_back(ys.back() + size(rng));
    Input in;
    EntityId id = 1;
    for (int j = 0; j <= ny; ++j) {
      const double t = thick(rng);
      for (int i = 0; i < nx; ++i) in.walls.push_back(wall(id++, {xs[i], ys[j]}, {xs[i + 1], ys[j]}, t));
    }
    for (int i = 0; i <= nx; ++i) {
      const double t = thick(rng);
      if (rng() % 2) {
        in.walls.push_back(wall(id++, {xs[i], ys[0]}, {xs[i], ys[ny]}, t));
      } else {
        for (int j = 0; j < ny; ++j) in.walls.push_back(wall(id++, {xs[i], ys[j]}, {xs[i], ys[j + 1]}, t));
      }
    }
    const Plan p = build(in);
    double sum = 0;
    for (const auto& s : p.spaces) sum += s.builtUpArea;
    EXPECT_NEAR(sum, p.floorBuiltUpArea, 1e-6 * p.floorBuiltUpArea) << trial;
  }
}

TEST(PlanAreas, ColumnsComeOutOfTheCarpetArea) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  Column c;
  c.id = 30;
  c.centre = {3000, 2000};
  c.width = 300;
  c.depth = 400;
  c.rotation = 30;
  Column round = c;
  round.id = 31;
  round.centre = {1500, 2000};
  round.round = true;
  in.columns = {c, round};
  const Plan p = build(in);
  ASSERT_EQ(p.spaces.size(), 1u);
  const double r = 150;
  EXPECT_NEAR(p.spaces[0].carpetArea, 5770.0 * 3770 - 300 * 400 - geom2d::kPi * r * r, 1);
  EXPECT_NEAR(p.spaces[0].builtUpArea, 6230.0 * 4230, 1);  // columns are part of the built-up area
}

TEST(PlanAreas, ThePlotMakesAnOpenSpace) {
  Input in;
  in.walls = loop({{2000, 3000}, {8000, 3000}, {8000, 7000}, {2000, 7000}});
  in.plot = {{0, 0}, {10000, 0}, {10000, 15000}, {0, 15000}};
  in.rooms = {{20, "Hall", {5000, 5000}}, {21, "Garden", {500, 500}}, {22, "Lost", {-100, -100}},
              {23, "Second", {5100, 5100}}};
  const Plan p = build(in);
  ASSERT_EQ(p.spaces.size(), 2u);
  EXPECT_TRUE(p.spaces[0].enclosed);
  EXPECT_FALSE(p.spaces[1].enclosed);
  EXPECT_NEAR(p.spaces[1].carpetArea, 10000.0 * 15000 - 6230.0 * 4230, 1);
  EXPECT_NEAR(p.spaces[1].builtUpArea, p.spaces[1].carpetArea, 1e-9);
  ASSERT_EQ(p.rooms.size(), 4u);
  EXPECT_EQ(p.rooms[0].space, 0);
  EXPECT_EQ(p.rooms[1].space, 1);
  EXPECT_EQ(p.rooms[2].problem, "its label isn't inside a space");
  EXPECT_EQ(p.rooms[3].problem, "another room's label is in the same space");
  // The schedule: Hall and Garden; the open space adds nothing to the building's built-up area.
  const Schedule s = schedule(p);
  ASSERT_EQ(s.rows.size(), 2u);
  EXPECT_NEAR(s.floorBuiltUpArea, 6230.0 * 4230, 1);
}

TEST(PlanAreas, UnnamedSpacesAreListed) {
  Input in;
  in.walls = loop({{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}});
  in.walls.push_back(wall(10, {3000, 0}, {3000, 4000}));
  in.rooms = {{20, "Kitchen", {1000, 1000}}};
  const Schedule s = schedule(build(in));
  ASSERT_EQ(s.rows.size(), 2u);
  EXPECT_EQ(s.rows[0].room, 20u);
  EXPECT_EQ(s.rows[1].name, "Unnamed space");
}

TEST(PlanAreas, TwoHundredWallsBuildQuickly) {
  // M3 target: a 200-wall plan rebuilds in under 20 ms on the CI runner. Recorded, and checked
  // loosely here (sanitizer and debug builds are slower).
  Input in;
  EntityId id = 1;
  const int n = 10;  // 10 x 10 rooms: 11 lines each way, split at every crossing = 220 walls
  for (int j = 0; j <= n; ++j) {
    for (int i = 0; i < n; ++i) in.walls.push_back(wall(id++, {i * 3000.0, j * 3000.0}, {(i + 1) * 3000.0, j * 3000.0}));
  }
  for (int i = 0; i <= n; ++i) {
    for (int j = 0; j < n; ++j) in.walls.push_back(wall(id++, {i * 3000.0, j * 3000.0}, {i * 3000.0, (j + 1) * 3000.0}));
  }
  for (size_t k = 0; k < in.walls.size(); k += 3) {
    Opening o;
    o.id = 10000 + k;
    o.wall = in.walls[k].id;
    o.offset = 1500;
    in.openings.push_back(o);
  }
  build(in);  // warm up
  const int reps = 5;
  const auto t0 = std::chrono::steady_clock::now();
  Plan p;
  for (int r = 0; r < reps; ++r) p = build(in);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / reps;
  std::printf("[ benchmark ] plan with %zu walls, %zu openings, %zu spaces: build %.2f ms\n", in.walls.size(),
              in.openings.size(), p.spaces.size(), ms);
  EXPECT_EQ(p.spaces.size(), size_t(n * n));
  EXPECT_LT(ms, 500);
}

TEST(PlanDimensions, ChainsAndOverallsOutsideEachSide) {
  // 8 m x 5 m of 230 mm walls on centre lines, split by a 115 mm wall at x = 4000, a 900 mm
  // door in the south wall centred at 2000 and an 1800 mm window in the north one at 6000.
  Input in;
  in.walls = loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  in.walls.push_back(wall(5, {4000, 0}, {4000, 5000}, 115));
  Opening door;
  door.id = 10;
  door.wall = 1;
  door.offset = 2000;
  door.width = 900;
  Opening win;
  win.id = 11;
  win.wall = 3;  // drawn from (8000, 5000) to (0, 5000): offset 2000 is at x = 6000
  win.kind = "window";
  win.offset = 2000;
  win.width = 1800;
  in.openings = {door, win};
  const Plan p = build(in);
  draw2d::DimStyle style = planDimStyle(nullptr);
  const auto dims = autoDimensions(in, p, style);

  // The measured lengths of one side, in order, and the line they're on (its offset outside).
  auto side = [&](double rotation, double faceCoord, bool horizontal) {
    std::vector<std::pair<double, double>> out;  // (gap from the face, length)
    for (const auto& ad : dims) {
      const doc::Entity& d = ad.entity;
      if (std::get<double>(d.props.at("rotation")) != rotation) continue;
      const auto& pts = std::get<doc::Points>(d.props.at("points"));
      const double c0 = horizontal ? pts[0].y : pts[0].x;
      if (std::abs(c0 - faceCoord) > 1e-6) continue;
      const double line = horizontal ? pts[2].y : pts[2].x;
      out.emplace_back(std::abs(line - faceCoord), draw2d::dimensionValue(d));
    }
    return out;
  };
  using V = std::vector<std::pair<double, double>>;
  // (The short lengths' text is raised away from the building: the overall is a row further out.)
  // South: the corners, the door's jambs, the internal wall's faces, then the overall.
  EXPECT_EQ(side(0, -115, true), (V{{1000, 230}, {1000, 1435}, {1000, 900}, {1000, 1492.5}, {1000, 115},
                                    {1000, 3827.5}, {1000, 230}, {2025, 8230}}));
  // North: the window instead of the door.
  EXPECT_EQ(side(0, 5115, true), (V{{1000, 230}, {1000, 3827.5}, {1000, 115}, {1000, 1042.5}, {1000, 1800},
                                    {1000, 985}, {1000, 230}, {2025, 8230}}));
  // East and west: wall corners only.
  EXPECT_EQ(side(90, -115, false), (V{{1000, 230}, {1000, 4770}, {1000, 230}, {2025, 5230}}));
  EXPECT_EQ(side(90, 8115, false), (V{{1000, 230}, {1000, 4770}, {1000, 230}, {2025, 5230}}));
  EXPECT_EQ(dims.size(), 8u + 8u + 4u + 4u);

  // A paper-sized style is drawn x100; a plan-sized one as it is.
  doc::Entity document;
  document.props["dim_text_height"] = 2.5;
  EXPECT_DOUBLE_EQ(planDimStyle(&document).textHeight, 250);
  document.props["dim_text_height"] = 300.0;
  EXPECT_DOUBLE_EQ(planDimStyle(&document).textHeight, 300);
  // Nothing to dimension without walls.
  EXPECT_TRUE(autoDimensions(Input{}, build(Input{}), style).empty());
}

