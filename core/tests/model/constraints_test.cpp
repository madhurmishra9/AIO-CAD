// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints in documents (ADR-020): solving on commit, driving dimensions, variables, refusals,
// and attached dimensions following their geometry.
#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <random>
#include <thread>

#include "document/constraints.h"
#include "document/document.h"
#include "document/edit.h"
#include "document/geometry.h"
#include "document/measure.h"
#include "error.h"

using namespace aiocad;
using namespace aiocad::doc;
using geom2d::Vec2;

namespace {

struct Drawing {
  Document d;

  template <class F>
  void edit(F&& f, bool strict = false) {
    d.begin("edit");
    try {
      if (strict) d.strictRules();
      f();
    } catch (...) {
      d.abort();
      throw;
    }
    d.commit();
  }
  EntityId line(Vec2 a, Vec2 b) {
    EntityId id = 0;
    edit([&] {
      id = d.create("line");
      d.set(id, "start", pointOf(a));
      d.set(id, "end", pointOf(b));
    });
    return id;
  }
  EntityId circle(Vec2 c, double r) {
    EntityId id = 0;
    edit([&] {
      id = d.create("circle");
      d.set(id, "centre", pointOf(c));
      d.set(id, "radius", r);
    });
    return id;
  }
  EntityId polyline(Points v, bool closed) {
    EntityId id = 0;
    edit([&] {
      id = d.create("polyline");
      d.set(id, "vertices", std::move(v));
      d.set(id, "closed", closed);
    });
    return id;
  }
  EntityId rule(const char* kind, Anchors a, bool strict = false) {
    EntityId id = 0;
    edit(
        [&] {
          id = d.create("constraint");
          d.set(id, "kind", std::string(kind));
          d.set(id, "anchors", std::move(a));
        },
        strict);
    return id;
  }
  EntityId dim(const char* kind, Anchors a, double value, Points p = {}, bool strict = false, double rotation = 0) {
    EntityId id = 0;
    edit(
        [&] {
          id = d.create("dimension");
          d.set(id, "kind", std::string(kind));
          if (!p.empty()) d.set(id, "points", std::move(p));
          d.set(id, "rotation", rotation);
          d.set(id, "anchors", std::move(a));
          d.set(id, "driving", true);
          d.set(id, std::string(kind) == "angular" ? "angle" : "length", value);
        },
        strict);
    return id;
  }
  void set(EntityId id, const char* prop, Value v) {
    edit([&] { d.set(id, prop, std::move(v)); });
  }
  Vec2 at(EntityId id, const char* part) const { return *anchorPoint(*d.get(id), *parsePart(part)); }
  double num(EntityId id, const char* prop) const { return std::get<double>(d.get(id)->props.at(prop)); }

  // Every rule in the document holds.
  void check() const {
    const auto all = d.snapshot();
    std::map<EntityId, const Entity*> m;
    for (const auto& e : all) m[e.id] = &e;
    const RuleView v{[&](EntityId id) { return m.count(id) ? m.at(id) : nullptr; }, {}};
    std::vector<EntityId> rules;
    for (const auto& e : all) {
      if (e.props.count("anchors") && isRule(e)) rules.push_back(e.id);
    }
    const RuleSketch sk(rules, v);
    for (size_t i = 0; i < sk.sketch().rules.size(); ++i) {
      EXPECT_TRUE(solver::holds(sk.sketch(), sk.sketch().rules[i]))
          << "#" << sk.owners()[i] << " is off by " << solver::residual(sk.sketch(), sk.sketch().rules[i]);
    }
    EXPECT_TRUE(solver::holds(sk.sketch()));
  }
};

struct Refusal {
  ErrorKind kind = ErrorKind::Internal;
  std::string what;
  std::vector<EntityId> rules;
};
template <class F>
Refusal refusal(Drawing& d, F&& f) {
  const auto before = d.d.snapshot();
  try {
    f();
  } catch (const Error& e) {
    EXPECT_EQ(d.d.snapshot(), before);  // nothing changed
    EXPECT_FALSE(d.d.inTransaction());
    return {e.kind(), e.what(), d.d.ruleErrors()};
  }
  ADD_FAILURE() << "it wasn't refused";
  return {};
}

// A rectangle of four lines, joined, square, with its corner fixed at the origin.
struct Box : Drawing {
  EntityId bottom, right, top, left, width, height;
  Box() {
    bottom = line({0, 0}, {120, 0});
    right = line({120, 0}, {120, 80});
    top = line({120, 80}, {0, 80});
    left = line({0, 80}, {0, 0});
    rule("coincident", {{bottom, "end"}, {right, "start"}});
    rule("coincident", {{right, "end"}, {top, "start"}});
    rule("coincident", {{top, "end"}, {left, "start"}});
    rule("coincident", {{left, "end"}, {bottom, "start"}});
    rule("horizontal", {{bottom, ""}});
    rule("horizontal", {{top, ""}});
    rule("vertical", {{left, ""}});
    rule("vertical", {{right, ""}});
    rule("fixed", {{bottom, "start"}});
    width = dim("linear", {{bottom, ""}}, 120, {{0, 0, 0}, {120, 0, 0}, {60, -15, 0}});
    height = dim("linear", {{right, ""}}, 80, {{120, 0, 0}, {120, 80, 0}, {135, 40, 0}}, false, 90);
  }
};

}  // namespace

