// SPDX-License-Identifier: GPL-3.0-or-later
// Holes, patterns, mirror images, sweeps, lofts and slanted faces as steps of a document: how they
// follow what they are made from, what is rebuilt, and how they fail.
#include <gtest/gtest.h>

#include <memory>

#include "document/document.h"
#include "document/steps.h"
#include "part/build.h"
#include "part/describe.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;
using doc::Ref;
using doc::Refs;

namespace {
constexpr double kPi = geom2d::kPi;
using Given = std::vector<std::pair<const char*, doc::Value>>;
std::string s(const char* t) { return t; }

struct Work {
  doc::Document d;
  Builder builder;
  EntityId body;
  Work() { body = add("body"); }
  EntityId add(const char* type, Given props = {}) {
    d.begin("add");
    const EntityId id = d.create(type);
    for (auto& [k, v] : props) d.set(id, k, std::move(v));
    d.commit();
    return id;
  }
  void change(EntityId id, Given props) {
    d.begin("change");
    for (auto& [k, v] : props) d.set(id, k, std::move(v));
    d.commit();
  }
  EntityId rect(EntityId sketch, double x0, double y0, double x1, double y1) {
    return add("polyline", {{"owner", Ref{sketch}}, {"closed", true}, {"vertices", doc::Points{{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}}}});
  }
  EntityId circle(EntityId sketch, double x, double y, double r) {
    return add("circle", {{"owner", Ref{sketch}}, {"centre", doc::Point{x, y}}, {"radius", r}});
  }
  EntityId point(EntityId sketch, double x, double y) { return add("point", {{"owner", Ref{sketch}}, {"position", doc::Point{x, y}}}); }
  EntityId extrude(EntityId sketch, const char* result, double length, bool reverse = false) {
    return add("extrude", {{"sketch", Ref{sketch}}, {"body", Ref{body}}, {"result", s(result)}, {"length", length}, {"reverse", reverse}});
  }
  // A plate, 100 × 60 × 10, and a sketch on its top.
  EntityId top() {
    const EntityId base = add("sketch");
    rect(base, 0, 0, 100, 60);
    extrude(base, "new", 10);
    return add("sketch", {{"plane", s("face")}, {"face", doc::Shapes{at(TopAbs_FACE, {50, 30, 10})}}});
  }
  PartPtr now() { return builder.build(d.snapshot()); }
  doc::ShapeRef at(TopAbs_ShapeEnum kind, gp_Pnt p) {
    const Solid& solid = *now()->bodies.at(body);
    return solid.refer(through(solid, kind, {p}).at(0), body);
  }
  double volume() {
    const PartPtr p = now();
    for (const auto& st : p->steps) EXPECT_EQ(st.status, StepState::Built) << st.type << ": " << st.message;
    EXPECT_EQ(p->bodies.at(body)->unnamed(), 0u);
    return volumeOf(p->bodies.at(body)->shape());
  }
  std::string message(EntityId step) { return now()->step(step)->message; }
};
}  // namespace

TEST(Steps, HolesFollowTheirPoints) {
  Work w;
  const EntityId top = w.top(), a = w.point(top, 10, 10);
  w.circle(top, 50, 30, 20);
  w.add("circle", {{"owner", Ref{top}}, {"centre", doc::Point{90, 10}}, {"construction", true}});
  const EntityId hole = w.add("hole", {{"sketch", Ref{top}}, {"body", Ref{w.body}}, {"diameter", 6.0}});
  EXPECT_NEAR(w.volume(), 60000 - 2 * 90 * kPi, 1e-6);
  w.point(top, 90, 50);
  EXPECT_NEAR(w.volume(), 60000 - 3 * 90 * kPi, 1e-6);
  // A thread's name makes no difference to the solid.
  w.now();
  w.change(hole, {{"thread", s("M6")}});
  w.now();
  EXPECT_EQ(w.builder.ran(), 0u);
  // Its edge can be worked on, and stays the same edge.
  const EntityId soft = w.add("chamfer", {{"body", Ref{w.body}}, {"edges", doc::Shapes{w.at(TopAbs_EDGE, {13, 10, 10})}}, {"distance", 1.0}});
  w.change(a, {{"position", doc::Point{20, 40}}});
  w.volume();
  EXPECT_EQ(through(*w.now()->bodies.at(w.body), TopAbs_FACE, {{23.5, 40, 9.5}}).size(), 1u);
  EXPECT_EQ(w.message(soft), "");
}

