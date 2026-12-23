// SPDX-License-Identifier: GPL-3.0-or-later
// Small constrained drawings for tests.
#pragma once

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "document/constraints.h"
#include "document/document.h"
#include "document/geometry.h"
#include "error.h"

namespace aiocad::testing {

using namespace aiocad::doc;
using geom2d::Vec2;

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

}  // namespace aiocad::testing