TEST(Constraints, AddingOneMovesTheGeometry) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 8});
  const size_t undo = d.d.revision();
  d.rule("horizontal", {{l, ""}});
  EXPECT_NEAR(d.at(l, "start").y, d.at(l, "end").y, 1e-9);
  d.check();
  EXPECT_EQ(d.d.revision(), undo + 1);
  d.d.undo();  // the constraint and the move are one step
  EXPECT_TRUE(d.d.list("constraint").empty());
  EXPECT_EQ(d.at(l, "end"), (Vec2{100, 8}));
}

TEST(Constraints, ADimensionDrives) {
  Box b;
  b.check();
  b.set(b.width, "length", 200.0);
  EXPECT_NEAR(b.at(b.right, "end").x, 200, 1e-9);
  EXPECT_NEAR(b.at(b.right, "end").y, 80, 1e-9);
  EXPECT_EQ(b.at(b.bottom, "start"), (Vec2{0, 0}));
  b.check();
  // The dimension follows: its line keeps its distance and stays in the middle.
  const Points p = std::get<Points>(b.d.get(b.width)->props.at("points"));
  EXPECT_NEAR(p[1].x, 200, 1e-9);
  EXPECT_NEAR(p[2].x, 100, 1e-9);
  EXPECT_NEAR(p[2].y, -15, 1e-9);
  EXPECT_NEAR(measure(*b.d.get(b.width)), 200, 1e-9);
  b.d.undo();
  EXPECT_EQ(b.at(b.right, "end"), (Vec2{120, 80}));
  EXPECT_EQ(std::get<Points>(b.d.get(b.width)->props.at("points"))[1].x, 120);
  b.d.redo();
  EXPECT_NEAR(b.at(b.top, "start").x, 200, 1e-9);
}

TEST(Constraints, AVariableDrivesManyInOneStep) {
  Box b;
  EntityId v = 0;
  b.edit([&] {
    v = b.d.create("variable", "margin");
    b.d.set(v, "expression", std::string("10"));
  });
  const EntityId hole1 = b.circle({11, 12}, 4), hole2 = b.circle({108, 70}, 4);
  const auto margin = [&](EntityId line, EntityId hole) {
    b.edit([&] {
      const EntityId id = b.d.create("dimension");
      b.d.set(id, "anchors", Anchors{{hole, "centre"}, {line, ""}});
      b.d.set(id, "driving", true);
      b.d.setExpression(id, "length", "margin");
    });
  };
  margin(b.left, hole1);
  margin(b.bottom, hole1);
  margin(b.right, hole2);
  margin(b.top, hole2);
  b.check();
  EXPECT_NEAR(b.at(hole2, "centre").x, 110, 1e-7);
  const auto rev = b.d.revision();
  b.set(v, "expression", std::string("15"));
  EXPECT_EQ(b.d.revision(), rev + 1);
  EXPECT_NEAR(b.at(hole1, "centre").x, 15, 1e-7);
  EXPECT_NEAR(b.at(hole1, "centre").y, 15, 1e-7);
  EXPECT_NEAR(b.at(hole2, "centre").x, 105, 1e-7);
  EXPECT_NEAR(b.at(hole2, "centre").y, 65, 1e-7);
  EXPECT_EQ(b.at(b.top, "start"), (Vec2{120, 80}));
  b.check();
  b.d.undo();
  EXPECT_NEAR(b.at(hole2, "centre").x, 110, 1e-7);
}

