// SPDX-License-Identifier: GPL-3.0-or-later
// The list of steps of a part: order, rollback bar, deletion (ADR-021).
#include <gtest/gtest.h>

#include "document/document.h"
#include "document/shapes.h"
#include "document/steps.h"
#include "error.h"

using namespace aiocad;
using namespace aiocad::doc;
using Ids = std::vector<EntityId>;

namespace {
// Two bodies. A: plate, boss on it, its foot rounded. B: a pin of its own.
struct Tree {
  Document d;
  EntityId a, b, plateSketch, plate, bossSketch, boss, round, pinSketch, pin, curve;
  Tree() {
    d.begin("part");
    a = d.create("body"), b = d.create("body");
    const auto extrude = [&](EntityId sketch, EntityId body, const char* result) {
      const EntityId id = d.create("extrude");
      d.set(id, "sketch", Ref{sketch});
      d.set(id, "body", Ref{body});
      d.set(id, "result", std::string(result));
      return id;
    };
    plateSketch = d.create("sketch");
    curve = d.create("circle");
    d.set(curve, "owner", Ref{plateSketch});
    plate = extrude(plateSketch, a, "new");
    bossSketch = d.create("sketch");
    d.set(bossSketch, "plane", std::string("face"));
    d.set(bossSketch, "face", Shapes{{"face", a, std::to_string(plate) + "/end", {}, {}}});
    boss = extrude(bossSketch, a, "add");
    round = d.create("fillet");
    d.set(round, "body", Ref{a});
    d.set(round, "edges", Shapes{{"edge", a, std::to_string(plate) + "/end&" + std::to_string(boss) + "/99", {}, {}}});
    pinSketch = d.create("sketch");
    pin = extrude(pinSketch, b, "new");
    d.commit();
  }
  Ids order() const { return steps::inOrder(d); }
  EntityId bar() const { return std::get<Ref>(d.get(kDocumentEntity)->props.at("rollback")).id; }
  std::string move(EntityId step, EntityId before) {
    try {
      steps::move(d, step, before);
    } catch (const Error& e) {
      return e.what();
    }
    return "";
  }
};
}  // namespace

TEST(Steps, NewOnesGoLastOrBeforeTheBar) {
  Tree t;
  EXPECT_EQ(t.order(), (Ids{t.plateSketch, t.plate, t.bossSketch, t.boss, t.round, t.pinSketch, t.pin}));
  steps::rollTo(t.d, t.round);
  Ids extra;
  for (int i = 0; i < 3; ++i) {
    t.d.begin("sketch");
    extra.push_back(t.d.create("sketch"));
    t.d.commit();
  }
  EXPECT_EQ(t.order(), (Ids{t.plateSketch, t.plate, t.bossSketch, t.boss, extra[0], extra[1], extra[2], t.round, t.pinSketch, t.pin}));
  steps::rollTo(t.d, t.plateSketch);
  t.d.begin("sketch");
  const EntityId first = t.d.create("sketch");
  t.d.commit();
  EXPECT_EQ(t.order().front(), first);
  t.d.undo();
  t.d.undo();
  EXPECT_EQ(t.bar(), t.round);
}

TEST(Steps, Move) {
  Tree t;
  EXPECT_EQ(t.move(t.pinSketch, t.plateSketch), "");
  EXPECT_EQ(t.move(t.pin, t.plateSketch), "");
  EXPECT_EQ(t.order(), (Ids{t.pinSketch, t.pin, t.plateSketch, t.plate, t.bossSketch, t.boss, t.round}));
  EXPECT_EQ(t.move(t.pin, 0), "");
  EXPECT_EQ(t.order().back(), t.pin);
  t.d.undo();
  // What it uses must come first: its sketch, the body's first step, the makers of its edge.
  EXPECT_EQ(t.move(t.plate, t.plateSketch), "Extrude 1 uses Sketch 1, which would come after it");
  EXPECT_EQ(t.move(t.round, t.boss), "Fillet 1 uses Extrude 2, which would come after it");
  EXPECT_EQ(t.move(t.plateSketch, 0), "Extrude 1 uses Sketch 1, which would come after it");
  EXPECT_EQ(t.move(t.bossSketch, t.plate), "Sketch 2 uses Extrude 1, which would come after it");
  EXPECT_EQ(steps::uses(t.d, t.round), (Ids{t.plate, t.boss}));
  // Again and again into the same gap, until there is no number left between its neighbours.
  t.d.begin("sketch");
  const EntityId free = t.d.create("sketch");
  t.d.commit();
  for (int i = 0; i < 200; ++i) {
    const Ids o = t.order();
    ASSERT_EQ(t.move(free, i % 2 ? t.plateSketch : t.plate), "");
    ASSERT_NE(t.order(), o);
  }
}

