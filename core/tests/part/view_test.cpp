// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/view.h"

#include <set>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "document/shapes.h"
#include "document/box.h"
#include "part/engine.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;
using sheet::PartLine;
using sheet::PartView;
using sheet::Target;

namespace {

constexpr double kPi = geom2d::kPi;

SolidPtr shared(Solid s) { return std::make_shared<const Solid>(std::move(s)); }
doc::Axes axes(const char* name) { return *doc::axesNamed(name); }
// 60 x 40 x 20 with a hole of radius 8 through it at (20, 20).
SolidPtr holed() {
  auto outline = rect(0, 0, 60, 40);
  outline.push_back(circle("5", 20, 20, 8));
  return shared(raise(outline, 0, 20, 7));
}
size_t count(const PartView& v, PartLine::Kind kind, bool hidden) {
  return size_t(std::count_if(v.lines.begin(), v.lines.end(), [&](const PartLine& l) { return l.kind == kind && l.hidden == hidden; }));
}
// Is there a straight line between these places, either way round?
const PartLine* straight(const PartView& v, Vec2 a, Vec2 b) {
  for (const PartLine& l : v.lines) {
    const auto* s = std::get_if<geom2d::Line>(&l.curve);
    if (!s || !l.points.empty()) continue;
    if ((geom2d::dist(s->a, a) < 1e-6 && geom2d::dist(s->b, b) < 1e-6) || (geom2d::dist(s->a, b) < 1e-6 && geom2d::dist(s->b, a) < 1e-6)) return &l;
  }
  return nullptr;
}
double areaOf(const PartView::CutArea& c) {
  double sum = 0;
  for (const auto& loop : c.loops) {
    double a = 0;
    for (size_t i = 0; i < loop.size(); ++i) a += geom2d::cross(loop[i], loop[(i + 1) % loop.size()]) / 2;
    sum += a;
  }
  return std::abs(sum);
}

}  // namespace

TEST(PartView, ABlockWithAHoleFromTheFront) {
  Views views;
  const auto v = views.draw({{3, holed()}}, axes("front"), {});
  EXPECT_EQ(v->message, "");
  ASSERT_EQ(v->lines.size(), 6u);
  for (const auto& [a, b] : {std::pair<Vec2, Vec2>{{0, 0}, {60, 0}}, {{60, 0}, {60, 20}}, {{60, 20}, {0, 20}}, {{0, 20}, {0, 0}}}) {
    const PartLine* l = straight(*v, a, b);
    ASSERT_TRUE(l);
    EXPECT_FALSE(l->hidden);
    EXPECT_EQ(l->kind, PartLine::Edge);
    EXPECT_EQ(v->sources[l->source].kind, "edge");
    EXPECT_EQ(v->sources[l->source].of, 3u);
  }
  for (const double x : {12.0, 28.0}) {
    const PartLine* l = straight(*v, {x, 0}, {x, 20});
    ASSERT_TRUE(l) << x;
    EXPECT_TRUE(l->hidden);
    EXPECT_EQ(l->kind, PartLine::Outline);
    EXPECT_EQ(v->sources[l->source].kind, "face");
    EXPECT_EQ(v->sources[l->source].name, "7/5");
  }
  EXPECT_NEAR(v->bounds.max.x, 60, 1e-6);
  EXPECT_NEAR(v->bounds.max.y, 20, 1e-6);
  EXPECT_EQ(v->spots.size(), 4u);  // the corners in front
}

