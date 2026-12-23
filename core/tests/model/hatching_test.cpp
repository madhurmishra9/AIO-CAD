// SPDX-License-Identifier: GPL-3.0-or-later
// Hatches that follow their boundary.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#include "document/edit.h"
#include "document/hatching.h"
#include "document/rule_state.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::doc;
using namespace aiocad::testing;
using geom2d::Affine;
using geom2d::kPi;

namespace {

struct Hatched : Drawing {
  // The area inside, by its bulges: islands are holes (they are all nested once here).
  double area(EntityId h) const {
    const Entity e = *d.get(h);
    const Points& v = std::get<Points>(e.props.at("vertices"));
    double total = 0;
    size_t at = 0, k = 0;
    for (double n : std::get<Numbers>(e.props.at("loops"))) {
      double a = 0;
      for (size_t i = 0; i < size_t(n); ++i) {
        const PointW p = v[at + i], q = v[at + (i + 1) % size_t(n)];
        a += (p.x * q.y - p.y * q.x) / 2;
        const double angle = 4 * std::atan(p.w), chord = std::hypot(q.x - p.x, q.y - p.y);
        if (angle != 0) {
          const double r = chord / (2 * std::sin(angle / 2));
          a += r * r * (angle - std::sin(angle)) / 2;
        }
      }
      total += (k++ == 0 ? 1 : -1) * std::fabs(a);
      at += size_t(n);
    }
    return total;
  }
  size_t loops(EntityId h) const { return std::get<Numbers>(d.get(h)->props.at("loops")).size(); }
  Anchors anchors(EntityId h) const { return std::get<Anchors>(d.get(h)->props.at("anchors")); }
  std::vector<EntityId> rectangle(double x, double y, double w, double h) {
    return {line({x, y}, {x + w, y}), line({x + w, y}, {x + w, y + h}), line({x + w, y + h}, {x, y + h}),
            line({x, y + h}, {x, y})};
  }
  void ends(EntityId l, Vec2 a, Vec2 b) {
    edit([&] {
      d.set(l, "start", pointOf(a));
      d.set(l, "end", pointOf(b));
    });
  }
};

size_t openGlyphs(const Document& d) {
  RuleStates states;
  const auto s = states.analyse(d);
  return size_t(std::count_if(s.glyphs.begin(), s.glyphs.end(), [](const auto& g) { return g.kind == "open"; }));
}

}  // namespace

TEST(Hatching, PickedAreaIsExactAndAttached) {
  Hatched t;
  const auto r = t.rectangle(0, 0, 100, 50);
  const EntityId c = t.circle({30, 25}, 10), far = t.circle({500, 0}, 5);
  // Coarse, as when zoomed far out: the circle is exact all the same.
  const EntityId h = edit::hatchAt(t.d, {}, {70, 25}, 2, {});
  ASSERT_NE(h, kNoEntity);
  EXPECT_NEAR(t.area(h), 5000 - kPi * 100, 1e-6);
  EXPECT_EQ(t.anchors(h).size(), 5u);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  EXPECT_EQ(t.d.hatchState(c), HatchState::Free);
  for (const Anchor& a : t.anchors(h)) EXPECT_NE(a.id, far);
  // The circle itself, by picking in it.
  const EntityId in = edit::hatchAt(t.d, {}, {30, 25}, 2, {});
  EXPECT_NEAR(t.area(in), kPi * 100, 1e-6);
  EXPECT_EQ(t.anchors(in), (Anchors{{c, ""}}));
}

TEST(Hatching, CornersWhereCurvesMeet) {
  Hatched t;
  // A half disc, and the lens of two circles.
  t.circle({0, 0}, 10);
  t.line({-20, 0}, {20, 0});
  t.circle({100, 0}, 10);
  t.circle({110, 0}, 10);
  EXPECT_NEAR(t.area(edit::hatchAt(t.d, {}, {0, 5}, 0.5, {})), kPi * 50, 1e-6);
  const double lens = 2 * 100 * std::acos(0.5) - 5 * std::sqrt(300.0);
  EXPECT_NEAR(t.area(edit::hatchAt(t.d, {}, {105, 0}, 0.5, {})), lens, 1e-6);
  // Most of a circle, cut by a line: more than half a turn.
  t.circle({200, 0}, 10);
  t.line({195, -20}, {195, 20});
  EXPECT_NEAR(t.area(edit::hatchAt(t.d, {}, {202, 0}, 0.5, {})),
              kPi * 100 - (100 * std::acos(0.5) - 5 * std::sqrt(75.0)), 1e-6);
}

