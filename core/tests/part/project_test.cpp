// SPDX-License-Identifier: GPL-3.0-or-later
// Edges of the part in a sketch: which curves they become, and that they follow the part.
#include <gtest/gtest.h>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <Geom_BezierCurve.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>

#include "document/box.h"
#include "document/constraints.h"
#include "document/edit.h"
#include "document/geometry.h"
#include "document/steps.h"
#include "part/describe.h"
#include "part/engine.h"
#include "part/project.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;
using doc::Ref;

namespace {

constexpr double kPi = geom2d::kPi;

// How far the projections of points on the edge are from the curve, and its ends from the edge's.
double off(const TopoDS_Edge& e, const Frame& f, const geom2d::Curve& c) {
  const BRepAdaptor_Curve a(e);
  double worst = 0;
  for (int i = 0; i <= 40; ++i) {
    const gp_Pnt p = a.Value(a.FirstParameter() + (a.LastParameter() - a.FirstParameter()) * i / 40);
    const gp_XYZ d = p.XYZ() - f.axes.Location().XYZ();
    const Vec2 q{d.Dot(f.axes.XDirection().XYZ()), d.Dot(f.axes.YDirection().XYZ())};
    worst = std::max(worst, geom2d::closest(c, q).distance);
  }
  return worst;
}

const gp_Dir kTilts[] = {{0, 0, 1}, {0, 0, -1}, {0.3, 0.2, 1}, {0.3, 0.2, -1}, {1, 0.4, 0.1}, {-1, 2, 0.5}};

TEST(Project, CirclesAndArcsSeenFromAnywhere) {
  const Frame f{gp_Ax3(gp_Pnt(3, -4, 5), gp_Dir(0, 0, 1), gp_Dir(1, 1, 0))};
  for (const gp_Dir& n : kTilts) {
    const gp_Circ k(gp_Ax2(gp_Pnt(10, 20, 30), n), 7);
    const TopoDS_Edge whole = BRepBuilderAPI_MakeEdge(k);
    const auto c = projected(whole, f);
    ASSERT_TRUE(c);
    EXPECT_LT(off(whole, f, *c), 1e-9);
    EXPECT_TRUE(geom2d::closed(*c));
    EXPECT_EQ(doc::curveTypeOf(*c), std::fabs(n.Z()) > 0.999 ? "circle" : "ellipse");
    for (double from : {0.0, 1.0, 2.5, 5.0}) {
      for (double turn : {0.3, 2.0, 4.0}) {
        const TopoDS_Edge part = BRepBuilderAPI_MakeEdge(k, from, from + turn);
        const auto a = projected(part, f);
        ASSERT_TRUE(a);
        EXPECT_LT(off(part, f, *a), 1e-9);
        EXPECT_FALSE(geom2d::closed(*a));
        // It covers no more than the edge does.
        const auto back = geom2d::tessellate(*a, 0.001);
        double length = 0, want = 0;
        for (size_t i = 0; i + 1 < back.size(); ++i) length += geom2d::dist(back[i], back[i + 1]);
        const BRepAdaptor_Curve e(part);
        for (int i = 0; i < 2000; ++i) {
          const gp_Vec v(e.Value(from + turn * i / 2000), e.Value(from + turn * (i + 1) / 2000));
          want += std::hypot(v.Dot(gp_Vec(f.axes.XDirection())), v.Dot(gp_Vec(f.axes.YDirection())));
        }
        EXPECT_NEAR(length, want, 0.05);
      }
    }
  }
}

TEST(Project, FromTheSideACircleIsALine) {
  const gp_Circ k(gp_Ax2(gp_Pnt(10, 20, 30), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0)), 7);
  auto c = projected(BRepBuilderAPI_MakeEdge(k), level(0));
  ASSERT_TRUE(c && std::holds_alternative<geom2d::Line>(*c));
  EXPECT_NEAR(geom2d::length(*c), 14, 1e-9);
  // A quarter from the right end, and a bit around it.
  c = projected(BRepBuilderAPI_MakeEdge(k, 0, kPi / 2), level(0));
  ASSERT_TRUE(c);
  EXPECT_NEAR(geom2d::length(*c), 7, 1e-9);
  c = projected(BRepBuilderAPI_MakeEdge(k, -0.5, 0.5), level(0));
  ASSERT_TRUE(c);
  EXPECT_NEAR(geom2d::length(*c), 7 * (1 - std::cos(0.5)), 1e-9);
}

