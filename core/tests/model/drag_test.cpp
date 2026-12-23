// SPDX-License-Identifier: GPL-3.0-or-later
// Dragging geometry that has constraints.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include "document/drag.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::doc;
using namespace aiocad::testing;
using geom2d::dist;

namespace {

Vec2 at(const std::map<EntityId, Entity>& m, const Drawing& d, EntityId id, const char* part) {
  const auto it = m.find(id);
  return *anchorPoint(it != m.end() ? it->second : *d.d.get(id), *parsePart(part));
}

// Writes the result into the document as the app does, and checks that nothing had to be solved.
void commitDrag(Drawing& d, const std::map<EntityId, Entity>& m) {
  d.edit([&] {
    for (const auto& [id, e] : m) {
      const Entity old = *d.d.get(id);
      for (const auto& [prop, v] : e.props) {
        if (old.props.at(prop) != v) d.d.set(id, prop, v);
      }
    }
  });
  for (const auto& [id, e] : m) EXPECT_EQ(d.d.get(id)->props, e.props) << "#" << id;
  d.check();
}

}  // namespace

TEST(RuleDrag, ACornerTakesTheShapeAlong) {
  Box b;
  b.edit([&] { b.d.remove(b.width), b.d.remove(b.height); });
  EXPECT_TRUE(b.d.constrained(b.top));
  RuleDrag drag(b.d, b.right, "end");
  EXPECT_EQ(drag.revision(), b.d.revision());
  for (int i = 1; i <= 20; ++i) {
    const Vec2 to{120.0 + 3 * i, 80.0 + 2 * i};
    const auto& m = drag.move(to);
    EXPECT_LT(dist(at(m, b, b.right, "end"), to), 1e-6);
    EXPECT_LT(dist(at(m, b, b.top, "end"), {0, to.y}), 1e-6);
    EXPECT_LT(dist(at(m, b, b.bottom, "end"), {to.x, 0}), 1e-6);
  }
  EXPECT_EQ(b.at(b.right, "end"), (Vec2{120, 80}));  // the document waits
  commitDrag(b, drag.move({200, 90}));
  EXPECT_LT(dist(b.at(b.top, "start"), {200, 90}), 1e-6);
}

TEST(RuleDrag, GoesAsFarAsItsConstraintsLetIt) {
  // Sized: nothing moves, and dimensions stay.
  Box b;
  EXPECT_TRUE(RuleDrag(b.d, b.right, "end").move({300, 300}).empty());
  // One size left: along it only.
  b.edit([&] { b.d.remove(b.height); });
  RuleDrag drag(b.d, b.right, "end");
  const auto& m = drag.move({300, 100});
  EXPECT_LT(dist(at(m, b, b.right, "end"), {120, 100}), 1e-6);
  // The width's dimension only moves if what it measures does.
  EXPECT_EQ(m.count(b.width), 0u);

  // An end on a rail slides along it, with a measuring dimension following.
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 40}), other = d.line({0, -50}, {30, -50});
  d.rule("horizontal", {{other, ""}});
  d.rule("coincident", {{l, "start"}, {other, "end"}});
  EntityId dim = 0;
  d.edit([&] {
    dim = d.d.create("dimension");
    d.d.set(dim, "anchors", Anchors{{l, "start"}, {l, "end"}});
    d.d.set(dim, "points", Points{{30, -50, 0}, {100, 40, 0}, {60, 20, 0}});
  });
  RuleDrag slide(d.d, l, "end");
  const auto& r = slide.move({150, 60});
  EXPECT_LT(dist(at(r, d, l, "end"), {150, 60}), 1e-6);
  ASSERT_EQ(r.count(dim), 1u);
  EXPECT_EQ(std::get<Points>(r.at(dim).props.at("points"))[1], (PointW{at(r, d, l, "end").x, at(r, d, l, "end").y, 0}));
  commitDrag(d, r);
}