TEST(Hatching, FollowsInOneUndoStep) {
  Hatched t;
  const auto r = t.rectangle(0, 0, 100, 50);
  const EntityId c = t.circle({30, 25}, 10);
  const EntityId h = edit::hatchAt(t.d, {}, {70, 25}, 0.01, {"ANSI31", 2, 30});
  t.edit([&] { t.d.set(c, "radius", 5.0); });
  EXPECT_NEAR(t.area(h), 5000 - kPi * 25, 1e-6);
  t.d.undo();
  EXPECT_NEAR(t.area(h), 5000 - kPi * 100, 1e-6);
  t.d.redo();
  EXPECT_NEAR(t.area(h), 5000 - kPi * 25, 1e-6);
  EXPECT_EQ(std::get<double>(t.d.get(h)->props.at("angle")), 30);

  // The right side moves out, with the ends that meet it.
  t.edit([&] {
    t.d.set(r[0], "end", Point{160, 0});
    t.d.set(r[1], "start", Point{160, 0});
    t.d.set(r[1], "end", Point{160, 50});
    t.d.set(r[2], "start", Point{160, 50});
  });
  EXPECT_NEAR(t.area(h), 8000 - kPi * 25, 1e-6);
  // Everything moves far away, but not the hatch: it goes along. And back mirrored.
  std::vector<EntityId> all = r;
  all.push_back(c);
  edit::transform(t.d, all, Affine::translate({5000, 3000}), false);
  EXPECT_NEAR(t.area(h), 8000 - kPi * 25, 1e-4);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  edit::transform(t.d, all, Affine::mirror({0, 0}, {0, 1}), false);
  EXPECT_NEAR(t.area(h), 8000 - kPi * 25, 1e-4);
  EXPECT_LT(std::get<Points>(t.d.get(h)->props.at("vertices"))[0].x, 0);
  EXPECT_EQ(t.anchors(h).size(), 5u);
}

TEST(Hatching, IslandsComeAndGo) {
  Hatched t;
  t.rectangle(0, 0, 100, 50);
  const EntityId c = t.circle({30, 25}, 10);
  const EntityId h = edit::hatchAt(t.d, {}, {70, 25}, 0.01, {});
  t.edit([&] { t.d.set(c, "centre", Point{300, 25}); });
  EXPECT_EQ(t.loops(h), 1u);
  EXPECT_NEAR(t.area(h), 5000, 1e-6);
  t.edit([&] { t.d.set(c, "centre", Point{50, 25}); });
  EXPECT_EQ(t.loops(h), 2u);
  t.edit([&] { t.d.set(c, "centre", Point{0, 25}); });  // across the edge
  EXPECT_EQ(t.loops(h), 1u);
  EXPECT_NEAR(t.area(h), 5000 - kPi * 50, 1e-6);
  t.edit([&] { t.d.remove(c); });
  EXPECT_NEAR(t.area(h), 5000, 1e-6);
  EXPECT_EQ(t.anchors(h).size(), 4u);
}

TEST(Hatching, AnOpenBoundaryKeepsTheShape) {
  Hatched t;
  const auto r = t.rectangle(0, 0, 100, 50);
  t.circle({30, 25}, 10);
  const EntityId h = edit::hatchAt(t.d, {}, {70, 25}, 0.01, {});
  const auto shape = t.d.get(h)->props.at("vertices");
  t.ends(r[1], {130, 0}, {130, 50});
  EXPECT_EQ(t.d.get(h)->props.at("vertices"), shape);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Open);
  EXPECT_EQ(openGlyphs(t.d), 1u);
  // Closed again, somewhere else: it fills the new area.
  t.ends(r[0], {0, 0}, {130, 0});
  EXPECT_EQ(t.d.get(h)->props.at("vertices"), shape);
  t.ends(r[2], {130, 50}, {0, 50});
  EXPECT_NEAR(t.area(h), 6500 - kPi * 100, 1e-6);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  EXPECT_EQ(openGlyphs(t.d), 0u);
  // A side deleted: open, still attached to the rest.
  t.edit([&] { t.d.remove(r[3]); });
  EXPECT_EQ(t.d.hatchState(h), HatchState::Open);
  EXPECT_EQ(t.anchors(h).size(), 4u);
}