TEST(Project, LinesEllipsesAndSplines) {
  EXPECT_FALSE(projected(BRepBuilderAPI_MakeEdge(gp_Pnt(1, 2, 0), gp_Pnt(1, 2, 9)), level(0)));  // only a point
  const TopoDS_Edge line = BRepBuilderAPI_MakeEdge(gp_Pnt(1, 2, 0), gp_Pnt(4, 6, 9));
  EXPECT_NEAR(geom2d::length(*projected(line, level(0))), 5, 1e-12);
  // An ellipse that looks like a circle from here.
  const double tilt = std::acos(0.5);
  const TopoDS_Edge round = BRepBuilderAPI_MakeEdge(gp_Elips(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(std::sin(tilt), 0, std::cos(tilt)), gp_Dir(std::cos(tilt), 0, -std::sin(tilt))), 10, 5));
  const auto c = projected(round, level(0));
  ASSERT_TRUE(c);
  EXPECT_EQ(doc::curveTypeOf(*c), "circle");
  TColgp_Array1OfPnt poles(1, 4);
  poles(1) = {0, 0, 0}, poles(2) = {5, 9, 3}, poles(3) = {12, -4, 8}, poles(4) = {20, 3, 1};
  for (const gp_Dir& n : kTilts) {
    const Frame f{gp_Ax3(gp_Pnt(1, 2, 3), n)};
    const TopoDS_Edge e = BRepBuilderAPI_MakeEdge(new Geom_BezierCurve(poles), 0.2, 0.9);
    const auto s = projected(e, f);
    ASSERT_TRUE(s);
    EXPECT_EQ(doc::curveTypeOf(*s), "spline");
    EXPECT_LT(off(e, f, *s), 1e-6);
  }
}

// A 100 x 60 x 20 box, and a sketch on its top.
struct OnTop {
  std::shared_ptr<doc::Document> d = std::make_shared<doc::Document>();
  Engine engine{d};
  EntityId body, base = 0, outline = 0, width = 0, block = 0, sketch;

  PartPtr now() {
    EXPECT_TRUE(engine.waitIdle(std::chrono::seconds(30)));
    return engine.state();
  }
  doc::ShapeRef at(TopAbs_ShapeEnum kind, gp_Pnt p) {
    const auto s = now()->bodies.at(body);
    return s->refer(through(*s, kind, {p}).at(0), body);
  }
  double num(EntityId id, const char* p) { return std::get<double>(d->get(id)->props.at(p)); }
  doc::Point pt(EntityId id, const char* p) { return std::get<doc::Point>(d->get(id)->props.at(p)); }
  void set(EntityId id, const char* p, doc::Value v) {
    d->begin("edit");
    d->set(id, p, std::move(v));
    d->commit();
  }
  EntityId add(const char* type, std::vector<std::pair<const char*, doc::Value>> props) {
    d->begin(type);
    const EntityId id = d->create(type);
    for (auto& [p, v] : props) d->set(id, p, std::move(v));
    d->commit();
    return id;
  }
  OnTop() {
    body = doc::addBox(*d, {0, 0, 0, 100, 60, 20}, "Box");
    base = d->list("sketch").at(0);
    outline = d->list("polyline").at(0);
    width = d->list("dimension").at(0);
    block = d->list("extrude").at(0);
    sketch = add("sketch", {{"plane", std::string("face")}, {"face", doc::Shapes{at(TopAbs_FACE, {50, 30, 20})}}});
    now();
  }
};

