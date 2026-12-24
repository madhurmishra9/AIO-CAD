// SPDX-License-Identifier: GPL-3.0-or-later
// Areas of sketches, and where sketches are in space.
#include <gtest/gtest.h>

#include <algorithm>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include "document/document.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
constexpr double kPi = geom2d::kPi;
double areaOf(const TopoDS_Face& f) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(f, g);
  return g.Mass();
}
std::vector<double> sizes(const Areas& a) {
  std::vector<double> out;
  for (const auto& x : a.areas) out.push_back(areaOf(x.face));
  std::sort(out.begin(), out.end());
  return out;
}
double chosenArea(const Areas& a, const doc::Shapes& refs = {}) {
  double sum = 0;
  for (const auto& f : profileOf(a, pickAreas(a, refs)).faces) sum += areaOf(f);
  return sum;
}
}  // namespace

TEST(SketchAreas, HolesAreLeftOut) {
  auto c = rect(0, 0, 100, 50);
  c.push_back(circle("5", 50, 25, 10));
  c.push_back(circle("6", 50, 25, 5));
  const Areas a = areasOf(c, level(0));
  ASSERT_EQ(a.areas.size(), 3u);
  EXPECT_NEAR(sizes(a)[0], 25 * kPi, 1e-6);
  EXPECT_NEAR(sizes(a)[2], 5000 - 100 * kPi, 1e-6);
  EXPECT_TRUE(a.openEnds.empty());
  // Even-odd: the plate and the disc inside the ring-shaped hole.
  EXPECT_NEAR(chosenArea(a), 5000 - 100 * kPi + 25 * kPi, 1e-6);
  std::vector<std::string> names;
  for (const auto& x : a.areas) names.push_back(x.name);
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{"1+ 2+ 3+ 4+ 5-", "5+ 6-", "6+"}));
}

TEST(SketchAreas, CurvesMayCrossTouchAndOverhang) {
  const Areas two = areasOf({circle("1", 0, 0, 10), circle("2", 12, 0, 10)}, level(0));
  ASSERT_EQ(two.areas.size(), 3u);
  EXPECT_NEAR(sizes(two)[0], 2 * 100 * std::acos(0.6) - 12 * 8, 1e-5);
  const Areas grid = areasOf({line("1", -10, 0, 110, 0), line("2", 100, -10, 100, 60), line("3", 110, 50, -10, 50),
                              line("4", 0, 60, 0, -10)}, level(0));
  ASSERT_EQ(grid.areas.size(), 1u);
  EXPECT_NEAR(chosenArea(grid), 5000, 1e-6);
  EXPECT_EQ(grid.areas[0].name, "1+ 2+ 3+ 4+");
  EXPECT_EQ(grid.openEnds.size(), 8u);
  // Drawn over each other.
  auto c = rect(0, 0, 100, 50);
  c.push_back(line("5", 20, 0, 120, 0));
  EXPECT_NEAR(chosenArea(areasOf(c, level(0))), 5000, 1e-6);
}

TEST(SketchAreas, OpenEndsAreShown) {
  auto c = rect(0, 0, 100, 50);
  c.pop_back();
  const Areas a = areasOf(c, level(3));
  EXPECT_TRUE(a.areas.empty());
  ASSERT_EQ(a.openEnds.size(), 2u);
  for (const Vec2 p : a.openEnds) EXPECT_NEAR(p.x, 0, 1e-9);
  EXPECT_TRUE(areasOf({}, level(0)).areas.empty());
  // Points a solver left a millionth apart still meet.
  auto almost = rect(0, 0, 100, 50);
  almost[1] = line("2", 100, 1e-6, 100, 50);
  EXPECT_NEAR(chosenArea(areasOf(almost, level(0))), 5000, 1e-3);
}