TEST(Constraints, ConflictsAreRefusedByName) {
  Box b;
  const Refusal r = refusal(b, [&] { b.dim("linear", {{b.top, ""}}, 150, {{120, 80, 0}, {0, 80, 0}, {60, 95, 0}}); });
  EXPECT_EQ(r.kind, ErrorKind::Conflict);
  EXPECT_NE(std::find(r.rules.begin(), r.rules.end(), b.width), r.rules.end()) << r.what;
  EXPECT_EQ(std::find(r.rules.begin(), r.rules.end(), b.height), r.rules.end()) << r.what;
  EXPECT_NE(r.what.find("dimension 120"), std::string::npos) << r.what;
  // The next good edit works, and clears the list.
  b.set(b.width, "length", 130.0);
  EXPECT_TRUE(b.d.ruleErrors().empty());
}

TEST(Constraints, RedundantOnesAreRefusedWhenAsked) {
  Box b;
  const auto same = [&](bool strict) {
    b.dim("linear", {{b.top, ""}}, 120, {{120, 80, 0}, {0, 80, 0}, {60, 95, 0}}, strict);
  };
  const Refusal r = refusal(b, [&] { same(true); });
  EXPECT_EQ(r.kind, ErrorKind::Redundant);
  EXPECT_NE(std::find(r.rules.begin(), r.rules.end(), b.width), r.rules.end()) << r.what;
  same(false);  // files and tools may hold them
  b.check();
  const Refusal p = refusal(b, [&] { b.rule("parallel", {{b.top, ""}, {b.bottom, ""}}, true); });
  EXPECT_EQ(p.kind, ErrorKind::Redundant);
  EXPECT_NO_THROW(b.rule("equal", {{b.circle({30, 30}, 5), ""}, {b.circle({60, 30}, 5), ""}}, true));
}

TEST(Constraints, MovingPartOfAShapeTakesTheRest) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0}), b = d.line({100, 0}, {100, 50});
  d.rule("coincident", {{a, "end"}, {b, "start"}});
  d.rule("horizontal", {{a, ""}});
  d.dim("aligned", {{a, ""}}, 100);
  edit::transform(d.d, {a}, geom2d::Affine::translate({5, 7}), false);
  EXPECT_EQ(d.at(a, "start"), (Vec2{5, 7}));
  EXPECT_EQ(d.at(b, "start"), d.at(a, "end"));
  EXPECT_EQ(d.at(b, "end"), (Vec2{100, 50}));  // nothing says it must move
  d.check();
  // One end only: the length holds, so the other end comes along.
  d.set(a, "start", Point{20, 30});
  EXPECT_EQ(d.at(a, "start"), (Vec2{20, 30}));
  EXPECT_NEAR(d.at(a, "end").x, 120, 1e-7);
  EXPECT_NEAR(d.at(a, "end").y, 30, 1e-7);
  d.check();
}

TEST(Constraints, ImpossibleEditsAreRefused) {
  Box b;
  Refusal r = refusal(b, [&] { b.set(b.top, "start", Point{140, 90}); });
  EXPECT_EQ(r.kind, ErrorKind::Conflict);
  EXPECT_NE(r.what.find("Constraints prevent this change"), std::string::npos) << r.what;
  EXPECT_FALSE(r.rules.empty());
  r = refusal(b, [&] { edit::transform(b.d, {b.bottom}, geom2d::Affine::translate({5, 0}), false); });
  EXPECT_NE(r.what.find("fixed"), std::string::npos) << r.what;
  // Turning a horizontal line isn't possible either.
  Drawing d;
  const EntityId l = d.line({0, 0}, {50, 0});
  const EntityId h = d.rule("horizontal", {{l, ""}});
  r = refusal(d, [&] { edit::transform(d.d, {l}, geom2d::Affine::rotate(0.5), false); });
  EXPECT_EQ(r.rules, std::vector<EntityId>{h}) << r.what;
}