TEST(Steps, DeletingTakesWhatCantStayAlong) {
  Tree t;
  EXPECT_EQ(steps::goWith(t.d, {t.round}), Ids{t.round});
  EXPECT_EQ(steps::goWith(t.d, {t.boss}), Ids{t.boss});  // the rounding can be given another edge
  EXPECT_EQ(steps::goWith(t.d, {t.bossSketch}), (Ids{t.bossSketch, t.boss}));
  EXPECT_EQ(steps::goWith(t.d, {t.plateSketch}), (Ids{t.plateSketch, t.plate, t.bossSketch, t.boss, t.round}));
  steps::rollTo(t.d, t.boss);
  const size_t before = t.d.size();
  steps::remove(t.d, {t.boss});
  EXPECT_EQ(t.bar(), t.round);  // on to the next one
  EXPECT_EQ(t.d.size(), before - 1);
  steps::remove(t.d, {t.plateSketch});
  EXPECT_EQ(t.bar(), t.pinSketch);
  EXPECT_FALSE(t.d.get(t.a) || t.d.get(t.curve));
  EXPECT_EQ(t.order(), (Ids{t.pinSketch, t.pin}));
  steps::remove(t.d, {t.pinSketch, t.pin});
  EXPECT_EQ(t.bar(), kNoEntity);
  EXPECT_FALSE(t.d.get(t.b));
  for (int i = 0; i < 4; ++i) t.d.undo();
  EXPECT_EQ(t.d.size(), before);
  EXPECT_EQ(t.bar(), kNoEntity);
}

TEST(Steps, DeletingABodyTakesWhatMadeIt) {
  Tree t;
  Document& d = t.d;
  // The pin's sketch is also used on the plate, so it stays.
  d.begin("share");
  const EntityId hole = d.create("extrude");
  d.set(hole, "sketch", Ref{t.pinSketch});
  d.set(hole, "body", Ref{t.a});
  d.set(hole, "result", std::string("cut"));
  d.commit();
  steps::removeBody(d, t.b);
  EXPECT_FALSE(d.get(t.b));
  EXPECT_FALSE(d.get(t.pin));
  EXPECT_TRUE(d.get(t.pinSketch));
  EXPECT_TRUE(d.get(hole));
  // The plate goes with its sketches and their curves, the shared one now too. One undo step.
  steps::removeBody(d, t.a);
  EXPECT_TRUE(steps::inOrder(d).empty());
  EXPECT_FALSE(d.get(t.a));
  EXPECT_FALSE(d.get(t.curve));
  d.undo();
  EXPECT_TRUE(d.get(t.a));
  EXPECT_TRUE(d.get(t.curve));
  EXPECT_EQ(steps::inOrder(d).size(), 7u);
  // One that nothing makes, and what isn't a body.
  d.begin("empty");
  const EntityId empty = d.create("body");
  d.commit();
  steps::removeBody(d, empty);
  EXPECT_FALSE(d.get(empty));
  EXPECT_THROW(steps::removeBody(d, t.plate), Error);
}

TEST(Steps, NamesTellTheirSteps) {
  EXPECT_EQ(stepsNamedIn("7/12"), Ids{7});
  EXPECT_EQ(stepsNamedIn("7/12:s2&15/end"), (Ids{7, 15}));
  EXPECT_EQ(stepsNamedIn("9<7/1&8<3/start>>"), (Ids{3, 7, 8, 9}));
  EXPECT_EQ(stepsNamedIn("22#0011aabb"), Ids{22});
  EXPECT_EQ(stepsNamedIn("4?"), Ids{4});
  EXPECT_TRUE(stepsNamedIn("").empty());
  EXPECT_TRUE(stepsNamedIn("99999999999999999999999999/1").empty());
}