TEST(Project, CurvesFollowTheirEdgesAndTheRestFollowsThem) {
  OnTop t;
  const doc::ShapeRef right = t.at(TopAbs_EDGE, {100, 30, 20});
  const auto curves = project(*t.d, *t.now(), t.sketch, {right});
  ASSERT_EQ(curves.size(), 1u);
  EXPECT_EQ(t.d->get(curves[0])->type, "line");
  EXPECT_NEAR(t.pt(curves[0], "start").x, 100, 1e-9);
  EXPECT_TRUE(project(*t.d, *t.now(), t.sketch, {right}).empty());  // it has it already
  // The whole face: three more.
  EXPECT_EQ(project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_FACE, {50, 30, 20})}).size(), 3u);

  // A circle kept 15 from the projected edge, and a dimension that shows it.
  const EntityId hole = t.add("circle", {{"owner", Ref{t.sketch}}, {"centre", doc::Point{85, 30}}, {"radius", 5.0}});
  const EntityId gap = t.add("dimension", {{"owner", Ref{t.sketch}}, {"kind", std::string("linear")},
                                           {"points", doc::Points{{85, 30, 0}, {100, 0, 0}, {90, 40, 0}}},
                                           {"anchors", doc::Anchors{{hole, "centre"}, {curves[0], "start"}}},
                                           {"driving", true}, {"length", 15.0}});
  const EntityId cut = t.add("extrude", {{"sketch", Ref{t.sketch}}, {"body", Ref{t.body}}, {"result", std::string("cut")},
                                         {"extent", std::string("through")}, {"reverse", true},
                                         {"areas", doc::Shapes{}}});
  t.now();
  const std::string undo = t.d->undoLabel();
  t.set(t.width, "length", 140.0);
  auto p = t.now();
  EXPECT_TRUE(p->followed.empty());  // stored by now
  EXPECT_NEAR(t.pt(curves[0], "start").x, 140, 1e-9);
  EXPECT_NEAR(t.pt(hole, "centre").x, 125, 1e-6);
  EXPECT_NEAR(std::get<doc::Points>(t.d->get(gap)->props.at("points"))[0].x, 125, 1e-6);
  EXPECT_EQ(p->step(t.sketch)->message, "");
  EXPECT_EQ(p->step(cut)->status, StepState::Built) << p->step(cut)->message;
  EXPECT_TRUE(t.d->dirty());

  // One undo step takes it all back, and nothing follows again.
  EXPECT_EQ(t.d->undoLabel(), "edit");
  t.d->undo();
  EXPECT_EQ(t.d->undoLabel(), undo);
  EXPECT_NEAR(t.pt(curves[0], "start").x, 100, 1e-9);
  EXPECT_NEAR(t.pt(hole, "centre").x, 85, 1e-9);
  uint64_t revision = t.d->revision();
  t.now();
  EXPECT_EQ(t.d->revision(), revision);
  t.d->redo();
  EXPECT_NEAR(t.pt(hole, "centre").x, 125, 1e-6);
  revision = t.d->revision();
  t.now();
  EXPECT_EQ(t.d->revision(), revision);
}

TEST(Project, AProjectedCurveIsHeldInPlace) {
  OnTop t;
  const EntityId c = project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_EDGE, {100, 30, 20})}).at(0);
  EXPECT_THROW(t.set(c, "start", doc::Point{90, 0}), Error);
  // Without its projection it is a line like any other.
  t.d->begin("free");
  t.d->remove(t.d->list("projection").at(0));
  t.d->commit();
  t.set(c, "start", doc::Point{90, 0});
  t.now();
  EXPECT_NEAR(t.pt(c, "start").x, 90, 1e-12);
  // Deleting the curve deletes the projection.
  const EntityId k = project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_EDGE, {0, 30, 20})}).at(0);
  t.d->begin("delete");
  t.d->remove(k);
  t.d->commit();
  EXPECT_TRUE(t.d->list("projection").empty());
}