TEST(Constraints, LockedLayersStayPut) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0}), b = d.line({103, 4}, {150, 40});
  d.edit([&] {
    const EntityId l = d.d.create("layer", "locked");
    d.d.set(l, "locked", true);
    d.d.set(a, "layer", Ref{l});
  });
  d.rule("coincident", {{b, "start"}, {a, "end"}});
  EXPECT_EQ(d.at(a, "end"), (Vec2{100, 0}));
  EXPECT_NEAR(d.at(b, "start").x, 100, 1e-9);
  const Refusal r = refusal(d, [&] { d.dim("aligned", {{a, ""}}, 120); });
  EXPECT_EQ(r.kind, ErrorKind::Conflict);
}

TEST(Constraints, CurvesOfEveryKind) {
  Drawing d;
  const EntityId l = d.line({-100, 0}, {100, 0}), c = d.circle({0, 23}, 20);
  d.rule("fixed", {{l, ""}});
  d.rule("tangent", {{l, ""}, {c, ""}});
  EXPECT_NEAR(d.at(c, "centre").y, d.num(c, "radius"), 1e-7);
  EntityId arc = 0, el = 0, sp = 0, pt = 0;
  d.edit([&] {
    arc = d.d.create("arc");
    d.d.set(arc, "centre", Point{40, 60});
    d.d.set(arc, "radius", 15.0);
    d.d.set(arc, "start_angle", 200.0);
    d.d.set(arc, "end_angle", 340.0);
    el = d.d.create("ellipse");
    d.d.set(el, "centre", Point{-60, 70});
    d.d.set(el, "major", Point{30, 10});
    d.d.set(el, "ratio", 0.6);
    d.d.set(el, "start_param", 10.0);
    d.d.set(el, "end_param", 200.0);
    sp = d.d.create("spline");
    pt = d.d.create("point");
    d.d.set(pt, "position", Point{12, 5});
  });
  d.rule("equal", {{arc, ""}, {c, ""}});
  EXPECT_NEAR(d.num(arc, "radius"), d.num(c, "radius"), 1e-7);
  d.rule("coincident", {{sp, "start"}, {arc, "start"}});
  d.rule("coincident", {{sp, "end"}, {el, "end"}});
  d.rule("tangent", {{l, ""}, {el, ""}});
  d.rule("point_on_curve", {{pt, ""}, {el, ""}});
  d.rule("concentric", {{c, ""}, {arc, ""}});
  d.dim("diameter", {{c, ""}}, 50, {{-20, 20, 0}, {20, 20, 0}, {30, 20, 0}});
  EXPECT_NEAR(d.num(arc, "radius"), 25, 1e-7);
  d.check();
  EXPECT_LT(geom2d::dist(d.at(sp, "end"), d.at(el, "end")), 1e-6);
}

TEST(Constraints, PolylineArcsKeepTheirShape) {
  // A plate with rounded corners, from one closed polyline.
  const double k = std::tan(geom2d::kPi / 8);
  Drawing d;
  const EntityId p = d.polyline({{8, 0, 0}, {112, 0, k}, {120, 8, 0}, {120, 72, k}, {112, 80, 0}, {8, 80, k}, {0, 72, 0}, {0, 8, k}}, true);
  for (int i = 0; i < 8; ++i) {
    d.rule("tangent", {{p, "s" + std::to_string(i)}, {p, "s" + std::to_string((i + 1) % 8)}});
  }
  for (const char* s : {"s3", "s5", "s7"}) d.rule("equal", {{p, "s1"}, {p, s}});
  d.rule("horizontal", {{p, "s0"}});
  d.rule("horizontal", {{p, "s4"}});
  d.rule("vertical", {{p, "s2"}});
  d.rule("vertical", {{p, "s6"}});
  d.rule("fixed", {{p, "v0"}});
  const EntityId r = d.dim("radial", {{p, "s1"}}, 8, {{112, 8, 0}, {120, 8, 0}, {130, 8, 0}});
  const EntityId w = d.dim("linear", {{p, "v7"}, {p, "v2"}}, 120);
  d.set(r, "length", 12.0);
  d.set(w, "length", 150.0);
  d.check();
  const Points v = std::get<Points>(d.d.get(p)->props.at("vertices"));
  for (int i : {1, 3, 5, 7}) EXPECT_NEAR(v[i].w, k, 1e-9);
  EXPECT_NEAR(v[2].x - v[7].x, 150, 1e-7);
  EXPECT_EQ(v[0].x, 8);
}

