// SPDX-License-Identifier: GPL-3.0-or-later
// Closed regions for the Hatch tool: faces of the curves' arrangement, with islands.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>

#include "document/document.h"
#include "document/edit.h"
#include "draw2d/drawing.h"
#include "draw2d/fill.h"
#include "error.h"
#include "geom2d/region.h"

using namespace aiocad;
using namespace aiocad::geom2d;

namespace {

std::vector<Curve> square(double x, double y, double s, double overshoot = 0) {
  const double o = overshoot;
  return {Line{{x - o, y}, {x + s + o, y}}, Line{{x + s, y - o}, {x + s, y + s + o}},
          Line{{x + s + o, y + s}, {x - o, y + s}}, Line{{x, y + s + o}, {x, y - o}}};
}

double areaOf(const std::vector<std::vector<Vec2>>& loops) {
  double a = 0;
  for (const auto& l : loops) a += std::fabs(signedArea(l)) * (&l == &loops.front() ? 1 : -1);
  return a;
}


}  // namespace

TEST(Region, FourLinesWithOvershoot) {
  const auto r = regionAt(square(0, 0, 100, 10), {50, 50}, 0.01);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->size(), 1u);
  EXPECT_EQ(r->front().size(), 4u);  // the overshoots are dangling, and corners only
  EXPECT_NEAR(signedArea(r->front()), 100 * 100, 1e-6);
  EXPECT_FALSE(regionAt(square(0, 0, 100, 10), {150, 50}, 0.01));  // outside
  EXPECT_FALSE(regionAt(square(0, 0, 100, 10), {105, 50}, 0.01));  // in a dangling end's box
}

TEST(Region, OpenShapeHasNone) {
  auto c = square(0, 0, 100);
  c.pop_back();
  EXPECT_FALSE(regionAt(c, {50, 50}, 0.01));
}

TEST(Region, IslandsAndPicksInsideThem) {
  auto c = square(0, 0, 100);
  c.push_back(Circle{{50, 50}, 20});
  const auto r = regionAt(c, {10, 10}, 0.001);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->size(), 2u);
  EXPECT_NEAR(areaOf(*r), 100 * 100 - kPi * 400, 0.1);
  const auto in = regionAt(c, {50, 50}, 0.001);
  ASSERT_TRUE(in);
  ASSERT_EQ(in->size(), 1u);
  EXPECT_NEAR(areaOf(*in), kPi * 400, 0.1);
}

TEST(Region, OnlyTheShapesDirectlyInside) {
  // A square in a square in a square, and a circle inside the middle one.
  auto c = square(0, 0, 100);
  for (auto& x : square(10, 10, 80)) c.push_back(x);
  for (auto& x : square(20, 20, 60)) c.push_back(x);
  c.push_back(Circle{{50, 50}, 5});
  const auto r = regionAt(c, {5, 5}, 0.01);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->size(), 2u);  // the outer ring: the inner shapes are inside its island
  EXPECT_NEAR(areaOf(*r), 100 * 100 - 80 * 80, 1e-6);
}

TEST(Region, OverlapsCrossingsAndSharedEdges) {
  // Two overlapping squares: the lens in the middle.
  auto c = square(0, 0, 100);
  for (auto& x : square(50, 50, 100)) c.push_back(x);
  auto r = regionAt(c, {75, 75}, 0.01);
  ASSERT_TRUE(r);
  EXPECT_NEAR(areaOf(*r), 50 * 50, 1e-6);
  r = regionAt(c, {25, 25}, 0.01);
  ASSERT_TRUE(r);
  EXPECT_NEAR(areaOf(*r), 100 * 100 - 50 * 50, 1e-6);
  // A side drawn twice, partly overlapping, and a T into it.
  std::vector<Curve> d = square(0, 0, 100);
  d.push_back(Line{{0, 0}, {60, 0}});
  d.push_back(Line{{50, 0}, {50, 100}});
  r = regionAt(d, {75, 50}, 0.01);
  ASSERT_TRUE(r);
  EXPECT_NEAR(areaOf(*r), 50 * 100, 1e-6);
}