TEST(PartView, FromAboveTheHoleIsACircle) {
  Views views;
  const std::vector<ViewBody> bodies{{3, holed()}};
  const auto v = views.draw(bodies, axes("top"), {});
  ASSERT_EQ(v->lines.size(), 5u);
  EXPECT_EQ(count(*v, PartLine::Edge, false), 5u);
  const auto round = std::find_if(v->lines.begin(), v->lines.end(), [](const PartLine& l) { return std::holds_alternative<geom2d::Circle>(l.curve); });
  ASSERT_NE(round, v->lines.end());
  EXPECT_NEAR(std::get<geom2d::Circle>(round->curve).r, 8, 1e-9);
  // Its centre can be snapped to, and measured from.
  const auto& ref = v->sources[round->source];
  EXPECT_TRUE(std::any_of(v->spots.begin(), v->spots.end(), [&](const auto& s) { return geom2d::dist(s.at, {20, 20}) < 1e-6 && s.ref == ref; }));
  const auto t = views.find(bodies, axes("top"), {}, ref);
  ASSERT_TRUE(t);
  EXPECT_EQ(t->kind, Target::Circle);
  EXPECT_NEAR(geom2d::dist(t->a, {20, 20}), 0, 1e-9);
  EXPECT_NEAR(t->radius, 8, 1e-9);
  // From the front the same edge is a line, and the face its axis.
  const auto side = views.find(bodies, axes("front"), {}, ref);
  ASSERT_TRUE(side);
  EXPECT_EQ(side->kind, Target::Line);
  EXPECT_NEAR(geom2d::dist(side->a, side->b), 16, 1e-9);
  const auto axis = views.find(bodies, axes("front"), {}, {"face", 3, "7/5", "", {}});
  ASSERT_TRUE(axis);
  EXPECT_EQ(axis->kind, Target::Line);
  EXPECT_NEAR(axis->a.x, 20, 1e-9);
  EXPECT_NEAR(geom2d::dist(axis->a, axis->b), 20, 1e-9);
  EXPECT_NEAR(axis->radius, 8, 1e-9);
  // Another body's, or one that is gone.
  EXPECT_FALSE(views.find(bodies, axes("top"), {}, {"edge", 4, ref.name, "", {}}));
  EXPECT_FALSE(views.find(bodies, axes("top"), {}, {"edge", 3, "7/9&7/end", "", {}}));
}

TEST(PartView, CornersCanBeReferredTo) {
  Views views;
  const std::vector<ViewBody> bodies{{3, holed()}};
  const auto v = views.draw(bodies, axes("iso"), {});
  ASSERT_EQ(std::count_if(v->spots.begin(), v->spots.end(), [](const auto& s) { return s.ref.kind == "vertex"; }), 7);
  for (const auto& s : v->spots) {
    if (s.ref.kind != "vertex") continue;
    const auto t = views.find(bodies, axes("iso"), {}, s.ref);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->kind, Target::Point);
    EXPECT_NEAR(geom2d::dist(t->a, s.at), 0, 1e-9);
  }
  // Seen askew, the hole's rim is an ellipse, and part of the far one shows or not.
  const auto rim = std::count_if(v->lines.begin(), v->lines.end(), [](const PartLine& l) { return !l.hidden && l.points.empty() && std::holds_alternative<geom2d::Ellipse>(l.curve); });
  EXPECT_GE(rim, 1);
}

TEST(PartView, WhatStandsBeforeHides) {
  // A small block before a wide one: the wide one's lower edge is hidden for the middle third.
  Views views;
  const auto wide = shared(raise(rect(0, 50, 90, 60), 0, 30, 7)), low = shared(raise(rect(30, 0, 60, 10), 0, 10, 8));
  const auto v = views.draw({{1, wide}, {2, low}}, axes("front"), {});
  for (const auto& [a, b] : {std::pair<Vec2, Vec2>{{0, 0}, {30, 0}}, {{60, 0}, {90, 0}}, {{30, 0}, {60, 0}}, {{30, 10}, {60, 10}}}) {
    const PartLine* l = straight(*v, a, b);
    ASSERT_TRUE(l) << a.x;
    EXPECT_FALSE(l->hidden);
  }
  EXPECT_EQ(v->sources[straight(*v, {30, 0}, {60, 0})->source].of, 2u);
  EXPECT_EQ(count(*v, PartLine::Edge, true), 0u);  // the hidden third lies under a line in sight
  const auto back = views.draw({{1, wide}, {2, low}}, axes("back"), {});
  EXPECT_TRUE(straight(*back, {-30, 10}, {-60, 10})->hidden);
}