TEST(Constraints, AMovedPolylineKeepsItsArcs) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {40, 0, 0.3}, {50, 10, 0}, {50, 60, 0}}, false);
  const EntityId c = d.circle({80, 20}, 5);
  d.rule("tangent", {{p, "s0"}, {p, "s1"}});
  d.rule("coincident", {{c, "centre"}, {p, "v3"}});
  const Points before = std::get<Points>(d.d.get(p)->props.at("vertices"));
  edit::transform(d.d, {p}, geom2d::Affine::translate({33, -12}), false);
  const Points after = std::get<Points>(d.d.get(p)->props.at("vertices"));
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_NEAR(after[i].x, before[i].x + 33, 1e-9);
    EXPECT_NEAR(after[i].w, before[i].w, 1e-9);
  }
  EXPECT_NEAR(d.at(c, "centre").x, after[3].x, 1e-9);
  d.check();
}

TEST(Constraints, Angles) {
  Drawing d;
  const EntityId a = d.line({0, 0}, {100, 0}), b = d.line({0, 0}, {60, 60});
  d.rule("fixed", {{a, ""}});
  d.rule("coincident", {{a, "start"}, {b, "start"}});
  const EntityId dim = d.dim("angular", {{a, ""}, {b, ""}}, 45, {{0, 0, 0}, {100, 0, 0}, {60, 60, 0}, {30, 12, 0}});
  d.set(dim, "angle", 120.0);
  const Vec2 e = d.at(b, "end");
  EXPECT_NEAR(geom2d::angleOf(e) * 180 / geom2d::kPi, 120, 1e-7);
  EXPECT_NEAR(measure(*d.d.get(dim)), 120, 1e-7);
  // The reflex side, from the other sector.
  const EntityId c = d.line({0, 0}, {50, -50});
  d.rule("coincident", {{a, "start"}, {c, "start"}});
  const EntityId reflex = d.dim("angular", {{a, ""}, {c, ""}}, 315, {{0, 0, 0}, {100, 0, 0}, {50, -50, 0}, {-30, 0, 0}});
  d.set(reflex, "angle", 300.0);
  EXPECT_NEAR(geom2d::angleOf(d.at(c, "end")) * 180 / geom2d::kPi, -60, 1e-7);
  EXPECT_NEAR(measure(*d.d.get(reflex)), 300, 1e-7);
  // Turning past 180° would swap the sides: refused rather than guessed.
  const Refusal r = refusal(d, [&] { d.set(dim, "angle", 240.0); });
  EXPECT_NE(r.what.find("can't reach"), std::string::npos) << r.what;
  d.check();
}

TEST(Constraints, ReferenceDimensionsJustFollow) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 0});
  EntityId dim = 0;
  d.edit([&] {
    dim = d.d.create("dimension");
    d.d.set(dim, "anchors", Anchors{{l, ""}});
  });
  d.set(l, "end", Point{0, 60});
  EXPECT_NEAR(measure(*d.d.get(dim)), 60, 1e-12);
  const Points p = std::get<Points>(d.d.get(dim)->props.at("points"));
  EXPECT_NEAR(p[2].x, -10, 1e-9);  // still 10 to the left of the line's direction
  EXPECT_NEAR(p[2].y, 30, 1e-9);
}

