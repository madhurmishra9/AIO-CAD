// SPDX-License-Identifier: GPL-3.0-or-later
// From a document's steps to its solids: what is rebuilt, what a failing step does, and the
// engine's thread.
#include <gtest/gtest.h>

#include <atomic>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

#include "document/box.h"
#include "document/document.h"
#include "document/steps.h"
#include "io/aiocad_file.h"
#include "part/engine.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;
using doc::Ref;

namespace {

constexpr double kPi = geom2d::kPi;

// The enclosure of acceptance test 2, as the app would make it.
struct Enclosure {
  std::shared_ptr<doc::Document> d = std::make_shared<doc::Document>();
  Builder builder;
  EntityId wall, body, base, sides[4], block, round, shell, bosses, circles[4], pads, fanSketch, fan;

  EntityId extrude(EntityId sketch, const char* result, double length) {
    const EntityId id = d->create("extrude");
    d->set(id, "sketch", Ref{sketch});
    d->set(id, "body", Ref{body});
    d->set(id, "result", std::string(result));
    d->set(id, "length", length);
    return id;
  }
  EntityId circle(EntityId sketch, double x, double y, double r) {
    const EntityId id = d->create("circle");
    d->set(id, "owner", Ref{sketch});
    d->set(id, "centre", doc::Point{x, y});
    d->set(id, "radius", r);
    return id;
  }
  // The shape at a point of the body as it is now.
  doc::ShapeRef at(TopAbs_ShapeEnum kind, gp_Pnt p) {
    const Solid& s = *now()->bodies.at(body);
    return s.refer(through(s, kind, {p}).at(0), body);
  }
  // Builds what is pending too.
  PartPtr now() {
    std::vector<doc::Entity> all;
    for (EntityId id = 1; id < d->nextId(); ++id) {
      if (const auto e = d->getPending(id)) all.push_back(*e);
    }
    return builder.build(all);
  }
  Enclosure() {
    d->begin("enclosure");
    wall = d->create("variable", "wall");
    d->set(wall, "expression", std::string("2 mm"));
    body = d->create("body");
    base = d->create("sketch");
    const doc::Point p[] = {{0, 0}, {120, 0}, {120, 80}, {0, 80}};
    for (int i = 0; i < 4; ++i) {
      sides[i] = d->create("line");
      d->set(sides[i], "owner", Ref{base});
      d->set(sides[i], "start", p[i]);
      d->set(sides[i], "end", p[(i + 1) % 4]);
    }
    block = extrude(base, "new", 40);
    const doc::Shapes corners{at(TopAbs_EDGE, {0, 0, 5}), at(TopAbs_EDGE, {120, 0, 5}), at(TopAbs_EDGE, {120, 80, 5}),
                              at(TopAbs_EDGE, {0, 80, 5})};
    round = d->create("fillet");
    d->set(round, "body", Ref{body});
    d->set(round, "edges", corners);
    d->set(round, "radius", 6.0);
    const auto top = at(TopAbs_FACE, {60, 40, 40});
    shell = d->create("shell");
    d->set(shell, "body", Ref{body});
    d->set(shell, "faces", doc::Shapes{top});
    d->setExpression(shell, "thickness", "wall");
    d->commit();
    d->begin("bosses");
    const auto floor = at(TopAbs_FACE, {60, 40, 2});
    bosses = d->create("sketch");
    d->set(bosses, "plane", std::string("face"));
    d->set(bosses, "face", doc::Shapes{floor});
    const doc::Point c[] = {{12, 12}, {108, 12}, {108, 68}, {12, 68}};
    for (int i = 0; i < 4; ++i) circles[i] = circle(bosses, c[i].x, c[i].y, 4);
    pads = extrude(bosses, "add", 10);
    fanSketch = d->create("sketch");
    circle(fanSketch, 60, 40, 15);
    fan = extrude(fanSketch, "cut", 1);
    d->set(fan, "extent", std::string("through"));
    d->commit();
  }
  double volume(const PartPtr& p) const { return volumeOf(p->bodies.at(body)->shape()); }
  static double expected(double t) {
    const double q = std::max(0.0, 6 - t), k = 4 - kPi;
    return (9600 - k * 36) * 40 - ((120 - 2 * t) * (80 - 2 * t) - k * q * q) * (40 - t) + 4 * kPi * 16 * 10 - kPi * 225 * t;
  }
  void change(EntityId id, const char* prop, doc::Value v) {
    d->begin("change");
    d->set(id, prop, std::move(v));
    d->commit();
  }
  static void allBuilt(const PartPtr& p) {
    for (const auto& s : p->steps) EXPECT_EQ(s.status, StepState::Built) << s.type << " " << s.id << ": " << s.message;
  }
};

}  // namespace