TEST(PartView, BodiesThroughEachOther) {
  // A bar comes out of a wedge's slanted face, where no edge crosses its own.
  std::vector<SketchCurve> wedge;
  const Vec2 corner[] = {{0, 0}, {60, 30}, {0, 30}};
  for (int i = 0; i < 3; ++i) wedge.push_back({std::to_string(i + 1), geom2d::Line{corner[i], corner[(i + 1) % 3]}});
  const auto bar = shared(raise(rect(5, 10, 55, 40), 10, 10, 8));
  Views views;
  const auto v = views.draw({{1, shared(raise(wedge, 0, 30, 7))}, {2, bar}}, axes("front"), {});
  for (const bool hidden : {true, false}) {
    const double from = hidden ? 5 : 20, to = hidden ? 20 : 55;
    EXPECT_TRUE(std::any_of(v->lines.begin(), v->lines.end(), [&](const PartLine& l) {
      const auto p = l.stroke(0.01);
      const double x0 = std::min(p.front().x, p.back().x), x1 = std::max(p.front().x, p.back().x);
      return l.hidden == hidden && std::abs(p.front().y - 20) < 1e-6 && std::abs(p.back().y - 20) < 1e-6 && std::abs(x0 - from) < 0.2 && std::abs(x1 - to) < 0.2;
    })) << hidden;
  }
}

TEST(PartView, SmoothEdgesAreTold) {
  Views views;
  const Solid block = raise(rect(0, 0, 60, 40), 0, 20, 7);
  const auto s = shared(fillet(block, through(block, TopAbs_EDGE, {gp_Pnt(0, 0, 10)}), 5, 9));
  const auto v = views.draw({{1, s}}, axes("front"), {});
  // The rounding meets the front in a line that isn't one; on the left it is the outline.
  const PartLine* soft = straight(*v, {5, 0}, {5, 20});
  ASSERT_TRUE(soft);
  EXPECT_EQ(soft->kind, PartLine::Smooth);
  EXPECT_FALSE(soft->hidden);
  const PartLine* left = straight(*v, {0, 0}, {0, 20});
  ASSERT_TRUE(left);
  EXPECT_FALSE(left->hidden);
  EXPECT_NE(left->kind, PartLine::Smooth);
}

TEST(PartView, ABallIsACircle) {
  Views views;
  const auto half = outlineOf({{"1", geom2d::Arc{{0, 0}, 10, -kPi / 2 + 2 * kPi, kPi / 2}}, line("2", 0, 10, 0, -10)});
  const auto ball = shared(revolve(half, level(0), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0)), 360, false, false, 7));
  for (const char* from : {"front", "top", "iso"}) {
    const auto v = views.draw({{1, ball}}, axes(from), {});
    double sum = 0;
    ASSERT_EQ(v->lines.size(), 1u) << from;
    EXPECT_TRUE(std::holds_alternative<geom2d::Circle>(v->lines[0].curve)) << from;
    for (const PartLine& l : v->lines) {
      const auto p = l.stroke(0.001);
      for (size_t i = 0; i < p.size(); ++i) {
        EXPECT_NEAR(geom2d::norm(p[i]), 10, 0.002) << from;
        if (i) sum += geom2d::dist(p[i - 1], p[i]);
      }
      EXPECT_FALSE(l.hidden) << from;
    }
    EXPECT_NEAR(sum, 2 * kPi * 10, 0.05) << from;
    const auto t = views.find({{1, ball}}, axes(from), {}, {"face", 1, "7/1", "", {}});
    ASSERT_TRUE(t);
    EXPECT_EQ(t->kind, Target::Circle);
    EXPECT_NEAR(t->radius, 10, 1e-9);
  }
}