TEST(Steps, PatternsRepeatWhatStepsDid) {
  Work w;
  const EntityId top = w.top();
  w.rect(top, 5, 5, 15, 15);
  const EntityId rib = w.extrude(top, "add", 8);
  const EntityId drill = w.add("sketch", {{"plane", s("face")}, {"face", doc::Shapes{w.at(TopAbs_FACE, {10, 10, 18})}}});
  w.point(drill, 10, 10);
  const EntityId hole = w.add("hole", {{"sketch", Ref{drill}}, {"body", Ref{w.body}}, {"diameter", 4.0}});
  const double one = 800 - 18 * 4 * kPi;
  EXPECT_NEAR(w.volume(), 60000 + one, 1e-6);
  const EntityId row = w.add("pattern", {{"body", Ref{w.body}}, {"steps", Refs{rib, hole}}, {"count", int64_t(4)}, {"distance", 20.0}});
  EXPECT_NEAR(w.volume(), 60000 + 4 * one, 1e-6);
  w.change(row, {{"count2", int64_t(2)}, {"distance2", 30.0}});
  EXPECT_NEAR(w.volume(), 60000 + 8 * one, 1e-6);
  // The third one's edge is rounded, and stays so when there are fewer or more.
  const EntityId round = w.add("fillet", {{"body", Ref{w.body}}, {"edges", doc::Shapes{w.at(TopAbs_EDGE, {45, 5, 14})}}, {"radius", 2.0}});
  const double less = (4 - kPi) * 8;
  EXPECT_NEAR(w.volume(), 60000 + 8 * one - less, 1e-6);
  w.change(row, {{"count", int64_t(3)}});
  EXPECT_NEAR(w.volume(), 60000 + 6 * one - less, 1e-6);
  w.change(rib, {{"length", 5.0}});
  EXPECT_NEAR(w.volume(), 60000 + 6 * (500 - 15 * 4 * kPi) - less * 5 / 8, 1e-6);
  w.d.undo();
  w.now();
  EXPECT_EQ(w.builder.ran(), 0u);
  // Mirrored with its copies.
  w.change(row, {{"count", int64_t(1)}, {"count2", int64_t(2)}});
  EXPECT_NE(w.message(round), "");
  w.d.undo();
  w.change(row, {{"count", int64_t(2)}, {"count2", int64_t(1)}});
  doc::steps::remove(w.d, {round});
  const EntityId twin = w.add("mirror", {{"body", Ref{w.body}}, {"steps", Refs{rib, hole, row}}, {"plane", s("yz")}, {"offset", 50.0}});
  EXPECT_NEAR(w.volume(), 60000 + 4 * one, 1e-6);
  w.change(rib, {{"suppressed", true}});
  EXPECT_NE(w.message(twin), "");
}

TEST(Steps, WholeBodiesTurnAndMirror) {
  Work w;
  const EntityId base = w.add("sketch");
  w.rect(base, 10, -2, 30, 2);
  w.extrude(base, "new", 5);
  const EntityId turn = w.add("pattern", {{"body", Ref{w.body}}, {"kind", s("circular")}, {"axis", s("z")}, {"count", int64_t(6)}});
  EXPECT_NEAR(w.volume(), 6 * 400, 1e-6);
  w.change(turn, {{"count", int64_t(3)}, {"angle", 90.0}});
  EXPECT_EQ(through(*w.now()->bodies.at(w.body), TopAbs_FACE, {{0, 30, 1}}).size(), 1u);
  EXPECT_NEAR(w.volume(), 3 * 400, 1e-6);
  w.add("mirror", {{"body", Ref{w.body}}, {"plane", s("xy")}});
  EXPECT_NEAR(w.volume(), 6 * 400, 1e-6);
  // About the axis of a round face, and along an edge.
  const EntityId hub = w.add("sketch");
  w.circle(hub, 50, 0, 25);
  w.extrude(hub, "add", 5);
  const auto rim = w.at(TopAbs_FACE, {75, 0, 2});
  const double before = w.volume();
  const EntityId turned = w.add("pattern", {{"body", Ref{w.body}}, {"kind", s("circular")}, {"axis", s("shape")}, {"along", doc::Shapes{rim}}, {"count", int64_t(2)}});
  EXPECT_EQ(through(*w.now()->bodies.at(w.body), TopAbs_FACE, {{97, 0, 4.9}}).size(), 0u);
  EXPECT_GT(w.volume(), before);
  EXPECT_EQ(w.message(turned), "");
}

