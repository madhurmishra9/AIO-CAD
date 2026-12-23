// SPDX-License-Identifier: GPL-3.0-or-later
// What the app shows about constraints: degrees of freedom, free geometry, glyphs, and the
// constraints that fit a selection.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <nlohmann/json.hpp>

#include "document/rule_state.h"
#include "document/suggest.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::testing;

namespace {

using Ids = std::set<EntityId>;

std::string kinds(const std::vector<Suggestion>& s) {
  std::string out;
  for (const auto& x : s) out += (out.empty() ? "" : " ") + x.kind;
  return out;
}
const Suggestion& of(const std::vector<Suggestion>& s, const std::string& kind) {
  return *std::find_if(s.begin(), s.end(), [&](const auto& x) { return x.kind == kind; });
}

}  // namespace

TEST(RuleState, CountsWhatIsFree) {
  Drawing d;
  RuleStates states;
  const EntityId l = d.line({0, 0}, {100, 0}), other = d.line({0, 50}, {100, 50});
  EXPECT_EQ(states.analyse(d.d).groups, 0u);  // nothing without constraints is counted
  d.rule("horizontal", {{l, ""}});
  auto s = states.analyse(d.d);
  EXPECT_EQ(s.revision, d.d.revision());
  EXPECT_EQ(s.dof, 3);
  EXPECT_EQ(s.free, Ids{l});
  EXPECT_FALSE(s.free.count(other));
  ASSERT_EQ(s.glyphs.size(), 1u);
  EXPECT_EQ(s.glyphs[0].at, (Vec2{50, 0}));
  // One fixed end: the unused other end still counts.
  Drawing e;
  const EntityId m = e.line({0, 0}, {100, 0});
  e.rule("fixed", {{m, "start"}});
  EXPECT_EQ(states.analyse(e.d).dof, 2);

  Box b;
  s = states.analyse(b.d);
  EXPECT_EQ(s.dof, 0);
  EXPECT_EQ(s.full, (Ids{b.bottom, b.right, b.top, b.left}));
  EXPECT_EQ(std::count_if(s.glyphs.begin(), s.glyphs.end(),
                          [&](const auto& g) { return g.kind == "driving" && g.rule == b.width; }), 1);
  EXPECT_TRUE(s.redundant.empty());
  EXPECT_TRUE(s.conflict.empty());
  b.edit([&] { b.d.remove(b.width); });
  s = states.analyse(b.d);
  EXPECT_EQ(s.dof, 1);
  EXPECT_EQ(s.free, (Ids{b.bottom, b.right, b.top}));  // the left side can't move
  EXPECT_EQ(s.full, Ids{b.left});
}

TEST(RuleState, CountsAWholePolyline) {
  Drawing d;
  RuleStates states;
  const EntityId p = d.polyline({{0, 0, 0}, {50, 0, 0.5}, {50, 30, 0}, {0, 30, 0}}, true);
  d.rule("horizontal", {{p, "s0"}});
  EXPECT_EQ(states.analyse(d.d).dof, 8 + 1 - 1);  // four corners and an arc's bulge
  d.rule("fixed", {{p, ""}});
  const auto s = states.analyse(d.d);
  EXPECT_EQ(s.dof, 0);
  EXPECT_EQ(s.full, Ids{p});
}

TEST(RuleState, NamesRedundantAndBrokenConstraints) {
  Box b;
  RuleStates states;
  const EntityId again = b.rule("parallel", {{b.top, ""}, {b.bottom, ""}});
  auto s = states.analyse(b.d);
  ASSERT_EQ(s.redundant.size(), 1u);
  EXPECT_EQ(s.redundant[0].rule, again);
  EXPECT_EQ(s.redundant[0].impliedBy.size(), 2u);
  b.edit([&] { b.d.remove(again); });
  // Opposite sides of a rectangle are equal, though the gradient of that is zero.
  const EntityId equal = b.rule("equal", {{b.top, ""}, {b.bottom, ""}});
  s = states.analyse(b.d);
  ASSERT_EQ(s.redundant.size(), 1u);
  EXPECT_EQ(s.redundant[0].rule, equal);
  EXPECT_GE(s.redundant[0].impliedBy.size(), 4u);
  EXPECT_EQ(s.dof, 0);
  b.edit([&] { b.d.remove(equal); });

  // A file made elsewhere, whose geometry doesn't fit its constraints.
  auto all = b.d.snapshot();
  for (auto& e : all) {
    if (e.id == b.top) e.props["end"] = Point{0, 95};
  }
  const auto bad = Document::fromEntities(all, b.d.nextId());
  s = states.analyse(*bad);
  EXPECT_TRUE(s.conflict.count(b.top));
  EXPECT_FALSE(s.conflict.count(b.right));
  EXPECT_FALSE(s.broken.empty());
  EXPECT_TRUE(s.free.empty());
}