TEST(SketchAreas, EveryCurveType) {
  const geom2d::Spline s{3, {{0, 0}, {30, 40}, {60, 40}, {100, 0}}, {}, {0, 0, 0, 0, 1, 1, 1, 1}};
  const Areas a = areasOf({{"1", s}, line("2", 0, 0, 100, 0)}, level(0));
  ASSERT_EQ(a.areas.size(), 1u);
  // Green's theorem on a fine polyline.
  double want = 0;
  const auto pts = geom2d::tessellate(geom2d::Curve(s), 1e-5);
  for (size_t i = 0; i + 1 < pts.size(); ++i) want += geom2d::cross(pts[i + 1], pts[i]) / 2;
  EXPECT_NEAR(areaOf(a.areas[0].face), want, 1e-2);
  EXPECT_EQ(a.areas[0].name, "1- 2+");
  EXPECT_NEAR(chosenArea(areasOf({{"1", geom2d::Ellipse{{5, 5}, {0, 20}, 0.5, 0, geom2d::kTwoPi}}}, level(0))), 200 * kPi, 1e-5);
  EXPECT_NEAR(chosenArea(areasOf({{"1", geom2d::Ellipse{{5, 5}, {20, 0}, 0.5, 0, kPi}}, line("2", -15, 5, 25, 5)}, level(0))),
              100 * kPi, 1e-5);
  EXPECT_NEAR(chosenArea(areasOf({{"1", geom2d::Arc{{0, 0}, 10, 0, kPi}}, line("2", -10, 0, 10, 0)}, level(0))), 50 * kPi, 1e-6);
}

TEST(SketchAreas, ReferencesSurviveEdits) {
  const auto drawn = [](double w, double x) {
    auto c = rect(0, 0, w, 50);
    c.push_back(line("5", x, 0, x, 50));  // two halves
    return areasOf(c, level(0));
  };
  const Areas a = drawn(100, 40);
  ASSERT_EQ(a.areas.size(), 2u);
  const size_t left = areaOf(a.areas[0].face) < areaOf(a.areas[1].face) ? 0 : 1;
  const doc::ShapeRef ref = referTo(a, left, 77);
  EXPECT_EQ(ref.kind, "area");
  EXPECT_EQ(ref.of, 77);
  EXPECT_NEAR(chosenArea(a, {ref}), 2000, 1e-6);
  EXPECT_NEAR(chosenArea(drawn(100, 80), {ref}), 4000, 1e-6);  // now the larger one
  EXPECT_THROW(pickAreas(areasOf(rect(0, 0, 100, 50), level(0)), {ref}), Error);
  // Both together are one outline.
  const Profile both = profileOf(a, {0, 1});
  ASSERT_EQ(both.faces.size(), 1u);
  EXPECT_NEAR(areaOf(both.faces[0]), 5000, 1e-6);
  for (const auto& e : both.edges) EXPECT_NE(e.curve, "5");
}

TEST(SketchAreas, TwoAreasWithOneName) {
  // A wave across a line: two bumps above it, one below.
  const geom2d::Spline wave{2, {{-40, -10}, {-20, 40}, {0, -40}, {20, 50}, {40, -10}}, {}, {0, 0, 0, 1, 2, 3, 3, 3}};
  const Areas a = areasOf({{"1", wave}, line("2", -50, 0, 50, 0)}, level(0));
  ASSERT_EQ(a.areas.size(), 3u);
  size_t alike = 0;
  for (size_t i = 0; i < a.areas.size(); ++i) {
    const auto r = referTo(a, i, 1);
    EXPECT_EQ(pickAreas(a, {r}), std::vector<size_t>{i});
    alike += !r.hint.empty();
  }
  EXPECT_EQ(alike, 2u);
}