TEST(Constraints, BoundValuesAreGiven) {
  Drawing d;
  const EntityId l = d.line({-50, 0}, {50, 0});
  EntityId c = 0, v = 0;
  d.edit([&] {
    v = d.d.create("variable", "r");
    d.d.set(v, "expression", std::string("20"));
    c = d.d.create("circle");
    d.d.set(c, "centre", Point{0, 20});
    d.d.setExpression(c, "radius", "r");
  });
  d.rule("fixed", {{l, ""}});
  d.rule("tangent", {{l, ""}, {c, ""}});
  d.set(v, "expression", std::string("35"));
  EXPECT_EQ(d.num(c, "radius"), 35);
  EXPECT_NEAR(d.at(c, "centre").y, 35, 1e-7);
  const Refusal r = refusal(d, [&] { d.dim("radial", {{c, ""}}, 40, {{0, 35, 0}, {35, 35, 0}, {50, 35, 0}}); });
  EXPECT_EQ(r.kind, ErrorKind::Conflict);
}

TEST(Constraints, SomeUnrelatedEditCostsNothing) {
  // A big constrained group, and an edit elsewhere: nothing is solved, nothing else is touched.
  Drawing d;
  d.d.begin("many");
  for (int i = 0; i < 2000; ++i) {
    const EntityId a = d.d.create("line");
    d.d.set(a, "start", Point{0, double(i)});
    d.d.set(a, "end", Point{100, double(i)});
    const EntityId c = d.d.create("constraint");
    d.d.set(c, "kind", std::string("horizontal"));
    d.d.set(c, "anchors", Anchors{{a, ""}});
  }
  const EntityId free = d.d.create("line");
  d.d.commit();
  const auto rev = d.d.revision();
  d.set(free, "end", Point{3, 3});
  bool complete = false;
  EXPECT_EQ(d.d.changedSince(rev, &complete), std::vector<EntityId>{free});
}

TEST(Constraints, APointAtACentreCanGoOnTheCircle) {
  Drawing d;
  const EntityId c = d.circle({10, 10}, 25);
  EntityId p = 0;
  d.edit([&] {
    p = d.d.create("point");
    d.d.set(p, "position", Point{10, 10});
  });
  d.rule("point_on_curve", {{p, ""}, {c, ""}});
  d.check();
}

TEST(Constraints, ACancelledCommitChangesNothing) {
  Box b;
  const auto before = b.d.snapshot();
  b.d.begin("width");
  b.d.set(b.width, "length", 300.0);
  EXPECT_THROW(b.d.commit([] { return true; }), Error);
  EXPECT_EQ(b.d.snapshot(), before);
  EXPECT_FALSE(b.d.inTransaction());
}

TEST(Constraints, OtherThreadsReadWhileACommitSolves) {
  Box b;
  std::atomic<bool> solving{false}, looked{false};
  b.d.begin("width");
  b.d.set(b.width, "length", 300.0);
  const auto pending = b.d.revision();
  std::thread worker([&] {
    b.d.commit([&] {
      solving = true;
      while (!looked) std::this_thread::yield();
      return false;
    });
  });
  while (!solving) std::this_thread::yield();
  EXPECT_EQ(b.d.revision(), pending);
  EXPECT_NE(b.at(b.top, "start").x, 300);  // the state before the edit
  EXPECT_FALSE(b.d.snapshot().empty());
  EXPECT_THROW(b.d.begin("another"), Error);
  EXPECT_THROW(b.d.undo(), Error);
  looked = true;
  worker.join();
  EXPECT_NEAR(b.at(b.top, "start").x, 300, 1e-7);
  b.d.begin("another");
  b.d.abort();
}

TEST(Constraints, RandomDimensionChangesHoldAndUndoExactly) {
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> w(20, 400), h(20, 300);
  Box b;
  const auto start = b.d.snapshot();
  for (int i = 0; i < 60; ++i) {
    b.edit([&] {
      b.d.set(b.width, "length", w(rng));
      if (i % 3 == 0) b.d.set(b.height, "length", h(rng));
    });
    EXPECT_NEAR(b.at(b.top, "start").x, b.num(b.width, "length"), 1e-7);
    EXPECT_NEAR(b.at(b.top, "start").y, b.num(b.height, "length"), 1e-7);
  }
  b.check();
  const auto end = b.d.snapshot();
  for (int i = 0; i < 60; ++i) b.d.undo();
  EXPECT_EQ(b.d.snapshot(), start);
  for (int i = 0; i < 60; ++i) b.d.redo();
  EXPECT_EQ(b.d.snapshot(), end);
}