TEST(Build, AcceptanceEnclosure) {
  Enclosure e;
  const PartPtr p = e.now();
  Enclosure::allBuilt(p);
  EXPECT_NEAR(e.volume(p), Enclosure::expected(2), 1e-3);
  // One number, and everything follows.
  for (const char* wall : {"3 mm", "6 mm", "7.5 mm", "2 mm"}) {
    e.change(e.wall, "expression", std::string(wall));
    const PartPtr q = e.now();
    Enclosure::allBuilt(q);
    EXPECT_NEAR(e.volume(q), Enclosure::expected(std::atof(wall)), 1e-3) << wall;
    EXPECT_NEAR(q->step(e.bosses)->sketch->frame.at({0, 0}).Z(), std::atof(wall), 1e-9);
  }
}

TEST(Build, OnlyWhatChangedIsRebuilt) {
  Enclosure e;
  const PartPtr first = e.now();
  e.now();
  EXPECT_EQ(e.builder.ran(), 0u);
  e.change(e.wall, "expression", std::string("3 mm"));
  e.now();
  // Shell; the sketch on its floor with pads and their joining; the fan's tool and cut.
  EXPECT_EQ(e.builder.ran(), 6u);
  e.d->undo();
  EXPECT_EQ(e.now()->bodies.at(e.body), first->bodies.at(e.body));  // the very same solid
  EXPECT_EQ(e.builder.ran(), 0u);
  e.d->redo();
  e.now();
  EXPECT_EQ(e.builder.ran(), 0u);
  e.d->undo();
  e.change(e.pads, "length", 12.0);
  e.now();
  EXPECT_EQ(e.builder.ran(), 4u);
  e.d->begin("rename and hide");
  e.d->rename(e.block, "Block");
  e.d->set(e.base, "visible", false);
  e.d->set(e.body, "colour", doc::Colour{0xFF0000FF});
  e.d->commit();
  e.now();
  EXPECT_EQ(e.builder.ran(), 0u);
}

TEST(Build, AFailingStepIsSkippedAndExplained) {
  Enclosure e;
  e.change(e.round, "radius", 70.0);  // each fits, but not next to another
  EXPECT_EQ(e.now()->step(e.round)->message, "the edges can't be rounded by 70 mm together, only one by one");
  e.change(e.round, "radius", 85.0);
  const PartPtr p = e.now();
  const StepState* s = p->step(e.round);
  EXPECT_EQ(s->status, StepState::Failed);
  EXPECT_EQ(s->message, "4 of the 4 edges can't be rounded by 85 mm");
  EXPECT_EQ(s->property, "edges");
  EXPECT_EQ(s->bad, (std::vector<size_t>{0, 1, 2, 3}));
  EXPECT_EQ(s->before, s->after);
  for (const auto& x : p->steps) EXPECT_EQ(x.status, x.id == e.round ? StepState::Failed : StepState::Built) << x.message;
  EXPECT_NEAR(e.volume(p), 9600 * 40 - 116 * 76 * 38 + 4 * kPi * 160 - kPi * 450, 1e-3);
  e.d->undo();
  e.d->undo();
  Enclosure::allBuilt(e.now());

  // The sketch comes open.
  e.change(e.sides[1], "end", doc::Point{120, 70});
  const PartPtr open = e.now();
  EXPECT_EQ(open->step(e.block)->message, "the sketch's outline is open at 2 places");
  EXPECT_EQ(open->step(e.base)->sketch->areas.openEnds.size(), 2u);
  EXPECT_EQ(open->step(e.round)->message, "its body has no solid yet");
  EXPECT_EQ(open->step(e.bosses)->message, "the body it is drawn on isn't there yet");
  EXPECT_EQ(open->step(e.pads)->message, "its sketch isn't there: it comes later, failed or is suppressed");
  EXPECT_TRUE(open->bodies.empty());
  e.d->undo();

  // A side goes, and with it two of the rounded corners.
  e.d->begin("cut a corner");
  e.d->remove(e.sides[1]);
  const EntityId a = e.d->create("line"), b = e.d->create("line");
  e.d->set(a, "owner", Ref{e.base});
  e.d->set(b, "owner", Ref{e.base});
  e.d->set(a, "start", doc::Point{120, 0});
  e.d->set(a, "end", doc::Point{130, 40});
  e.d->set(b, "start", doc::Point{130, 40});
  e.d->set(b, "end", doc::Point{120, 80});
  e.d->commit();
  const PartPtr q = e.now();
  EXPECT_EQ(q->step(e.round)->message, "2 of its 4 edges no longer exist");
  EXPECT_EQ(q->step(e.round)->bad, (std::vector<size_t>{1, 2}));
}