TEST(PartView, ASectionThroughTheHole) {
  Views views;
  const std::vector<ViewBody> bodies{{3, holed()}};
  // Cut along y = 20, looking towards +y: depth is -y.
  const auto v = views.draw(bodies, axes("front"), -20.0);
  EXPECT_EQ(v->message, "");
  ASSERT_EQ(v->cuts.size(), 2u);  // on both sides of the hole
  EXPECT_NEAR(areaOf(v->cuts[0]) + areaOf(v->cuts[1]), 12 * 20 + 32 * 20, 1e-6);
  EXPECT_EQ(v->cuts[0].body, 3u);
  EXPECT_EQ(count(*v, PartLine::Cut, false), 8u);
  // The far half of the hole's rims, in sight now, and nothing hidden.
  EXPECT_TRUE(straight(*v, {12, 0}, {28, 0}));
  EXPECT_TRUE(straight(*v, {12, 20}, {28, 20}));
  EXPECT_EQ(v->lines.size(), 10u);
  EXPECT_TRUE(std::none_of(v->lines.begin(), v->lines.end(), [](const PartLine& l) { return l.hidden; }));
  // Edges of the cut can be measured, by names that don't depend on where it is.
  const PartLine* edge = straight(*v, {12, 0}, {12, 20});
  ASSERT_TRUE(edge);
  const doc::ShapeRef ref = v->sources[edge->source];
  EXPECT_NE(ref.name.find(kCutFace), std::string::npos);
  const auto moved = views.find(bodies, axes("front"), -18.0, ref);
  ASSERT_TRUE(moved);
  EXPECT_NEAR(std::abs(moved->a.x - 20), std::sqrt(64 - 4), 1e-6);
  // Beside the part: all of it, or nothing.
  EXPECT_EQ(views.draw(bodies, axes("front"), 5.0)->lines.size(), 6u);
  const auto none = views.draw(bodies, axes("front"), -45.0);
  EXPECT_TRUE(none->lines.empty() && none->cuts.empty() && none->message.empty());
}

// A hole is one round face or two halves; where they meet is no edge, from any side.
TEST(PartView, NoLinesWhereOneSurfaceIsDivided) {
  Views views;
  const std::vector<ViewBody> bodies{{3, holed()}};
  for (const auto& [side, cut] : {std::pair{"left", -20.0}, std::pair{"right", 20.0}, std::pair{"front", -20.0}, std::pair{"back", 20.0}}) {
    const auto v = views.draw(bodies, axes(side), cut);
    ASSERT_EQ(v->cuts.size(), 2u) << side;
    EXPECT_EQ(v->lines.size() - count(*v, PartLine::Edge, false), 8u) << side;  // the rims may be in two pieces
    EXPECT_TRUE(std::none_of(v->lines.begin(), v->lines.end(), [](const PartLine& l) { return l.kind == PartLine::Smooth; })) << side;
  }
}

TEST(PartView, KeepsWhatItDrew) {
  Views views;
  const auto a = holed(), b = holed();
  const auto first = views.draw({{1, a}}, axes("front"), {});
  EXPECT_EQ(views.draw({{1, a}}, axes("front"), {}), first);
  EXPECT_EQ(views.drawn(), 1u);
  views.draw({{1, b}}, axes("front"), {});
  views.draw({{1, a}}, axes("front"), -20.0);
  EXPECT_EQ(views.drawn(), 3u);
  EXPECT_EQ(views.draw({{1, a}}, axes("front"), {}), first);
}

TEST(PartView, StopsWhenAsked) {
  Views views;
  Progress stop;
  stop.cancel();
  EXPECT_THROW(views.draw({{1, holed()}}, axes("front"), {}, &stop), Error);
  EXPECT_EQ(views.drawn(), 0u);
  EXPECT_EQ(views.draw({{1, holed()}}, axes("front"), {})->lines.size(), 6u);  // and starts again
}