TEST(Region, ArcsFollowedWithinTheTolerance) {
  // A D: a line and a half circle.
  const std::vector<Curve> c{Line{{0, -50}, {0, 50}}, Arc{{0, 0}, 50, -kPi / 2, kPi / 2}};
  const auto r = regionAt(c, {20, 0}, 0.01);
  ASSERT_TRUE(r);
  EXPECT_NEAR(areaOf(*r), kPi * 2500 / 2, kPi * 2500 / 2 * 1e-3);
}

TEST(Region, GridOfLinesIsQuick) {
  std::vector<Curve> c;
  for (int i = 0; i <= 200; ++i) {
    c.push_back(Line{{0, i * 10.0}, {2000, i * 10.0}});
    c.push_back(Line{{i * 10.0, 0}, {i * 10.0, 2000}});
  }
  const auto t0 = std::chrono::steady_clock::now();
  const auto r = regionAt(c, {1005, 1005}, 0.01);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("[ benchmark ] region in a 200 x 200 grid (40k cells): %.1f ms\n", ms);
  ASSERT_TRUE(r);
  EXPECT_NEAR(areaOf(*r), 100, 1e-6);
  EXPECT_LT(ms, 5000);
}

TEST(Region, ShortStepsAreNotSmoothedAway) {
  // Found by region_fuzz: a line ending 0.01 inside a circle crosses its tessellation 0.4 um
  // from its end. Dropping both of those vertices as "straight" moved the boundary 0.4 mm and
  // left the pick outside its own region.
  std::vector<Curve> c{Line{{-80, -80}, {-50, 60}}, Line{{60, -22.6734}, {-80, 60}}, Circle{{-30, -70}, 51}};
  const Vec2 pick{-79.63, -79.79};
  const auto r = regionAt(c, pick, 0.01);
  ASSERT_TRUE(r.has_value());
  EXPECT_TRUE(insideLoop(r->front(), pick));
}

TEST(Region, TooMuchGeometryThrows) {
  std::vector<Curve> c;
  for (int i = 0; i < 20; ++i) c.push_back(Circle{{0, 0}, 1000.0 + i});
  EXPECT_THROW(regionAt(c, {0, 0}, 1e-7, {1000}), Error);
}

TEST(HatchEdits, PickAndObjects) {
  doc::Document d;
  d.begin("shapes");
  for (const auto& l : square(0, 0, 100)) {
    const auto& ln = std::get<Line>(l);
    const doc::EntityId id = d.create("line");
    d.set(id, "start", doc::Point{ln.a.x, ln.a.y});
    d.set(id, "end", doc::Point{ln.b.x, ln.b.y});
  }
  const doc::EntityId circle = d.create("circle");
  d.set(circle, "centre", doc::Point{50, 50});
  d.set(circle, "radius", 20.0);
  d.commit();
  auto filled = [&](doc::EntityId h) {
    double a = 0;
    for (const auto& p : draw2d::fillPolygons(draw2d::hatchLoops(*d.get(h), 0.001))) a += draw2d::area(p);
    return a;
  };
  // Around a point: the square less the circle, one undo step.
  const doc::EntityId h = doc::edit::hatchAt(d, {}, {10, 10}, 0.001, {"ansi31", 20, 45});
  ASSERT_NE(h, doc::kNoEntity);
  EXPECT_EQ(std::get<std::string>(d.get(h)->props.at("pattern")), "ANSI31");
  EXPECT_NEAR(filled(h), 100 * 100 - kPi * 400, 0.5);
  EXPECT_EQ(doc::edit::hatchAt(d, {}, {500, 500}, 0.001, {}), doc::kNoEntity);
  // The selected circle: exact, with its bulges.
  const doc::EntityId hc = doc::edit::hatchObjects(d, {circle}, 0.01, {});
  EXPECT_EQ(std::get<doc::Points>(d.get(hc)->props.at("vertices")).size(), 2u);
  EXPECT_NEAR(filled(hc), kPi * 400, 0.2);  // tessellated within 0.001
  EXPECT_THROW(doc::edit::hatchObjects(d, {d.list().front()}, 0.01, {}), Error);  // a line isn't closed
  d.undo();
  EXPECT_FALSE(d.get(hc));
}