TEST(Hatching, MovedAwayItIsOnItsOwn) {
  Hatched t;
  const auto r = t.rectangle(0, 0, 100, 50);
  const EntityId h = edit::hatchAt(t.d, {}, {70, 25}, 0.01, {});
  std::vector<EntityId> all = r;
  all.push_back(h);
  edit::transform(t.d, all, Affine::rotate(0.3, {10, 10}), false);  // together
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  // Copied together, the copy follows the copies.
  const auto copies = edit::transform(t.d, all, Affine::translate({0, 500}), true);
  EXPECT_EQ(t.d.hatchState(copies.back()), HatchState::Follows);
  EXPECT_NE(t.anchors(copies.back())[0].id, t.anchors(h)[0].id);
  // Copied or moved alone, it is free.
  const auto alone = edit::transform(t.d, {h}, Affine::translate({0, -500}), true);
  EXPECT_EQ(t.d.hatchState(alone[0]), HatchState::Free);
  edit::transform(t.d, {h}, Affine::translate({3, 0}), false);
  EXPECT_TRUE(t.anchors(h).empty());
  EXPECT_NEAR(t.area(h), 5000, 1e-6);
}

TEST(Hatching, EditingToolsKeepTheBoundary) {
  Hatched t;
  // Overhanging lines, trimmed back to the corner; then a rounded corner.
  const EntityId a = t.line({-10, 0}, {120, 0}), b = t.line({100, -10}, {100, 60});
  t.line({110, 50}, {-10, 50});
  t.line({0, 60}, {0, -10});
  const EntityId h = edit::hatchAt(t.d, {}, {50, 25}, 0.01, {});
  EXPECT_NEAR(t.area(h), 5000, 1e-6);
  edit::trim(t.d, a, {b}, {115, 0});
  EXPECT_NEAR(t.area(h), 5000, 1e-6);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  edit::fillet(t.d, a, {50, 0}, b, {100, 25}, 10);
  EXPECT_NEAR(t.area(h), 5000 - (100 - kPi * 25), 1e-6);
  EXPECT_EQ(t.anchors(h).size(), 5u);
  // A polyline taken apart: the pieces bound it, and moving one shows it.
  const EntityId p = t.polyline({{200, 0, 0}, {300, 0, 0.5}, {300, 100, 0}, {200, 100, 0}}, true);
  const EntityId hp = edit::hatchAt(t.d, {}, {250, 50}, 0.01, {});
  const double before = t.area(hp);
  const auto pieces = edit::explode(t.d, {p});
  EXPECT_EQ(t.anchors(hp).size(), pieces.size());
  EXPECT_NEAR(t.area(hp), before, 1e-6);
  EXPECT_EQ(t.d.hatchState(hp), HatchState::Follows);
}

