// SPDX-License-Identifier: GPL-3.0-or-later
// Fills and hatches in the 2D drawing (ADR-007 amendment).
#include <gtest/gtest.h>

#include <cmath>

#include "document/document.h"
#include "draw2d/drawing.h"
#include "draw2d/fill.h"
#include "draw2d/index.h"

using namespace aiocad;
using namespace aiocad::draw2d;
using geom2d::Vec2;

namespace {

Stroke square(double x, double y, double s) { return {{x, y}, {x + s, y}, {x + s, y + s}, {x, y + s}}; }

double meshArea(const FillMesh& m) {
  double a = 0;
  for (size_t i = 0; i < m.indices.size(); i += 3) {
    const float* p = &m.xy[2 * m.indices[i]];
    const float* q = &m.xy[2 * m.indices[i + 1]];
    const float* r = &m.xy[2 * m.indices[i + 2]];
    a += std::abs((q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])) / 2;
  }
  return a;
}

double totalLength(const std::vector<Stroke>& ss) {
  double l = 0;
  for (const auto& s : ss) {
    for (size_t i = 0; i + 1 < s.size(); ++i) l += geom2d::dist(s[i], s[i + 1]);
  }
  return l;
}

doc::Entity hatch(std::vector<doc::PointW> v, std::vector<double> loops, std::string pattern = "SOLID",
                  std::vector<double> lines = {}) {
  doc::Entity e;
  e.id = 7;
  e.type = "hatch";
  e.props["vertices"] = doc::Points(std::move(v));
  e.props["loops"] = doc::Numbers(std::move(loops));
  e.props["pattern"] = pattern;
  e.props["pattern_lines"] = doc::Numbers(std::move(lines));
  e.props["layer"] = doc::Ref{doc::kDefaultLayer};
  return e;
}

}  // namespace

TEST(Fill, NestedLoopsAlternate) {
  // An outer square, an island hole, and an island inside the hole (DXF hatch islands).
  const auto polys = fillPolygons({square(0, 0, 100), square(20, 20, 60), square(40, 40, 20)});
  ASSERT_EQ(polys.size(), 2u);
  double a = 0;
  for (const auto& p : polys) a += area(p);
  EXPECT_NEAR(a, 100 * 100 - 60 * 60 + 20 * 20, 1e-6);
  FillMesh m;
  for (const auto& p : polys) m.append(p);
  EXPECT_NEAR(meshArea(m), a, 1e-3);
  // Crossing loops: the even-odd rule, as DXF.
  const auto bow = fillPolygons({square(0, 0, 10), square(5, 5, 10)});
  double b = 0;
  for (const auto& p : bow) b += area(p);
  EXPECT_NEAR(b, 200 - 2 * 25, 1e-6);
}

TEST(Fill, UnitePolygonsFillsOverlapsOnce) {
  const Polygon a{square(0, 0, 10)}, b{square(5, 0, 10)};
  const auto u = unitePolygons({a, b});
  ASSERT_EQ(u.size(), 1u);
  EXPECT_NEAR(area(u[0]), 150, 1e-6);
}

TEST(Fill, PatternLinesAreClippedToTheArea) {
  // ANSI31: 45° lines 3.175 apart. In a 100 x 100 square their length is the area / spacing.
  const double spacing = 3.175;
  PatternFamily f;
  f.angle = 45;
  f.offset = geom2d::polar(135 * geom2d::kPi / 180, spacing);  // perpendicular: spacing apart
  std::vector<Stroke> out;
  ASSERT_TRUE(patternStrokes({{square(0, 0, 100)}}, {f}, kMaxPatternSegments, out));
  EXPECT_NEAR(totalLength(out), 100 * 100 / spacing, 100 * 1.5);  // within a line or so
  for (const auto& s : out) {
    for (Vec2 p : s) {
      EXPECT_GE(p.x, -1e-3);
      EXPECT_LE(p.x, 100 + 1e-3);
      EXPECT_GE(p.y, -1e-3);
      EXPECT_LE(p.y, 100 + 1e-3);
    }
  }
  // Dashed 6 on, 2 off: three quarters of the length.
  f.dashes = {6, -2};
  std::vector<Stroke> dashed;
  ASSERT_TRUE(patternStrokes({{square(0, 0, 100)}}, {f}, kMaxPatternSegments, dashed));
  EXPECT_NEAR(totalLength(dashed) / totalLength(out), 0.75, 0.02);
  // Islands are left empty.
  std::vector<Stroke> holed;
  ASSERT_TRUE(patternStrokes(fillPolygons({square(0, 0, 100), square(25, 25, 50)}), {f}, kMaxPatternSegments, holed));
  EXPECT_NEAR(totalLength(holed) / totalLength(dashed), 0.75, 0.03);
}