TEST(PartView, NothingToDraw) {
  Views views;
  const auto v = views.draw({}, axes("front"), {});
  EXPECT_TRUE(v->lines.empty());
  EXPECT_TRUE(v->bounds.empty());
}

// The size of a part doesn't matter: a watch and a bridge.
TEST(PartView, AnySize) {
  for (const double k : {0.02, 500.0}) {
    Views views;
    auto outline = rect(0, 0, 60 * k, 40 * k);
    outline.push_back(circle("5", 20 * k, 20 * k, 8 * k));
    const auto s = shared(raise(outline, 0, 20 * k, 7));
    EXPECT_EQ(views.draw({{1, s}}, axes("front"), {})->lines.size(), 6u) << k;
    EXPECT_EQ(views.draw({{1, s}}, axes("top"), {})->lines.size(), 5u) << k;
  }
}

// The engine keeps the views of open sheets up to date, and only those.
TEST(PartView, FollowTheDocument) {
  const auto d = std::make_shared<doc::Document>();
  const auto edit = [&](auto f) {
    d->begin("edit");
    f();
    d->commit();
  };
  EntityId body = 0, layer = 0, sheet = 0, view = 0, dim = 0;
  edit([&] {
    body = doc::addBox(*d, doc::BoxShape{0, 0, 0, 60, 40, 20});
    layer = d->create("layer");
    d->set(body, "layer", doc::Ref{layer});
    sheet = d->create("sheet");
    view = d->create("view");
    d->set(view, "owner", doc::Ref{sheet});
  });
  Engine engine(d);
  const auto now = [&] {
    EXPECT_TRUE(engine.waitIdle(std::chrono::seconds(20)));
    return engine.state();
  };
  EXPECT_EQ(now()->views, nullptr);  // no sheet is open
  // An export asks for itself.
  EXPECT_EQ(engine.viewsOn({sheet})->views.at(view)->lines.size(), 4u);
  EXPECT_EQ(now()->views, nullptr);
  engine.setSheets({sheet});
  const auto first = now()->views;
  ASSERT_TRUE(first);
  EXPECT_NEAR(first->views.at(view)->bounds.max.y, 20, 1e-6);
  // A dimension on its top edge.
  doc::ShapeRef edge;
  for (const auto& l : first->views.at(view)->lines) {
    const auto& s = std::get<geom2d::Line>(l.curve);
    if (s.a.y > 19 && s.b.y > 19) edge = first->views.at(view)->sources[l.source];
  }
  edit([&] {
    dim = d->create("dimension");
    d->set(dim, "owner", doc::Ref{sheet});
    d->set(dim, "view", doc::Ref{view});
    d->set(dim, "shapes", doc::Shapes{edge});
  });
  const auto on = now()->views->targets.at(dim).at(0);
  ASSERT_TRUE(on);
  EXPECT_NEAR(geom2d::dist(on->a, on->b), 60, 1e-6);
  EXPECT_EQ(now()->views->views, first->views);  // nothing was drawn again
  // A line on the sheet is none of its business.
  const auto before = now();
  edit([&] { d->set(d->create("line"), "owner", doc::Ref{sheet}); });
  EXPECT_EQ(now(), before);
  // Left out by the view, or on a hidden layer.
  edit([&] { d->set(view, "hidden", doc::Refs{body}); });
  EXPECT_TRUE(now()->views->views.at(view)->lines.empty());
  EXPECT_FALSE(now()->views->targets.at(dim).at(0));
  d->undo();
  EXPECT_EQ(now()->views->views, first->views);
  edit([&] { d->set(layer, "visible", false); });
  EXPECT_TRUE(now()->views->views.at(view)->lines.empty());
  // A parts list that says what things weigh needs their volumes.
  EXPECT_TRUE(engine.viewsOn({sheet})->volumes.empty());
  d->begin("list");
  const auto list = d->create("table");
  d->set(list, "owner", doc::Ref{sheet});
  d->set(list, "source", std::string("bodies"));
  d->set(list, "columns", doc::Numbers{10, 40, 20, 30, 20});
  d->set(list, "cells", doc::Strings(10));
  d->commit();
  ASSERT_EQ(engine.viewsOn({sheet})->volumes.size(), 1u);
  EXPECT_GT(engine.viewsOn({sheet})->volumes.begin()->second, 1);
  engine.setSheets({});
  EXPECT_EQ(now()->views, nullptr);
}