TEST(Steps, SweepLoftAndDraft) {
  Work w;
  const EntityId outline = w.add("sketch", {{"plane", s("yz")}}), path = w.add("sketch");
  w.circle(outline, 0, 0, 3);
  w.add("polyline", {{"owner", Ref{path}}, {"vertices", doc::Points{{0, 0, 0}, {40, 0, 0.41421356237309503}, {50, 10, 0}, {50, 40, 0}}}});
  const EntityId pipe = w.add("sweep", {{"sketch", Ref{outline}}, {"path", Ref{path}}, {"body", Ref{w.body}}});
  EXPECT_NEAR(w.volume(), 9 * kPi * (70 + 5 * kPi), 1e-2);
  w.change(path, {{"suppressed", true}});
  EXPECT_EQ(w.message(pipe), "its path isn't there: it comes later, failed or is suppressed");
  w.d.undo();
  // A funnel on another body.
  w.body = w.add("body");
  const EntityId low = w.add("sketch"), high = w.add("sketch", {{"offset", 30.0}});
  w.rect(low, -20, -20, 20, 20), w.rect(high, -10, -10, 10, 10);
  w.add("loft", {{"sections", Refs{low, high}}, {"ruled", true}, {"body", Ref{w.body}}});
  EXPECT_NEAR(w.volume(), 10 * (1600 + 800 + 400), 1e-5);
  w.change(high, {{"offset", 60.0}});
  EXPECT_NEAR(w.volume(), 20 * (1600 + 800 + 400), 1e-5);
  // And a box whose sides lean inwards from its floor.
  w.body = w.add("body");
  const EntityId foot = w.add("sketch");
  w.rect(foot, 100, 0, 140, 40);
  w.extrude(foot, "new", 20);
  const doc::Shapes side{w.at(TopAbs_FACE, {100, 20, 10})}, floor{w.at(TopAbs_FACE, {120, 20, 0})};
  const EntityId lean = w.add("draft", {{"body", Ref{w.body}}, {"faces", side}, {"plane", s("face")}, {"neutral", floor}, {"angle", 10.0}});
  EXPECT_NEAR(w.volume(), 32000 - 40 * 20 * 20 * std::tan(kPi / 18) / 2, 1e-5);
  w.change(lean, {{"reverse", true}});
  EXPECT_NEAR(w.volume(), 32000 + 40 * 20 * 20 * std::tan(kPi / 18) / 2, 1e-5);
}

TEST(Steps, SayWhatIsWrong) {
  Work w;
  const EntityId top = w.top();
  const EntityId hole = w.add("hole", {{"sketch", Ref{top}}, {"body", Ref{w.body}}});
  EXPECT_EQ(w.message(hole), "the sketch has no points or circles to drill at");
  w.rect(top, 0, 0, 10, 10);
  const EntityId keep = w.extrude(top, "keep", 5, true);
  const EntityId row = w.add("pattern", {{"body", Ref{w.body}}, {"steps", Refs{keep}}});
  EXPECT_EQ(w.message(row), "a step it repeats isn't there: it comes later, failed, is suppressed or keeps only an overlap");
  w.change(keep, {{"result", s("cut")}});
  EXPECT_EQ(w.message(row), "");
  w.change(row, {{"distance", 1000.0}});
  EXPECT_EQ(w.message(row), "there is nothing to cut: no copy reaches the body");
  w.change(row, {{"distance", 20.0}, {"count2", int64_t(2)}, {"axis2", s("x")}});
  EXPECT_EQ(w.message(row), "its two directions are the same");
}

TEST(Steps, HandlesOfHolesAndPatterns) {
  Work w;
  const EntityId top = w.top();
  w.point(top, 10, 20);
  const EntityId hole = w.add("hole", {{"sketch", Ref{top}}, {"body", Ref{w.body}}, {"diameter", 6.0}});
  const auto handle = [&](EntityId id) { return handleOf(*w.now(), *w.d.get(id)); };
  EXPECT_EQ(handle(hole).kind, "");  // through
  w.change(hole, {{"extent", s("depth")}, {"depth", 4.0}});
  Handle h = handle(hole);
  EXPECT_EQ(h.property, "depth");
  EXPECT_LT(h.point.Distance(gp_Pnt(10, 20, 10)), 1e-9);
  EXPECT_NEAR(h.direction.Z(), -1, 1e-12);

  const EntityId row = w.add("pattern", {{"body", Ref{w.body}}, {"steps", Refs{hole}}, {"count", int64_t{3}}, {"distance", 25.0}});
  h = handle(row);
  EXPECT_EQ(h.property, "distance");
  EXPECT_NEAR(h.direction.X(), 1, 1e-12);
  EXPECT_NEAR(h.point.X(), 10, 1e-6);
  EXPECT_NEAR(h.point.Y(), 20, 1e-6);
  w.change(row, {{"axis", s("shape")}, {"along", doc::Shapes{w.at(TopAbs_EDGE, {0, 30, 0})}}, {"count", int64_t{2}}});
  EXPECT_NEAR(std::fabs(handle(row).direction.Y()), 1, 1e-12);
  w.change(row, {{"kind", s("circular")}, {"axis", s("z")}, {"angle", 40.0}, {"reverse", true}});
  h = handle(row);
  EXPECT_EQ(h.kind, "angle");
  EXPECT_NEAR(h.direction.Z(), -1, 1e-12);
  w.change(row, {{"angle", 360.0}});
  EXPECT_EQ(handle(row).kind, "");
}
