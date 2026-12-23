// SPDX-License-Identifier: GPL-3.0-or-later
// Finding constraints in geometry that nearly keeps them.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "document/infer.h"
#include "document/rule_state.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::doc;
using namespace aiocad::testing;

namespace {

std::map<std::string, int> count(const std::vector<NewRule>& rules) {
  std::map<std::string, int> out;
  for (const auto& r : rules) ++out[r.kind];
  return out;
}

// Adds what was found as the app does; every one must hold, and none may be redundant.
void addAll(Drawing& d, const std::vector<NewRule>& rules) {
  d.edit([&] {
    for (const auto& r : rules) {
      const EntityId id = d.d.create("constraint");
      d.d.set(id, "kind", r.kind);
      d.d.set(id, "anchors", r.anchors);
    }
  });
  d.check();
  const RuleState s = RuleStates().analyse(d.d);
  EXPECT_TRUE(s.redundant.empty());
  EXPECT_TRUE(s.broken.empty());
}

std::vector<NewRule> infer(Drawing& d, InferOptions o = {}) {
  std::vector<EntityId> ids;
  for (const Entity& e : d.d.snapshot()) ids.push_back(e.id);  // others are left out
  return inferRules(d.d, ids, o);
}

}  // namespace

TEST(Infer, ARoughRectangleBecomesOne) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0.3}), b = d.line({100.2, 0}, {100, 60});
  const EntityId c = d.line({100, 60.1}, {0.1, 60}), e = d.line({0, 60}, {0, 0.2});
  const auto found = infer(d);
  // Eight unknown values less four corners: 8 left; four directions leave position and size.
  EXPECT_EQ(count(found), (std::map<std::string, int>{{"coincident", 4}, {"horizontal", 2}, {"vertical", 2}}));
  addAll(d, found);
  EXPECT_EQ(RuleStates().analyse(d.d).dof, 4);
  EXPECT_LT(dist(d.at(a, "end"), d.at(b, "start")), 1e-6);
  EXPECT_NEAR(d.at(c, "start").y, d.at(c, "end").y, 1e-6);
  EXPECT_NEAR(d.at(e, "start").x, d.at(e, "end").x, 1e-6);
  // Again: nothing more to say.
  EXPECT_TRUE(infer(d).empty());

  // Without the axes: one square corner and two pairs of parallels do the same.
  d.d.undo();
  InferOptions o;
  o.skip = {"horizontal", "vertical"};
  const auto other = infer(d, o);
  EXPECT_EQ(count(other), (std::map<std::string, int>{{"coincident", 4}, {"perpendicular", 1}, {"parallel", 2}}));
  addAll(d, other);
  EXPECT_EQ(RuleStates().analyse(d.d).dof, 5);
}

TEST(Infer, CurvesTouchAndMatch) {
  // A slot, drawn as four objects, with a hole at each end and a line ending on a side.
  Drawing d;
  EntityId right = 0, left = 0;
  d.line({0, 10}, {80, 10});
  d.line({80, -10}, {0, -10});
  d.edit([&] {
    for (EntityId* id : {&right, &left}) {
      *id = d.d.create("arc");
      d.d.set(*id, "radius", 10.0);
      d.d.set(*id, "centre", id == &right ? Point{80, 0} : Point{0, 0});
      d.d.set(*id, "start_angle", id == &right ? -90.0 : 90.0);
      d.d.set(*id, "end_angle", id == &right ? 90.0 : 270.0);
    }
  });
  d.circle({80.1, 0}, 4);
  d.circle({0, 0.1}, 4.1);
  const EntityId stem = d.line({30, 10.1}, {50, 70});
  const auto found = infer(d);
  auto n = count(found);
  EXPECT_EQ(n["coincident"], 4);
  EXPECT_EQ(n["concentric"], 2);
  EXPECT_EQ(n["horizontal"], 2);
  EXPECT_EQ(n["point_on_curve"], 1);
  EXPECT_GE(n["tangent"], 2);
  EXPECT_GE(n["equal"], 1);
  addAll(d, found);
  EXPECT_NEAR(d.at(stem, "start").y, d.at(d.d.list("line")[0], "start").y, 1e-6);
}