// How many holes there are like the one a note points at, with the copies of a pattern.
TEST(PartView, CountsHoles) {
  const auto d = std::make_shared<doc::Document>();
  const auto edit = [&](auto f) {
    d->begin("edit");
    f();
    d->commit();
  };
  EntityId body = 0, sheet = 0, view = 0, hole = 0, row = 0, note = 0, points = 0;
  edit([&] {
    body = doc::addBox(*d, doc::BoxShape{0, 0, 0, 60, 40, 20});
    points = d->create("sketch");
    for (const double x : {10.0, 20.0}) {
      const EntityId p = d->create("point");
      d->set(p, "owner", doc::Ref{points});
      d->set(p, "position", doc::Point{x, 10});
    }
    hole = d->create("hole");
    d->set(hole, "sketch", doc::Ref{points});
    d->set(hole, "body", doc::Ref{body});
    d->set(hole, "reverse", true);
    d->set(hole, "kind", std::string("counterbore"));
    row = d->create("pattern");
    d->set(row, "body", doc::Ref{body});
    d->set(row, "steps", doc::Refs{hole});
    d->set(row, "axis", std::string("y"));
    d->set(row, "count", int64_t(2));
    sheet = d->create("sheet");
    view = d->create("view");
    d->set(view, "owner", doc::Ref{sheet});
    d->set(view, "axes", doc::Numbers{1, 0, 0, 0, 1, 0});
  });
  Engine engine(d);
  engine.setSheets({sheet});
  const auto now = [&] {
    EXPECT_TRUE(engine.waitIdle(std::chrono::seconds(20)));
    return engine.state();
  };
  ASSERT_EQ(now()->step(row)->message, "");
  // Any edge or face of one of them will do, also of its copy.
  std::vector<doc::ShapeRef> of;
  const auto& solid = *now()->bodies.at(body);
  for (int i = 1; i <= solid.faces().Extent(); ++i) {
    const auto ref = solid.refer(solid.faces()(i), body);
    const auto steps = doc::stepsNamedIn(ref.name);
    if (std::find(steps.begin(), steps.end(), hole) != steps.end()) of.push_back(ref);
  }
  ASSERT_GE(of.size(), 12u);
  for (const auto& ref : of) {
    edit([&] {
      if (!note) note = d->create("leader");
      d->set(note, "owner", doc::Ref{sheet});
      d->set(note, "view", doc::Ref{view});
      d->set(note, "note", std::string("hole"));
      d->set(note, "shapes", doc::Shapes{ref});
    });
    const auto& holes = now()->views->holes;
    ASSERT_TRUE(holes.contains(note)) << ref.name;
    EXPECT_EQ(holes.at(note), 4) << ref.name;
  }
  // Without the copies, a note at an original counts two, and one at a copy is lost.
  edit([&] { d->set(row, "suppressed", true); });
  std::set<int> counts;
  for (const auto& ref : of) {
    edit([&] { d->set(note, "shapes", doc::Shapes{ref}); });
    const auto& holes = now()->views->holes;
    counts.insert(holes.contains(note) ? holes.at(note) : 0);
  }
  EXPECT_EQ(counts, (std::set<int>{0, 2}));
  edit([&] { d->set(note, "note", std::string("")); });
  EXPECT_TRUE(now()->views->holes.empty());
}