TEST(Fill, TooFinePatternsGiveUp) {
  PatternFamily f;
  f.offset = {0, 0.001};  // 1 µm apart over 10 m
  std::vector<Stroke> out;
  EXPECT_FALSE(patternStrokes({{square(0, 0, 10000)}}, {f}, kMaxPatternSegments, out));
  EXPECT_TRUE(out.empty());
}

TEST(Fill, ParsePatternLines) {
  const auto fs = parsePatternLines({45, 0, 0, -2.245, 2.245, 0, 0, 1, 2, 0, 5, 2, 3, -1, 99});
  ASSERT_EQ(fs.size(), 2u);
  EXPECT_EQ(fs[0].angle, 45);
  EXPECT_TRUE(fs[0].dashes.empty());
  EXPECT_EQ(fs[1].base.y, 2);
  EXPECT_EQ(fs[1].dashes, (std::vector<double>{3, -1}));
}

TEST(Fill, SolidHatchesDrawAsFillsAndArePickedInside) {
  Scene scene;
  // A 100 x 100 square whose right side bulges out into a half circle, with a square island.
  doc::Entity e = hatch({{0, 0, 0}, {100, 0, 1}, {100, 100, 0}, {0, 100, 0}, {20, 20, 0}, {60, 20, 0}, {60, 60, 0},
                         {20, 60, 0}},
                        {4, 4});
  scene.put(e);
  DrawOptions opt;
  opt.tolerance = 0.001;
  const Item it = draw(scene, e, opt);
  ASSERT_EQ(it.parts.size(), 1u);
  ASSERT_EQ(it.parts[0].fills.size(), 1u);
  EXPECT_TRUE(it.parts[0].strokes.empty());
  EXPECT_NEAR(area(it.parts[0].fills[0]), 100 * 100 + geom2d::kPi * 50 * 50 / 2 - 40 * 40, 1);
  EXPECT_NEAR(it.bounds.max.x, 150, 0.01);
  EXPECT_EQ(distanceTo(it, {10, 10}, false, {}), 0);
  EXPECT_GT(distanceTo(it, {40, 40}, false, {}), 19);  // in the island
  EXPECT_TRUE(crosses(it, {{30, 70}, {35, 75}}, {}));  // a box inside the fill
  EXPECT_TRUE(inside(it, {{-1, -1}, {151, 101}}, {}));
  const auto fills = batchFills({&it}, {0, 0});
  ASSERT_EQ(fills.size(), 1u);
  EXPECT_NEAR(meshArea(fills.begin()->second), area(it.parts[0].fills[0]), 1);
}

TEST(Fill, PatternedHatchesDrawTheirLines) {
  Scene scene;
  doc::Entity e = hatch({{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}}, {4}, "ANSI31",
                        {45, 0, 0, -2.245, 2.245, 0});
  scene.put(e);
  const Item it = draw(scene, e, {});
  ASSERT_EQ(it.parts.size(), 1u);
  EXPECT_TRUE(it.parts[0].fills.empty());
  EXPECT_GT(it.parts[0].strokes.size(), 40u);
  EXPECT_FALSE(it.simplified);
  // Far too fine: a tint instead.
  doc::Entity fine = hatch({{0, 0, 0}, {100000, 0, 0}, {100000, 100000, 0}, {0, 100000, 0}}, {4}, "ANSI31",
                           {45, 0, 0, -0.01, 0.01, 0});
  const Item t = draw(scene, fine, {});
  EXPECT_TRUE(t.simplified);
  ASSERT_EQ(t.parts.size(), 1u);
  EXPECT_EQ(t.parts[0].fills.size(), 1u);
  EXPECT_LE(t.parts[0].style.rgba & 0xFF, kTintAlpha);
}

TEST(Fill, HatchesInBlocksMoveWithTheInsert) {
  doc::Document d;
  d.begin("block");
  const auto block = d.create("block", "B");
  const auto h = d.create("hatch", "");
  d.set(h, "owner", doc::Ref{block});
  d.set(h, "pattern", std::string("ANSI31"));
  d.set(h, "pattern_lines", doc::Numbers{0, 0, 0, 0, 10, 0});  // horizontal lines 10 apart
  const auto ins = d.create("insert", "");
  d.set(ins, "block", doc::Ref{block});
  d.set(ins, "position", doc::Point{1000, 0});
  d.set(ins, "rotation", 90.0);
  d.commit();
  Scene scene;
  for (const auto& e : d.snapshot()) scene.put(e);
  const Item it = draw(scene, *scene.find(ins), {});
  ASSERT_EQ(it.parts.size(), 1u);
  ASSERT_FALSE(it.parts[0].strokes.empty());
  // Rotated 90°: the lines are vertical, inside x in [900, 1000].
  for (const auto& s : it.parts[0].strokes) {
    ASSERT_EQ(s.size(), 2u);
    EXPECT_NEAR(s[0].x, s[1].x, 1e-6);
    EXPECT_GE(s[0].x, 900 - 1e-6);
    EXPECT_LE(s[0].x, 1000 + 1e-6);
  }
}