TEST(RuleState, OnlyChangedGroupsAreWorkedOutAgain) {
  Drawing d;
  RuleStates states;
  std::vector<EntityId> lines;
  d.edit([&] {
    for (int i = 0; i < 400; ++i) {
      const EntityId l = d.d.create("line");
      d.d.set(l, "start", Point{0, double(i)});
      d.d.set(l, "end", Point{10, double(i)});
      const EntityId c = d.d.create("constraint");
      d.d.set(c, "kind", std::string("horizontal"));
      d.d.set(c, "anchors", Anchors{{l, ""}});
      lines.push_back(l);
    }
  });
  EXPECT_EQ(states.analyse(d.d).dof, 1200);
  d.rule("fixed", {{lines[7], "start"}});
  const auto s = states.analyse(d.d);
  EXPECT_EQ(s.dof, 1198);
  EXPECT_EQ(s.groups, 400u);
  const auto json = nlohmann::json::parse(toJson(s));
  EXPECT_EQ(json["dof"], 1198);
  EXPECT_EQ(json["free"].size(), 400u);
  EXPECT_EQ(json["glyphs"].size(), 401u);
  EXPECT_EQ(json["glyphs"][0][1], "horizontal");
  EXPECT_THROW(states.analyse(Box().d, [] { return true; }), Error);
}

TEST(RuleState, GlyphsOfTangentAndConcentric) {
  Drawing d;
  RuleStates states;
  const EntityId l = d.line({0, 0}, {100, 0}), c = d.circle({30, 20}, 20), in = d.circle({30, 20}, 8);
  d.rule("tangent", {{l, ""}, {c, ""}});
  d.rule("concentric", {{c, ""}, {in, ""}});
  d.rule("equal", {{l, ""}, {d.line({0, 90}, {100, 90}), ""}});
  const auto s = states.analyse(d.d);
  ASSERT_EQ(s.glyphs.size(), 4u);
  for (const auto& g : s.glyphs) {
    if (g.kind == "tangent") EXPECT_NEAR(geom2d::norm(g.at - Vec2{30, 0}), 0, 1e-6);
    if (g.kind == "concentric") EXPECT_NEAR(geom2d::norm(g.at - Vec2{30, 20}), 0, 1e-6);
  }
}