TEST(Infer, KeepsWhatIsThereAndRespectsLocks) {
  // Lengths 100 and 100.3 are driven: nearly equal, but they can't be made equal.
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0}), b = d.line({0, 40}, {100.3, 40});
  d.dim("linear", {{a, ""}}, 100, {{0, 0, 0}, {100, 0, 0}, {50, -15, 0}});
  d.dim("linear", {{b, ""}}, 100.3, {{0, 40, 0}, {100.3, 40, 0}, {50, 55, 0}});
  const auto found = infer(d);
  EXPECT_EQ(count(found), (std::map<std::string, int>{{"horizontal", 2}}));
  addAll(d, found);
  EXPECT_NEAR(dist(d.at(b, "start"), d.at(b, "end")), 100.3, 1e-9);
}

TEST(Infer, ToleranceTextAndErrors) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 3}), b = d.line({103, 3}, {150, 80});
  EXPECT_TRUE(infer(d).empty());
  InferOptions o;
  o.distance = 4;
  o.angle = 2;
  const auto found = infer(d, o);
  EXPECT_EQ(rulesText(found), "coincident\t" + std::to_string(a) + ":end " + std::to_string(b) + ":start\nhorizontal\t" +
                                  std::to_string(a) + "\n");
  EXPECT_EQ(parseRules(rulesText(found)), found);
  EXPECT_TRUE(parseRules("").empty());
  EXPECT_THROW(parseRules("equal\tnonsense"), Error);
  o.distance = 0;
  EXPECT_THROW(infer(d, o), Error);
  o = {};
  o.angle = std::nan("");
  EXPECT_THROW(infer(d, o), Error);
  try {
    inferRules(d.d, {a, b}, {}, [] { return true; });
    FAIL();
  } catch (const Error& e) {
    EXPECT_EQ(e.kind(), ErrorKind::Cancelled);
  }
}

TEST(Infer, WhatDrawingImpliesIsAddedOnlyIfItSaysSomething) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0});
  d.rule("horizontal", {{a, ""}});
  d.d.begin("draw");
  const EntityId b = d.d.create("line");
  d.d.set(b, "start", Point{100, 0});
  d.d.set(b, "end", Point{100, 50});
  const std::vector<NewRule> rules = {
      {"coincident", {{b, "start"}, {a, "end"}}},
      {"coincident", {{b, "end"}, {a, "start"}}},  // doesn't hold
      {"vertical", {{b, ""}}},
      {"perpendicular", {{b, ""}, {a, ""}}},   // follows from the others
      {"coincident", {{b, "end"}, {9999, "start"}}},  // names nothing
      {"nonsense", {{b, ""}}},
      {"horizontal", {{a, ""}}},                      // is there already
  };
  EXPECT_EQ(fittingRules(d.d.pendingView(), rules, 1e-6), (std::vector<NewRule>{rules[0], rules[2]}));
  d.d.abort();
}

TEST(Infer, ADrawingFullOfRooms) {
  // 10 by 6 rooms of four separate, slightly inaccurate lines each.
  Drawing d;
  std::mt19937 rng(7);
  const auto off = [&] { return (double(rng() % 2001) - 1000) / 1000 * 0.1; };
  const auto t0 = std::chrono::steady_clock::now();
  d.edit([&] {
    const auto line = [&](double x0, double y0, double x1, double y1) {
      const EntityId id = d.d.create("line");
      d.d.set(id, "start", Point{x0 + off(), y0 + off()});
      d.d.set(id, "end", Point{x1 + off(), y1 + off()});
    };
    for (int i = 0; i < 10; ++i) {
      for (int j = 0; j < 6; ++j) {
        const double x = 50.0 * i, y = 40.0 * j;
        line(x, y, x + 30 + i, y), line(x + 30 + i, y, x + 30 + i, y + 20 + j);
        line(x + 30 + i, y + 20 + j, x, y + 20 + j), line(x, y + 20 + j, x, y);
      }
    }
  });
  const auto t1 = std::chrono::steady_clock::now();
  const auto found = infer(d);
  const auto t2 = std::chrono::steady_clock::now();
  auto n = count(found);
  EXPECT_EQ(n["coincident"], 240);
  EXPECT_EQ(n["horizontal"], 120);
  EXPECT_EQ(n["vertical"], 120);
  addAll(d, found);
  const auto t3 = std::chrono::steady_clock::now();
  const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
  std::printf("  draw %.0f ms, find %zu in %.0f ms, add %.0f ms\n", ms(t0, t1), found.size(), ms(t1, t2), ms(t2, t3));
}