TEST(Build, RollbackSuppressReorderDelete) {
  Enclosure e;
  e.now();
  doc::steps::rollTo(*e.d, e.shell);
  PartPtr p = e.now();
  EXPECT_EQ(p->step(e.round)->status, StepState::Built);
  EXPECT_EQ(p->step(e.shell)->status, StepState::NotReached);
  EXPECT_NEAR(e.volume(p), (9600 - (4 - kPi) * 36) * 40, 1e-3);
  doc::steps::rollTo(*e.d, 0);
  e.now();
  EXPECT_EQ(e.builder.ran(), 0u);
  e.change(e.shell, "suppressed", true);
  p = e.now();
  EXPECT_EQ(p->step(e.shell)->status, StepState::Suppressed);
  EXPECT_EQ(p->step(e.bosses)->message, "its face no longer exists");  // the floor
  EXPECT_EQ(p->step(e.fan)->status, StepState::Built);
  e.d->undo();
  // The fan first: another order, the same solid.
  doc::steps::move(*e.d, e.fanSketch, e.bosses);
  doc::steps::move(*e.d, e.fan, e.bosses);
  p = e.now();
  Enclosure::allBuilt(p);
  EXPECT_NEAR(e.volume(p), Enclosure::expected(2), 1e-3);
  doc::steps::remove(*e.d, {e.fanSketch});
  p = e.now();
  Enclosure::allBuilt(p);
  EXPECT_NEAR(e.volume(p), Enclosure::expected(2) + kPi * 450, 1e-3);
}

TEST(Build, TwoBodiesAndATurnedOne) {
  Enclosure e;
  e.d->begin("lid");
  const EntityId lid = e.d->create("body"), s = e.d->create("sketch");
  e.circle(s, 200, 0, 10);
  const EntityId axis = e.d->create("line");
  e.d->set(axis, "owner", Ref{s});
  e.d->set(axis, "start", doc::Point{230, 0});
  e.d->set(axis, "end", doc::Point{230, 50});
  e.d->set(axis, "construction", true);
  const EntityId ring = e.d->create("revolve");
  e.d->set(ring, "sketch", Ref{s});
  e.d->set(ring, "body", Ref{lid});
  e.d->set(ring, "axis", std::string("line"));
  e.d->set(ring, "axis_line", Ref{axis});
  e.d->commit();
  PartPtr p = e.now();
  ASSERT_EQ(p->bodies.size(), 2u);
  EXPECT_NEAR(volumeOf(p->bodies.at(lid)->shape()), 2 * kPi * 30 * kPi * 100, 1e-3);
  // Moved into the enclosure and cut out of it: the ring stays or goes.
  const double apart = e.volume(p);
  e.d->begin("combine");
  e.d->set(s, "x", -170.0);
  e.d->set(s, "y", 40.0);
  const EntityId c = e.d->create("combine");
  e.d->set(c, "body", Ref{e.body});
  e.d->set(c, "tool", Ref{lid});
  e.d->set(c, "result", std::string("cut"));
  e.d->commit();
  p = e.now();
  Enclosure::allBuilt(p);
  EXPECT_LT(e.volume(p), apart);
  EXPECT_EQ(p->bodies.size(), 1u);
  e.change(c, "keep_tool", true);
  EXPECT_EQ(e.now()->bodies.size(), 2u);
}