TEST(Project, WaitsForAnOpenTransaction) {
  OnTop t;
  const EntityId c = project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_EDGE, {100, 30, 20})}).at(0);
  t.now();
  // An edit starts right after the one that moves the edge.
  t.set(t.width, "length", 130.0);
  t.d->begin("other");
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  t.d->abort();
  t.now();
  EXPECT_NEAR(t.pt(c, "start").x, 130, 1e-9);
}

TEST(Project, WhatIsLostOrCannotFollowStays) {
  OnTop t;
  const EntityId c = project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_EDGE, {100, 30, 20})}).at(0);
  // A line pinned between the projected edge and a fixed point can't follow it.
  const EntityId l = t.add("line", {{"owner", Ref{t.sketch}}, {"start", doc::Point{0, 0}}, {"end", doc::Point{100, 0}}});
  const EntityId fixed = t.add("constraint", {{"kind", std::string("fixed")}, {"anchors", doc::Anchors{{l, ""}}}});
  t.add("constraint", {{"kind", std::string("coincident")}, {"anchors", doc::Anchors{{l, "end"}, {c, "start"}}}});
  t.set(t.width, "length", 130.0);
  auto p = t.now();
  EXPECT_NE(p->step(t.sketch)->message.find("can't follow"), std::string::npos) << p->step(t.sketch)->message;
  EXPECT_EQ(p->step(t.sketch)->status, StepState::Built);
  EXPECT_NEAR(t.pt(c, "start").x, 100, 1e-9);
  t.d->begin("free");
  t.d->remove(fixed);
  t.d->commit();
  p = t.now();
  EXPECT_EQ(p->step(t.sketch)->message, "");
  EXPECT_NEAR(t.pt(c, "start").x, 130, 1e-9);
  EXPECT_NEAR(t.pt(l, "end").x, 130, 1e-6);

  // Its edge goes: a chamfer before the sketch takes it.
  const EntityId f = t.add("chamfer", {{"body", Ref{t.body}}, {"edges", doc::Shapes{t.at(TopAbs_EDGE, {130, 30, 20})}}, {"distance", 3.0}});
  doc::steps::move(*t.d, f, t.sketch);
  p = t.now();
  EXPECT_EQ(p->step(f)->status, StepState::Built) << p->step(f)->message;
  EXPECT_NE(p->step(t.sketch)->message.find("no longer exists"), std::string::npos) << p->step(t.sketch)->message;
  EXPECT_NEAR(t.pt(c, "start").x, 130, 1e-9);
}

TEST(Project, KnowsWhatComesBeforeTheSketch) {
  OnTop t;
  const EntityId c = project(*t.d, *t.now(), t.sketch, {t.at(TopAbs_EDGE, {100, 30, 20})}).at(0);
  EXPECT_GT(c, 0u);
  // The sketch uses the box now, so it can't go before it.
  EXPECT_THROW(doc::steps::move(*t.d, t.sketch, t.block), Error);
  // What is added after the sketch isn't there to be projected, nor shown behind it.
  const EntityId later = t.add("fillet", {{"body", Ref{t.body}}, {"edges", doc::Shapes{t.at(TopAbs_EDGE, {0, 0, 10})}}, {"radius", 5.0}});
  const auto p = t.now();
  ASSERT_EQ(p->step(later)->status, StepState::Built) << p->step(later)->message;
  const auto made = p->bodies.at(t.body);
  for (const auto& [face, names] : std::vector<std::pair<TopoDS_Shape, int>>{{through(*made, TopAbs_FACE, {gp_Pnt(5 - 5 * std::sqrt(0.5), 5 - 5 * std::sqrt(0.5), 10)}).at(0), 0}}) {
    EXPECT_THROW(project(*t.d, *p, t.sketch, {made->refer(face, t.body)}), Error);
  }
  t.engine.setSketch(t.sketch);
  const auto q = t.now();
  EXPECT_EQ(q->sketch, t.sketch);
  EXPECT_EQ(q->behind.at(t.body)->faces.size(), 6u);
  EXPECT_EQ(q->meshes.at(t.body)->faces.size(), 7u);
  t.engine.setSketch(0);
  EXPECT_TRUE(t.now()->behind.empty());
}