TEST(Hatching, PolylineEditsAndSplines) {
  Hatched t;
  const EntityId p = t.polyline({{0, 0, 0}, {100, 0, 0}, {100, 50, 0}, {0, 50, 0}}, true);
  const EntityId h = edit::hatchAt(t.d, {}, {50, 25}, 0.01, {});
  t.edit([&] { t.d.set(p, "vertices", Points{{0, 0, 0}, {150, 0, 0}, {100, 50, 0}, {0, 50, 0}}); });
  EXPECT_NEAR(t.area(h), 6250, 1e-6);
  const size_t v = edit::insertVertex(t.d, p, {75, 0});
  EXPECT_NEAR(t.area(h), 6250, 1e-6);
  edit::removeVertex(t.d, p, v);
  EXPECT_NEAR(t.area(h), 6250, 1e-6);
  t.edit([&] { t.d.set(p, "closed", false); });
  EXPECT_EQ(t.d.hatchState(h), HatchState::Open);
  t.edit([&] { t.d.set(p, "closed", true); });
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  // An ellipse, made larger.
  EntityId e = 0;
  t.edit([&] {
    e = t.d.create("ellipse");
    t.d.set(e, "centre", Point{500, 0});
    t.d.set(e, "major", Point{40, 0});
    t.d.set(e, "ratio", 0.5);
  });
  const EntityId he = edit::hatchAt(t.d, {}, {500, 0}, 5, {});
  EXPECT_NEAR(t.area(he), kPi * 800, 1);
  t.edit([&] { t.d.set(e, "major", Point{400, 0}); });
  EXPECT_NEAR(t.area(he), kPi * 80000, 100);
  EXPECT_EQ(t.d.hatchState(he), HatchState::Follows);
}

TEST(Hatching, ObjectsHatchedTogetherStayTogether) {
  Hatched t;
  const EntityId a = t.circle({0, 0}, 10), b = t.circle({100, 0}, 5);
  const EntityId h = edit::hatchObjects(t.d, {a, b}, 0.01, {});
  t.edit([&] { t.d.set(b, "centre", Point{200, 0}); });
  EXPECT_EQ(t.loops(h), 2u);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  EXPECT_NEAR(std::get<Points>(t.d.get(h)->props.at("vertices"))[2].x, 205, 1e-9);
  // Objects in a block can't be attached to; the hatch in it stays as it was drawn.
  t.edit([&] {
    const EntityId block = t.d.create("block");
    for (EntityId id : {a, b, h}) t.d.set(id, "owner", Ref{block});
  });
  EXPECT_TRUE(t.anchors(h).empty());
}

TEST(Hatching, ConstraintsMoveTheHatchToo) {
  Hatched t;
  const auto r = t.rectangle(0, 0, 100, 50);
  for (int i = 0; i < 4; ++i) t.rule("coincident", {{r[size_t(i)], "end"}, {r[size_t(i + 1) % 4], "start"}});
  t.rule("horizontal", {{r[0], ""}});
  t.rule("vertical", {{r[1], ""}});
  t.rule("horizontal", {{r[2], ""}});
  t.rule("vertical", {{r[3], ""}});
  const EntityId width = t.dim("aligned", {{r[0], "start"}, {r[0], "end"}}, 100, {{0, 0, 0}, {100, 0, 0}, {0, -20, 0}});
  const EntityId h = edit::hatchAt(t.d, {}, {50, 25}, 0.01, {});
  t.edit([&] { t.d.set(width, "length", 180.0); });
  EXPECT_NEAR(t.area(h), 9000, 1e-3);
  EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
}

TEST(Hatching, ManyFollowQuickly) {
  Hatched t;
  std::vector<EntityId> lines, hatches;
  t.edit([&] {
    const auto add = [&](Point a, Point b) {
      const EntityId id = t.d.create("line");
      t.d.set(id, "start", a);
      t.d.set(id, "end", b);
      lines.push_back(id);
    };
    for (int i = 0; i <= 20; ++i) {
      add({0, i * 10.0}, {200, i * 10.0});
      add({i * 10.0, 0}, {i * 10.0, 200});
    }
  });
  for (int i = 0; i < 20; ++i) {
    for (int j = 0; j < 20; ++j) hatches.push_back(edit::hatchAt(t.d, {}, {i * 10.0 + 5, j * 10.0 + 5}, 0.01, {}));
  }
  const auto t0 = std::chrono::steady_clock::now();
  edit::transform(t.d, lines, Affine::rotate(0.5, {0, 0}), false);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("400 hatches followed 42 lines in %.0f ms\n", ms);
  for (EntityId h : hatches) {
    EXPECT_NEAR(t.area(h), 100, 1e-4);
    EXPECT_EQ(t.d.hatchState(h), HatchState::Follows);
  }
  EXPECT_LT(ms, 5000);
}