TEST(SketchAreas, PolylinesAndConstruction) {
  doc::Document d;
  d.begin("draw");
  const auto s = d.create("sketch");
  const auto pl = d.create("polyline");
  d.set(pl, "owner", doc::Ref{s});
  d.set(pl, "vertices", doc::Points{{0, 0, 0}, {40, 0, 1}, {40, 20, 0}, {0, 20, 0}});  // a half circle at the end
  d.set(pl, "closed", true);
  const auto aid = d.create("circle");
  d.set(aid, "owner", doc::Ref{s});
  d.set(aid, "construction", true);
  d.commit();
  const auto curves = curvesOf({*d.get(pl), *d.get(aid)});
  ASSERT_EQ(curves.size(), 4u);
  EXPECT_EQ(curves[1].name, std::to_string(pl) + ":s1");
  const Areas a = areasOf(curves, level(0));
  ASSERT_EQ(a.areas.size(), 1u);
  EXPECT_NEAR(areaOf(a.areas[0].face), 800 + 50 * kPi, 1e-6);
  EXPECT_EQ(a.areas[0].name.find('-'), std::string::npos);
}

TEST(SketchFrame, Planes) {
  doc::Document d;
  d.begin("sketch");
  const auto id = d.create("sketch");
  d.set(id, "x", 3.0);
  d.set(id, "y", 4.0);
  d.set(id, "offset", 5.0);
  const auto check = [&](const char* plane, bool flip, gp_Pnt o, gp_Dir n, gp_Dir x) {
    d.set(id, "plane", std::string(plane));
    d.set(id, "flip", flip);
    const Frame f = frameOf(*d.getPending(id), nullptr);
    EXPECT_LT(f.at({0, 0}).Distance(o), 1e-12) << plane;
    EXPECT_LT(f.axes.Direction().Angle(n), 1e-9) << plane;
    EXPECT_LT(f.axes.XDirection().Angle(x), 1e-9) << plane;
    EXPECT_TRUE(f.axes.Direct());
  };
  check("xy", false, {3, 4, 5}, {0, 0, 1}, {1, 0, 0});
  check("xy", true, {-3, 4, -5}, {0, 0, -1}, {-1, 0, 0});
  check("xz", false, {3, -5, 4}, {0, -1, 0}, {1, 0, 0});  // from the front: X right, Z up
  check("yz", false, {5, 3, 4}, {1, 0, 0}, {0, 1, 0});    // from the right: Y right, Z up
  d.commit();
}

TEST(SketchFrame, OnAFace) {
  doc::Document d;
  d.begin("sketch");
  const auto id = d.create("sketch");
  d.set(id, "plane", std::string("face"));
  d.set(id, "face", doc::Shapes{{"face", d.create("body"), "1/end", {}, {}}});
  d.commit();
  const Solid s = raise(rect(10, 20, 60, 70), 0, 30, 1);
  const auto on = [&](gp_Pnt p) {
    const TopoDS_Face f = TopoDS::Face(through(s, TopAbs_FACE, {p}).at(0));
    return frameOf(*d.get(id), &f);
  };
  const Frame top = on({30, 40, 30}), front = on({30, 20, 10}), left = on({10, 40, 10}), bottom = on({30, 40, 0});
  EXPECT_LT(top.at({0, 0}).Distance({0, 0, 30}), 1e-9);
  EXPECT_LT(top.at({1, 2}).Distance({1, 2, 30}), 1e-9);
  EXPECT_LT(front.at({1, 2}).Distance({1, 20, 2}), 1e-9);
  EXPECT_LT(left.at({1, 2}).Distance({10, -1, 2}), 1e-9);
  EXPECT_LT(bottom.axes.Direction().Angle(gp_Dir(0, 0, -1)), 1e-9);
  EXPECT_THROW(frameOf(*d.get(id), nullptr), Error);
  const Solid post = raise({circle("1", 0, 0, 5)}, 0, 10, 2);
  const TopoDS_Face round = TopoDS::Face(through(post, TopAbs_FACE, {{5, 0, 5}}).at(0));
  EXPECT_THROW(frameOf(*d.get(id), &round), Error);
}