TEST(Describe, FacesAndEdges) {
  OnTop t;  // a box from the origin, 100 long and 20 high
  t.add("fillet", {{"body", Ref{t.body}}, {"edges", doc::Shapes{t.at(TopAbs_EDGE, {0, 0, 10})}}, {"radius", 5.0}});
  const auto p = t.now();
  const Solid& s = *p->bodies.at(t.body);
  const auto at = [&](TopAbs_ShapeEnum kind, gp_Pnt q) { return describe(*p, s.refer(through(s, kind, {q}).at(0), t.body)); };
  const auto is = [](const gp_Pnt& a, double x, double y, double z) { return a.Distance(gp_Pnt(x, y, z)) < 1e-9; };
  // Flat faces: their directions lead out of the solid.
  const ShapeInfo top = at(TopAbs_FACE, {50, 30, 20}), bottom = at(TopAbs_FACE, {50, 30, 0}), right = at(TopAbs_FACE, {100, 30, 10});
  EXPECT_EQ(top.type, "plane");
  EXPECT_NEAR(top.direction.Z(), 1, 1e-12);
  EXPECT_NEAR(top.point.Z(), 20, 1e-9);
  EXPECT_NEAR(top.point.X(), 50, 1e-9);
  EXPECT_NEAR(bottom.direction.Z(), -1, 1e-12);
  EXPECT_NEAR(right.direction.X(), 1, 1e-12);
  // The rounding, its arc, and a straight edge.
  const double c = 5 - 5 * std::sqrt(0.5);
  const ShapeInfo round = at(TopAbs_FACE, {c, c, 10}), arc = at(TopAbs_EDGE, {c, c, 20}), edge = at(TopAbs_EDGE, {100, 0, 5});
  EXPECT_EQ(round.type, "cylinder");
  EXPECT_NEAR(round.radius, 5, 1e-9);
  EXPECT_NEAR(std::fabs(round.direction.Z()), 1, 1e-12);
  EXPECT_EQ(arc.type, "circle");
  EXPECT_NEAR(arc.radius, 5, 1e-9);
  EXPECT_TRUE(is(arc.point, 5, 5, 20));
  EXPECT_EQ(edge.type, "line");
  EXPECT_TRUE(is(edge.point, 100, 0, 10));
  EXPECT_NEAR(std::fabs(edge.direction.Z()), 1, 1e-12);
  EXPECT_THROW(describe(*p, {"face", t.body, "nothing"}), Error);
  EXPECT_THROW(describe(*p, {"area", t.sketch, ""}), Error);
}