TEST(Engine, FollowsTheDocument) {
  Enclosure e;
  Engine engine(e.d);
  std::atomic<int> told{0};
  engine.addListener([&](const PartPtr&) { ++told; });
  ASSERT_TRUE(engine.waitIdle(std::chrono::seconds(60)));
  EXPECT_NEAR(e.volume(engine.state()), Enclosure::expected(2), 1e-3);
  // Edits faster than it can build: only the last one counts, and it isn't kept waiting by the others.
  for (int i = 0; i < 40; ++i) {
    e.change(e.wall, "expression", std::to_string(2 + 0.05 * i) + " mm");
    if (i % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  ASSERT_TRUE(engine.waitIdle(std::chrono::seconds(60)));
  EXPECT_NEAR(e.volume(engine.state()), Enclosure::expected(3.95), 1e-3);
  EXPECT_EQ(engine.state()->revision, e.d->revision());
  EXPECT_GE(told, 1);
  // What isn't about the part doesn't wake it.
  const PartPtr before = engine.state();
  e.d->begin("draw");
  e.d->create("line");
  e.d->commit();
  EXPECT_FALSE(engine.busy());
  EXPECT_EQ(engine.state(), before);
}

TEST(Engine, StopsInTheMiddle) {
  for (int i = 0; i < 6; ++i) {
    Enclosure e;
    Engine engine(e.d);
    std::this_thread::sleep_for(std::chrono::milliseconds(i * 10));
  }
  // And a document without a part needs no thread.
  Engine none(std::make_shared<doc::Document>());
  EXPECT_FALSE(none.busy());
  EXPECT_TRUE(none.state()->steps.empty());
}

TEST(Build, BoxesOfOldFiles) {
  // As M1 to M4 wrote them, one with formulas.
  const auto box = [](int id, const char* name, const char* more) {
    return R"({"id":)" + std::to_string(id) + R"(,"type":"box","name":")" + name +
           R"(","props":{"width":{"number":30},"depth":{"number":20},"height":{"number":10},"x":{"number":5},)"
           R"("y":{"number":-7},"z":{"number":3},"layer":{"ref":2},"colour":{"colour":"#D03020FF"}})" + more + "}";
  };
  doc::Document empty;
  std::string text = io::documentJson(empty.snapshotForSave());
  const std::string variable =
      R"({"id":3,"type":"variable","name":"w","props":{"expression":{"string":"30 mm"},"value":{"number":30},"length":{"int":1},"angle":{"int":0}}})";
  text.insert(text.find("]"), "," + variable + "," + box(4, "Plain", "") + "," + box(5, "Tied", R"(,"exprs":{"width":"w","z":"w / 10"})"));
  text.replace(text.find("\"next_id\":3"), 11, "\"next_id\":9");
  auto d = io::documentFromJson(text, 4);
  EXPECT_EQ(d->get(4)->type, "body");
  EXPECT_EQ(d->get(4)->name, "Plain");
  EXPECT_EQ(std::get<doc::Colour>(d->get(5)->props.at("colour")).rgba, 0xD03020FFu);
  Builder builder;
  const auto cornersOf = [&](EntityId body) {
    const PartPtr p = builder.build(d->snapshot());
    Enclosure::allBuilt(p);
    Bnd_Box b;
    BRepBndLib::AddOptimal(p->bodies.at(body)->shape(), b, false, false);
    return std::pair(b.CornerMin(), b.CornerMax());
  };
  for (EntityId body : {4, 5}) {
    EXPECT_LT(cornersOf(body).first.Distance({5, -7, 3}), 1e-6);
    EXPECT_LT(cornersOf(body).second.Distance({35, 13, 13}), 1e-6);
  }
  // Its numbers can still be changed, and formulas still count.
  d->begin("wider");
  d->set(3, "expression", std::string("50 mm"));
  d->commit();
  EXPECT_LT(cornersOf(5).first.Distance({5, -7, 5}), 1e-6);
  EXPECT_LT(cornersOf(5).second.Distance({55, 13, 15}), 1e-6);
  // The Box tool makes the same.
  d->begin("another");
  const EntityId more = doc::addBox(*d, {5, -7, 3, 30, 20, 10}, "New");
  d->commit();
  EXPECT_LT(cornersOf(more).second.Distance({35, 13, 13}), 1e-6);
  EXPECT_THROW(doc::addBox(*d, {0, 0, 0, 0, 1, 1}), Error);
}