TEST(RuleDrag, WholeObjectsRadiiAndVertices) {
  Drawing d;
  const EntityId c = d.circle({0, 0}, 10), k = d.circle({50, 0}, 5), l = d.line({-50, 10}, {50, 10});
  d.rule("tangent", {{l, ""}, {c, ""}});
  d.rule("equal", {{c, ""}, {k, ""}});
  {
    RuleDrag r(d.d, c, "radius");
    const Vec2 centre = d.at(c, "centre");
    const auto& m = r.move(centre + Vec2{0, 25});
    ASSERT_EQ(m.count(k), 1u);
    EXPECT_NEAR(std::get<double>(m.at(c).props.at("radius")), 25, 1e-6);
    EXPECT_NEAR(std::get<double>(m.at(k).props.at("radius")), 25, 1e-6);
    EXPECT_LT(dist(at(m, d, c, "centre"), centre), 1e-6);  // the line gives way
    commitDrag(d, m);
  }
  {
    // With the line fixed, the centre has to.
    const EntityId fix = d.rule("fixed", {{l, ""}});
    RuleDrag r(d.d, c, "radius");
    const auto& m = r.move(d.at(c, "centre") + Vec2{30, 0});
    EXPECT_NEAR(std::get<double>(m.at(c).props.at("radius")), 30, 1e-6);
    EXPECT_EQ(m.count(l), 0u);
    d.edit([&] { d.d.remove(fix); });
  }
  {
    // The line keeps its direction and length as it goes, and stays tangent.
    RuleDrag r(d.d, l, "mid");
    const Vec2 a = d.at(l, "start");
    const auto& m = r.move((d.at(l, "start") + d.at(l, "end")) / 2 + Vec2{5, 12});
    EXPECT_LT(dist(at(m, d, l, "start"), a + Vec2{5, 12}), 1e-6);
    commitDrag(d, m);
  }
  const EntityId p = d.polyline({{200, 0, 0}, {260, 0, 0}, {260, 40, 0}}, false);
  d.rule("horizontal", {{p, "s0"}});
  RuleDrag r(d.d, p, "v1");
  const auto& m = r.move({270, 10});
  const Points& v = std::get<Points>(m.at(p).props.at("vertices"));
  EXPECT_NEAR(v[1].x, 270, 1e-6);
  EXPECT_NEAR(v[1].y, 10, 1e-6);
  EXPECT_NEAR(v[0].y, 10, 1e-6);
  EXPECT_EQ(v[2], (PointW{260, 40, 0}));
  commitDrag(d, m);
}

TEST(RuleDrag, ArcEndsAndRefusals) {
  Drawing d;
  EntityId arc = 0;
  d.edit([&] {
    arc = d.d.create("arc");
    d.d.set(arc, "centre", Point{0, 0});
    d.d.set(arc, "radius", 20.0);
    d.d.set(arc, "start_angle", 0.0);
    d.d.set(arc, "end_angle", 90.0);
  });
  EXPECT_FALSE(d.d.constrained(arc));
  EXPECT_THROW(RuleDrag(d.d, arc, "start"), Error);  // nothing to keep
  const EntityId l = d.line({-40, -30}, {20, 0});
  d.rule("coincident", {{l, "end"}, {arc, "start"}});
  RuleDrag r(d.d, arc, "start");
  const auto& m = r.move({30, -30});
  EXPECT_NEAR(dist(at(m, d, arc, "start"), at(m, d, l, "end")), 0, 1e-6);
  EXPECT_NEAR(std::get<double>(m.at(arc).props.at("radius")), 20, 1e-6);
  EXPECT_LT(dist(at(m, d, arc, "start"), Vec2{1, -1} * (20 / std::sqrt(2.0))), 1e-6);
  commitDrag(d, m);
  EXPECT_THROW(RuleDrag(d.d, l, "v2"), Error);
  EXPECT_THROW(RuleDrag(d.d, l, "radius"), Error);
  EXPECT_THROW(RuleDrag(d.d, l, "nonsense"), Error);
  EXPECT_THROW(RuleDrag(d.d, 9999, "start"), Error);
  EXPECT_FALSE(d.d.constrained(9999));

  // A radius set by an expression holds the drag at the last place that keeps it.
  const EntityId c = d.circle({100, 0}, 10);
  d.rule("fixed", {{c, "centre"}});
  d.edit([&] { d.d.setExpression(c, "radius", "5 + 5"); });
  EXPECT_TRUE(RuleDrag(d.d, c, "radius").move({130, 0}).empty());
}

TEST(RuleDrag, KeepsUpWithThePointer) {
  // A ladder of 60 rungs: every line joined, horizontal or vertical.
  Drawing d;
  std::vector<EntityId> rungs;
  EntityId last = 0;
  for (int i = 0; i < 60; ++i) {
    const double y = 10.0 * i;
    const EntityId r = d.line({0, y}, {100, y}), s = d.line({100, y}, {100, y + 10});
    d.rule("horizontal", {{r, ""}});
    d.rule("vertical", {{s, ""}});
    d.rule("coincident", {{r, "end"}, {s, "start"}});
    if (last) d.rule("coincident", {{last, "end"}, {r, "end"}});
    rungs.push_back(r);
    last = s;
  }
  RuleDrag drag(d.d, rungs[30], "end");
  std::vector<double> ms;
  for (int i = 1; i <= 60; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    const auto& m = drag.move({100.0 + i, 300});
    ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    EXPECT_NEAR(at(m, d, rungs[59], "end").x, 100.0 + i, 1e-6);
  }
  std::sort(ms.begin(), ms.end());
  std::printf("  median %.2f ms, slowest %.2f ms per move\n", ms[ms.size() / 2], ms.back());
  commitDrag(d, drag.move({160, 300}));
}