TEST(Describe, HandlesAreWhereTheSizeShows) {
  OnTop t;  // a box from the origin, 100 long and 20 high; the sketch on its top
  const doc::ShapeRef edge = t.at(TopAbs_EDGE, {0, 0, 10}), side = t.at(TopAbs_FACE, {100, 30, 10});
  const EntityId fillet = t.add("fillet", {{"body", Ref{t.body}}, {"edges", doc::Shapes{edge}}, {"radius", 5.0}});
  t.add("circle", {{"owner", Ref{t.sketch}}, {"centre", doc::Point{50, 25}}, {"radius", 5.0}});
  const EntityId line = t.add("line", {{"owner", Ref{t.sketch}}, {"construction", true}, {"start", doc::Point{0, 5}}, {"end", doc::Point{90, 5}}});
  const EntityId pin = t.add("extrude", {{"sketch", Ref{t.sketch}}, {"body", Ref{t.body}}, {"result", std::string("add")}, {"length", 30.0}});
  const auto handle = [&](EntityId id, std::map<std::string, doc::Value> props = {}) {
    for (auto& [p, v] : props) t.set(id, p.c_str(), v);
    return handleOf(*t.now(), *t.d->get(id));
  };
  const auto away = [](const gp_Pnt& a, double x, double y, double z) { return a.Distance(gp_Pnt(x, y, z)); };
  const auto tip = [](const Handle& h, double value) { return h.point.Translated(gp_Vec(h.direction) * (value * h.scale)); };

  // An extrusion: over the middle of its outline, at its end.
  const Handle up = handle(pin);
  EXPECT_EQ(up.kind, "length");
  EXPECT_EQ(up.property, "length");
  EXPECT_LT(away(tip(up, 30), 50, 25, 50), 1e-6);
  EXPECT_LT(away(tip(handle(pin, {{"reverse", true}}), 30), 50, 25, -10), 1e-6);
  EXPECT_LT(away(tip(handle(pin, {{"reverse", false}, {"extent", std::string("symmetric")}}), 30), 50, 25, 35), 1e-6);
  EXPECT_EQ(handle(pin, {{"extent", std::string("through")}}).kind, "");

  // An edge: from its middle, out of the solid. An opened face: into it.
  const Handle round = handle(fillet);
  EXPECT_EQ(round.property, "radius");
  EXPECT_LT(away(round.point, 0, 0, 10), 1e-6);
  EXPECT_NEAR(round.direction.X(), -std::sqrt(0.5), 1e-9);
  EXPECT_NEAR(round.direction.Y(), -std::sqrt(0.5), 1e-9);
  const EntityId shell = t.add("shell", {{"body", Ref{t.body}}, {"faces", doc::Shapes{side}}, {"thickness", 2.0}});
  const Handle wall = handle(shell);
  EXPECT_EQ(wall.property, "thickness");
  EXPECT_NEAR(wall.direction.X(), -1, 1e-9);
  EXPECT_NEAR(wall.point.X(), 100, 1e-9);

  // A revolve: turned by its angle, the middle of the outline is on the end.
  const EntityId body = t.add("body", {});
  const EntityId turn = t.add("revolve", {{"sketch", Ref{t.sketch}}, {"body", Ref{body}}, {"axis", std::string("line")},
                                          {"axis_line", Ref{line}}, {"angle", 90.0}});
  for (const bool reverse : {false, true}) {
    for (const bool symmetric : {false, true}) {
      const Handle h = handle(turn, {{"reverse", reverse}, {"symmetric", symmetric}});
      EXPECT_EQ(h.kind, "angle");
      const gp_Pnt end = h.point.Rotated(gp_Ax1(h.axis, h.direction), kPi / 2 * h.scale);
      const Solid& s = *t.now()->bodies.at(body);
      EXPECT_EQ(through(s, TopAbs_FACE, {end}).size(), 1u) << reverse << symmetric;
    }
  }
  // What it works on is gone.
  EXPECT_EQ(handle(turn, {{"areas", doc::Shapes{{"area", t.sketch, "99+", "", {}}}}}).kind, "");
}

TEST(Project, TrimmingInASketchCutsAtItsOwnCurvesOnly) {
  OnTop t;
  const auto line = [&](EntityId owner, double x0, double y0, double x1, double y1) {
    return t.add("line", {{"owner", Ref{owner}}, {"start", doc::Point{x0, y0}}, {"end", doc::Point{x1, y1}}});
  };
  const EntityId l = line(t.sketch, 0, 10, 90, 10);
  line(t.sketch, 50, 0, 50, 20);
  line(0, 70, 0, 70, 20);  // in the drawing, not in the sketch
  const auto cuts = doc::edit::edges(*t.d, {}, l);
  ASSERT_EQ(cuts.size(), 1u);
  EXPECT_NEAR(geom2d::start(cuts[0]).x, 50, 1e-12);
}

}  // namespace