TEST(SuggestRules, FitTheSelection) {
  Drawing d;
  EntityId p = 0, q = 0;
  const EntityId a = d.line({0, 0}, {100, 2}), b = d.line({101, 3}, {100, 60}), third = d.line({0, 90}, {80, 90});
  const EntityId c = d.circle({30, 20}, 20), c2 = d.circle({90, 90}, 10);
  const EntityId poly = d.polyline({{0, 0, 0}, {50, 0, 0}, {50, 30, 0}}, false);
  d.edit([&] {
    p = d.d.create("point"), q = d.d.create("point");
    d.d.set(q, "position", Point{5, 5});
  });
  EXPECT_EQ(kinds(suggestRules(d.d, {a})), "horizontal vertical fixed");
  const auto two = suggestRules(d.d, {a, b});
  EXPECT_EQ(kinds(two), "coincident parallel perpendicular equal horizontal vertical fixed");
  EXPECT_EQ(of(two, "coincident").each[0], (Anchors{{a, "end"}, {b, "start"}}));
  EXPECT_EQ(of(suggestRules(d.d, {a, b, third}), "parallel").each.size(), 2u);
  EXPECT_EQ(kinds(suggestRules(d.d, {a, c})), "tangent fixed");
  EXPECT_EQ(kinds(suggestRules(d.d, {c, c2})), "tangent concentric equal fixed");
  EXPECT_EQ(kinds(suggestRules(d.d, {a, p})), "coincident point_on_curve midpoint fixed");
  EXPECT_EQ(of(suggestRules(d.d, {a, p}), "point_on_curve").each[0], (Anchors{{p, ""}, {a, ""}}));
  EXPECT_EQ(kinds(suggestRules(d.d, {p, q})), "coincident horizontal vertical fixed");
  EXPECT_EQ(of(suggestRules(d.d, {p, a, q}), "symmetric").each[0], (Anchors{{p, ""}, {q, ""}, {a, ""}}));
  EXPECT_EQ(kinds(suggestRules(d.d, {poly})), "fixed");
  EXPECT_TRUE(suggestRules(d.d, {}).empty());
  EXPECT_TRUE(suggestRules(d.d, {a, kDefaultLayer}).empty());
  // Every suggestion is one the document accepts.
  for (const auto& ids : std::vector<std::vector<EntityId>>{{a}, {a, b}, {a, b, third}, {a, c}, {c, c2}, {a, p}, {p, q}, {p, a, q}, {poly}, {poly, a}}) {
    for (const auto& s : suggestRules(d.d, ids)) {
      const auto rev = d.d.revision();
      EXPECT_NO_THROW(d.edit([&] {
        for (const auto& as : s.each) {
          const EntityId r = d.d.create("constraint");
          d.d.set(r, "kind", s.kind);
          d.d.set(r, "anchors", as);
        }
      })) << s.kind << " on #" << ids[0] << " and " << ids.size() - 1 << " more";
      if (d.d.revision() != rev) d.d.undo();
    }
  }
  // What is there already isn't offered.
  d.rule("parallel", {{b, ""}, {a, ""}});
  EXPECT_EQ(kinds(suggestRules(d.d, {a, b})), "coincident perpendicular equal horizontal vertical fixed");
}

TEST(SuggestRules, ALineTurnsInsteadOfShrinking) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0}), b = d.line({100, 0}, {150, 5});
  d.rule("coincident", {{a, "end"}, {b, "start"}});
  d.rule("vertical", {{a, ""}});
  EXPECT_NEAR(geom2d::norm(d.at(a, "end") - d.at(a, "start")), 100, 1e-6);
  d.check();
  const EntityId c = d.line({200, 0}, {260, 80});
  d.rule("horizontal", {{c, ""}});
  EXPECT_NEAR(geom2d::norm(d.at(c, "end") - Vec2{280, 40}), 0, 1e-6);
  EXPECT_NEAR(geom2d::norm(d.at(c, "start") - Vec2{180, 40}), 0, 1e-6);
}

TEST(SuggestRules, NearestPart) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 0}), c = d.circle({30, 20}, 20);
  const EntityId p = d.polyline({{0, 0, 0}, {50, 0, 0}, {50, 30, 0}}, false);
  EXPECT_EQ(nearestPart(d.d, l, {90, 3}, false), "end");
  EXPECT_EQ(nearestPart(d.d, l, {52, 3}, false), "mid");
  EXPECT_EQ(nearestPart(d.d, l, {90, 3}, true), "");
  EXPECT_EQ(nearestPart(d.d, c, {50, 20}, false), "centre");
  EXPECT_EQ(nearestPart(d.d, p, {49, 28}, false), "v2");
  EXPECT_EQ(nearestPart(d.d, p, {51, 15}, true), "s1");
  EXPECT_THROW(nearestPart(d.d, kDefaultLayer, {0, 0}, false), Error);
}

// An ordinary drawing pays nothing for constraints: with nothing attached there is nothing to copy.
TEST(RuleState, ALargeDrawingWithoutConstraints) {
  Document d;
  d.begin("draw");
  for (int i = 0; i < 50000; ++i) d.set(d.create("line"), "end", Point{double(i), 1});
  d.commit();
  RuleStates states;
  const auto t0 = std::chrono::steady_clock::now();
  const RuleState s = states.analyse(d);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("[ benchmark ] constraint state of 50,000 plain lines: %.2f ms\n", ms);
  EXPECT_EQ(s.revision, d.revision());
  EXPECT_EQ(s.groups, 0u);
  EXPECT_TRUE(s.glyphs.empty());
}
