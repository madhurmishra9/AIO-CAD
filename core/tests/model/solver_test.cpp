// SPDX-License-Identifier: GPL-3.0-or-later
// The constraint solver (core/src/solver): rules on every curve they accept, degrees of freedom
// known by hand, conflicts, dragging, and random sketches.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <tuple>

#include "error.h"
#include "solver/sketch.h"

using namespace aiocad::solver;
using aiocad::geom2d::kPi;
namespace g = aiocad::geom2d;

namespace {

struct Build {
  Sketch s;
  int point(double x, double y, bool fixed = false) {
    s.points.push_back({{x, y}, fixed});
    return int(s.points.size()) - 1;
  }
  int line(int a, int b) { return add({CurveKind::Line, a, b}); }
  int line(Vec2 a, Vec2 b) { return line(point(a.x, a.y), point(b.x, b.y)); }
  int circle(Vec2 c, double r) { return add({CurveKind::Circle, -1, -1, point(c.x, c.y), -1, r}); }
  int arc(Vec2 c, double r, double a0, double a1) {
    const Vec2 p = c + g::polar(a0, r), q = c + g::polar(a1, r);
    return add({CurveKind::Arc, point(p.x, p.y), point(q.x, q.y), point(c.x, c.y), -1, r});
  }
  int ellipse(Vec2 c, Vec2 major, double ratio) {
    const double a = g::norm(major), b = a * ratio;
    const Vec2 f = c + g::unit(major) * std::sqrt(a * a - b * b);
    return add({CurveKind::Ellipse, -1, -1, point(c.x, c.y), point(f.x, f.y), b});
  }
  int add(SketchCurve c) {
    s.curves.push_back(c);
    return int(s.curves.size()) - 1;
  }
  int rule(SketchRule r) {
    s.rules.push_back(r);
    return int(s.rules.size()) - 1;
  }
  int pp(Rule r, int p, int q, double v = 0) { return rule({r, {p, q, -1}, {-1, -1}, {}, v}); }
  int cc(Rule r, int a, int b, double v = 0) { return rule({r, {-1, -1, -1}, {a, b}, {}, v}); }
  int pc(Rule r, int p, int c, double v = 0) { return rule({r, {p, -1, -1}, {c, -1}, {}, v}); }
  int fix(int p) { return rule({Rule::FixPoint, {p, -1, -1}}); }
  int a(int c) const { return s.curves[c].a; }
  int b(int c) const { return s.curves[c].b; }
  int centre(int c) const { return s.curves[c].centre; }
};

Sketch apply(Sketch s, const Solution& r) {
  for (size_t i = 0; i < s.points.size(); ++i) s.points[i].at = r.points[i];
  for (size_t i = 0; i < s.curves.size(); ++i) {
    if (s.curves[i].kind != CurveKind::Line) s.curves[i].radius = r.radii[i];
  }
  return s;
}

Sketch solved(const Sketch& s, const Targets& t = {}) {
  const Solution r = solve(s, t);
  EXPECT_EQ(int(r.status), int(Status::Solved));
  Sketch out = apply(s, r);
  for (size_t i = 0; i < out.rules.size(); ++i) {
    EXPECT_LT(residual(out, out.rules[i]), 1e-6) << "rule " << i << " kind " << int(out.rules[i].rule);
  }
  return out;
}

// A rectangle from (0, 0), lines counterclockwise from the bottom; fixed at its first corner.
struct Rect {
  int l[4];
};
Rect rectangle(Build& b, double w, double h) {
  Rect r;
  const Vec2 c[4] = {{0, 0}, {w, 0}, {w, h}, {0, h}};
  for (int i = 0; i < 4; ++i) r.l[i] = b.line(c[i], c[(i + 1) % 4]);
  for (int i = 0; i < 4; ++i) b.pp(Rule::Coincident, b.b(r.l[i]), b.a(r.l[(i + 1) % 4]));
  for (int i = 0; i < 4; ++i) b.pp(i % 2 ? Rule::Vertical : Rule::Horizontal, b.a(r.l[i]), b.b(r.l[i]));
  return r;
}

}  // namespace

TEST(Solver, NothingToDoChangesNothing) {
  Build b;
  rectangle(b, 100.1, 50.3);
  const Solution r = solve(b.s);
  EXPECT_EQ(int(r.status), int(Status::Solved));
  for (size_t i = 0; i < b.s.points.size(); ++i) EXPECT_EQ(r.points[i], b.s.points[i].at);
}

TEST(Solver, RectangleFollowsItsDimensions) {
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.fix(b.a(r.l[0]));
  EXPECT_EQ(analyse(b.s).dof, 2);
  b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[0]), 140);
  b.pp(Rule::Distance, b.a(r.l[1]), b.b(r.l[1]), 30);
  const Sketch s = solved(b.s);
  EXPECT_EQ(analyse(s).dof, 0);
  EXPECT_EQ(s.points[b.a(r.l[0])].at, (Vec2{0, 0}));
  EXPECT_NEAR(s.points[b.b(r.l[1])].at.x, 140, 1e-7);
  EXPECT_NEAR(s.points[b.b(r.l[1])].at.y, 30, 1e-7);
  // Joined corners are exactly the same point, and flat lines exactly flat.
  EXPECT_EQ(s.points[b.b(r.l[0])].at, s.points[b.a(r.l[1])].at);
  EXPECT_EQ(s.points[b.a(r.l[2])].at.y, s.points[b.b(r.l[2])].at.y);
}

TEST(Solver, AChangeMovesOnlyWhatDependsOnIt) {
  // Two rectangles side by side: the far one doesn't move at all when the near one's height changes.
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.fix(b.a(r.l[0]));
  const int w = b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[0]), 100);
  b.pp(Rule::Distance, b.a(r.l[1]), b.b(r.l[1]), 50);
  const int hole = b.circle({37.123456789, 20.1}, 5);
  b.pp(Rule::DistanceX, b.a(r.l[0]), b.centre(hole), 37.123456789);
  b.pp(Rule::DistanceY, b.a(r.l[0]), b.centre(hole), 20.1);
  b.s.rules[w].value = 333;
  const Sketch s = solved(b.s);
  EXPECT_NEAR(s.points[b.b(r.l[0])].at.x, 333, 1e-7);
  EXPECT_EQ(s.points[b.centre(hole)].at, b.s.points[b.centre(hole)].at);
}

TEST(Solver, LineRules) {
  Build b;
  const int l0 = b.line({0, 0}, {100, 0}), l1 = b.line({0, 30}, {80, 45}), l2 = b.line({120, 0}, {130, 70});
  b.fix(b.a(l0)), b.fix(b.b(l0));
  b.cc(Rule::Parallel, l0, l1);
  b.cc(Rule::Perpendicular, l0, l2);
  b.cc(Rule::Equal, l1, l2);
  b.pc(Rule::DistanceLine, b.a(l1), l0, 25);
  const Sketch s = solved(b.s);
  EXPECT_NEAR(s.points[b.a(l1)].at.y, 25, 1e-7);  // the side it was on
  EXPECT_NEAR(s.points[b.a(l2)].at.x, s.points[b.b(l2)].at.x, 1e-7);
  EXPECT_EQ(analyse(s).dof, 8 - 4);
}

TEST(Solver, AngleKeepsItsSense) {
  for (double sign : {1.0, -1.0}) {
    Build b;
    const int o = b.point(0, 0);
    const int l0 = b.line(o, b.point(100, 0)), l1 = b.line(o, b.point(80, sign * 40));
    b.fix(o), b.fix(b.b(l0));
    b.cc(Rule::Angle, l0, l1, 60 * kPi / 180);
    const Sketch s = solved(b.s);
    const Vec2 p = s.points[b.b(l1)].at;
    EXPECT_NEAR(std::atan2(p.y, p.x), sign * 60 * kPi / 180, 1e-9);
  }
}

TEST(Solver, AngleBetweenReversedLines) {
  Build b;
  const int l0 = b.line({0, 0}, {100, 0}), l1 = b.line({-10, 80}, {0, 0});
  b.pp(Rule::Coincident, b.a(l0), b.b(l1));
  b.fix(b.a(l0)), b.fix(b.b(l0));
  b.rule({Rule::Angle, {-1, -1, -1}, {l0, l1}, {false, true}, kPi / 4});
  const Sketch s = solved(b.s);
  const Vec2 p = s.points[b.a(l1)].at;
  EXPECT_NEAR(std::atan2(p.y, p.x), kPi / 4, 1e-9);
}

TEST(Solver, SymmetryAndMidpoints) {
  Build b;
  const int axis = b.line({0, -50}, {0, 50});
  b.fix(b.a(axis)), b.fix(b.b(axis));
  const int c0 = b.circle({-30, 10}, 5), c1 = b.circle({42, 17}, 8);
  b.rule({Rule::SymmetricLine, {b.centre(c0), b.centre(c1), -1}, {axis, -1}});
  b.cc(Rule::Equal, c0, c1);
  const int m = b.point(3, 4), l = b.line({10, 60}, {10, 100});
  b.pp(Rule::Vertical, b.a(l), b.b(l));  // its ends share x: the middle has to notice
  b.pc(Rule::Midpoint, m, l);
  const int p = b.point(90, 90), q = b.point(110, 95), o = b.point(100, 80);
  b.rule({Rule::SymmetricPoint, {p, q, o}});
  const Sketch s = solved(b.s);
  EXPECT_NEAR(s.points[b.centre(c0)].at.x, -s.points[b.centre(c1)].at.x, 1e-7);
  EXPECT_NEAR(s.points[b.centre(c0)].at.y, s.points[b.centre(c1)].at.y, 1e-7);
  EXPECT_EQ(s.curves[c0].radius, s.curves[c1].radius);
  EXPECT_NEAR(s.points[m].at.x, s.points[b.a(l)].at.x, 1e-9);
}

TEST(Solver, TangentPairs) {
  Build b;
  const int l = b.line({0, 0}, {100, 5}), c = b.circle({40, 30}, 20), d = b.circle({90, 40}, 15);
  const int inner = b.circle({38, 28}, 6), e = b.ellipse({0, 60}, {30, 5}, 0.5), f = b.ellipse({150, 60}, {30, -5}, 0.4);
  b.cc(Rule::Tangent, l, c);
  b.cc(Rule::Tangent, c, d);
  b.cc(Rule::Tangent, inner, c);
  b.cc(Rule::Tangent, e, l);
  b.cc(Rule::Tangent, e, c);
  b.cc(Rule::Tangent, d, f);
  const Sketch s = solved(b.s);
  const auto at = [&](int i) { return s.points[s.curves[i].centre].at; };
  EXPECT_NEAR(g::dist(at(c), at(d)), s.curves[c].radius + s.curves[d].radius, 1e-6);
  EXPECT_NEAR(g::dist(at(c), at(inner)), s.curves[c].radius - s.curves[inner].radius, 1e-6);  // still inside
}

TEST(Solver, TangentWhereCurvesMeet) {
  // A slot: two lines and two arcs, joined and tangent at all four corners.
  Build b;
  const int l0 = b.line({0, 0}, {100, 1}), l1 = b.line({101, 41}, {1, 39});
  const int a0 = b.arc({100, 20}, 20, -kPi / 2, kPi / 2), a1 = b.arc({0, 20}, 20, kPi / 2, 3 * kPi / 2);
  b.pp(Rule::Coincident, b.b(l0), b.a(a0));
  b.pp(Rule::Coincident, b.b(a0), b.a(l1));
  b.pp(Rule::Coincident, b.b(l1), b.a(a1));
  b.pp(Rule::Coincident, b.b(a1), b.a(l0));
  b.cc(Rule::Tangent, l0, a0), b.cc(Rule::Tangent, a0, l1), b.cc(Rule::Tangent, l1, a1), b.cc(Rule::Tangent, a1, l0);
  Sketch s = solved(b.s);
  // It can still taper: position (2), direction, length and two radii.
  EXPECT_EQ(analyse(s).dof, 6);
  b.s = s;
  b.cc(Rule::Equal, a0, a1);
  b.rule({Rule::Radius, {-1, -1, -1}, {a0, -1}, {}, 12});
  b.pp(Rule::Distance, b.centre(a0), b.centre(a1), 150);
  b.pp(Rule::Horizontal, b.centre(a0), b.centre(a1));
  b.fix(b.centre(a1));
  s = solved(b.s);
  EXPECT_EQ(analyse(s).dof, 0);
  EXPECT_NEAR(s.curves[a1].radius, 12, 1e-7);
  EXPECT_NEAR(s.points[b.b(l0)].at.x - s.points[b.a(l0)].at.x, 150, 1e-6);
}

TEST(Solver, TangentEllipseAtItsOwnPoint) {
  Build b;
  const int e = b.ellipse({0, 0}, {50, 0}, 0.4), l = b.line({30, 25}, {90, 0});
  b.fix(b.centre(e)), b.fix(b.s.curves[e].focus), b.pc(Rule::FixRadius, -1, e);
  b.pc(Rule::PointOnCurve, b.a(l), e);
  b.cc(Rule::Tangent, l, e);
  const Sketch s = solved(b.s);
  EXPECT_EQ(analyse(s).dof, 2);
}

TEST(Solver, PointsOnCurves) {
  Build b;
  const int l = b.line({0, 0}, {100, 20}), c = b.circle({50, 60}, 25), e = b.ellipse({200, 0}, {40, 10}, 0.6);
  const int a = b.arc({0, 100}, 30, 0, 2);
  b.pc(Rule::PointOnCurve, b.point(30, 20), l);
  b.pc(Rule::PointOnCurve, b.point(60, 80), c);
  b.pc(Rule::PointOnCurve, b.point(220, 30), e);
  b.pc(Rule::PointOnCurve, b.point(10, 120), a);
  solved(b.s);
}

TEST(Solver, FixedGeometryStays) {
  Build b;
  const int p = b.point(0, 0, true), q = b.point(100, 0);
  b.pp(Rule::Distance, p, q, 60);
  const Sketch s = solved(b.s);
  EXPECT_EQ(s.points[p].at, (Vec2{0, 0}));
  EXPECT_NEAR(s.points[q].at.x, 60, 1e-7);
}

TEST(Solver, ConflictsNameTheRulesInvolved) {
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.fix(b.a(r.l[0]));
  const int w0 = b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[0]), 100);
  b.pp(Rule::Distance, b.a(r.l[1]), b.b(r.l[1]), 50);
  const int w1 = b.pp(Rule::Distance, b.a(r.l[2]), b.b(r.l[2]), 120);
  const Solution s = solve(b.s);
  EXPECT_EQ(int(s.status), int(Status::Conflict));
  EXPECT_EQ(s.conflicts, (std::vector<int>{w0, w1}));
  for (size_t i = 0; i < b.s.points.size(); ++i) EXPECT_EQ(s.points[i], b.s.points[i].at);
}

TEST(Solver, ImpossibleTriangle) {
  Build b;
  const int p = b.point(0, 0), q = b.point(10, 0), r = b.point(5, 8);
  b.pp(Rule::Distance, p, q, 100);
  b.pp(Rule::Distance, q, r, 10);
  b.pp(Rule::Distance, r, p, 10);
  const Solution s = solve(b.s);
  EXPECT_EQ(int(s.status), int(Status::Conflict));
  EXPECT_EQ(s.conflicts, (std::vector<int>{0, 1, 2}));
}

TEST(Solver, ConflictsInSharedValues) {
  // Radii: equal, but given two values.
  Build b;
  const int c = b.circle({0, 0}, 10), d = b.circle({50, 0}, 12);
  b.cc(Rule::Equal, c, d);
  b.rule({Rule::Radius, {-1, -1, -1}, {c, -1}, {}, 10});
  b.rule({Rule::Radius, {-1, -1, -1}, {d, -1}, {}, 12});
  EXPECT_EQ(solve(b.s).conflicts, (std::vector<int>{0, 1, 2}));
  // A line both horizontal and vertical.
  Build h;
  const int l = h.line({0, 0}, {30, 10});
  h.pp(Rule::Horizontal, h.a(l), h.b(l));
  h.pp(Rule::Vertical, h.a(l), h.b(l));
  EXPECT_EQ(int(solve(h.s).status), int(Status::Conflict));
  EXPECT_EQ(solve(h.s).conflicts, (std::vector<int>{0, 1}));
  // Two fixed points can't meet.
  Build f;
  const int p = f.point(0, 0), q = f.point(10, 0);
  f.fix(p), f.fix(q);
  f.pp(Rule::Coincident, p, q);
  EXPECT_EQ(solve(f.s).conflicts, (std::vector<int>{0, 1, 2}));
}

TEST(Solver, RedundantRulesAreNamedWithTheirReasons) {
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.fix(b.a(r.l[0]));
  const int w = b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[0]), 100);
  b.pp(Rule::Distance, b.a(r.l[1]), b.b(r.l[1]), 50);
  EXPECT_TRUE(analyse(b.s).redundant.empty());
  const int again = b.pp(Rule::Distance, b.a(r.l[2]), b.b(r.l[2]), 100);
  const int par = b.cc(Rule::Parallel, r.l[0], r.l[2]);
  const Analysis a = analyse(b.s);
  EXPECT_EQ(a.dof, 0);
  ASSERT_EQ(a.redundant.size(), 2u);
  EXPECT_EQ(a.redundant[0].rule, again);
  EXPECT_EQ(a.redundant[0].impliedBy, (std::vector<int>{w}));
  EXPECT_EQ(a.redundant[1].rule, par);
}

TEST(Solver, TheTopOfACircleIsStillFree) {
  // At the very top a point on a circle can't move up or down at first, but it can go round.
  Build b;
  const int c = b.circle({0, 0}, 50), p = b.point(0, 50);
  b.fix(b.centre(c)), b.pc(Rule::FixRadius, -1, c);
  b.pc(Rule::PointOnCurve, p, c);
  const Analysis a = analyse(b.s);
  EXPECT_EQ(a.dof, 1);
  EXPECT_TRUE(a.freeX[p]);
  EXPECT_TRUE(a.freeY[p]);
  Targets t{{{p, {50, 10}}}, {}};
  Drag d(b.s, t);
  const Solution s = d.move(t);
  EXPECT_NEAR(g::norm(s.points[p]), 50, 1e-6);
  EXPECT_NEAR(s.points[p].y / s.points[p].x, 0.2, 1e-3);  // nearest point of the circle
}

TEST(Solver, ALargeChangeDoesNotFlip) {
  // A triangle by its three sides: growing one a lot must not mirror it.
  Build b;
  const int l0 = b.line({0, 0}, {100, 0}), l1 = b.line({100, 0}, {30, 20}), l2 = b.line({30, 20}, {0, 0});
  b.pp(Rule::Coincident, b.b(l0), b.a(l1)), b.pp(Rule::Coincident, b.b(l1), b.a(l2));
  b.pp(Rule::Coincident, b.b(l2), b.a(l0));
  b.fix(b.a(l0)), b.pp(Rule::Horizontal, b.a(l0), b.b(l0));
  const int d0 = b.pp(Rule::Distance, b.a(l0), b.b(l0), 100);
  const int d1 = b.pp(Rule::Distance, b.a(l1), b.b(l1), g::dist({100, 0}, {30, 20}));
  const int d2 = b.pp(Rule::Distance, b.a(l2), b.b(l2), g::dist({30, 20}, {0, 0}));
  for (auto [x, y, z] : {std::tuple{100., 300., 280.}, {10., 200., 199.}, {500., 260., 250.}}) {
    b.s.rules[d0].value = x, b.s.rules[d1].value = y, b.s.rules[d2].value = z;
    b.s = solved(b.s);
    EXPECT_GT(b.s.points[b.b(l1)].at.y, 0);
    EXPECT_GT(b.s.points[b.b(l0)].at.x, 0);
  }
}

TEST(Solver, EditsMoveWhatTheyAskFor) {
  // A free corner of a rectangle with a given width: its height follows, its width doesn't.
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.fix(b.a(r.l[0]));
  b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[0]), 100);
  const Sketch s = solved(b.s, {{{b.b(r.l[1]), {150, 90}}}, {}});
  EXPECT_NEAR(s.points[b.b(r.l[1])].at.x, 100, 1e-7);
  EXPECT_NEAR(s.points[b.b(r.l[1])].at.y, 90, 1e-6);
}

TEST(Solver, BadInputIsRefused) {
  Build b;
  const int l = b.line({0, 0}, {10, 0});
  b.cc(Rule::Tangent, l, l);
  EXPECT_THROW(solve(b.s), aiocad::Error);
  b.s.rules = {{Rule::Coincident, {0, 77, -1}}};
  EXPECT_THROW(solve(b.s), aiocad::Error);
  b.s.rules = {{Rule::Distance, {0, 1, -1}, {-1, -1}, {}, std::nan("")}};
  EXPECT_THROW(solve(b.s), aiocad::Error);
}

TEST(Solver, CancelLeavesEverythingAlone) {
  Build b;
  const Rect r = rectangle(b, 100, 50);
  b.pp(Rule::Distance, b.a(r.l[0]), b.b(r.l[1]), 500);
  const Solution s = solve(b.s, {}, [] { return true; });
  EXPECT_EQ(int(s.status), int(Status::Cancelled));
  EXPECT_EQ(s.points[0], b.s.points[0].at);
}

TEST(Solver, RandomSketchesSolveAgainAfterAKnock) {
  // Rules read off random geometry always have a solution. Knock the geometry, solve, check.
  int solvedCount = 0, total = 0;
  for (int seed = 0; seed < 300; ++seed) {
    std::mt19937 gen(static_cast<unsigned>(seed));
    std::uniform_real_distribution<double> u(-1, 1);
    const double size = std::pow(10, seed % 5 - 1);  // 0.1 mm to 1 m
    const Vec2 off = seed % 3 ? Vec2{} : Vec2{u(gen) * 1e5, u(gen) * 1e5};
    Build b;
    std::vector<int> lines, rounds;
    const auto rp = [&] { return off + Vec2{u(gen), u(gen)} * size; };
    for (int i = 0; i < 4; ++i) {
      Vec2 p = rp(), q = rp();
      if (g::dist(p, q) < 0.3 * size) q = p + Vec2{0.5, 0.2} * size;
      lines.push_back(b.line(p, q));
    }
    for (int i = 0; i < 2; ++i) rounds.push_back(b.circle(rp(), (0.3 + 0.2 * u(gen)) * size));
    rounds.push_back(b.arc(rp(), 0.4 * size, u(gen), 2 + u(gen)));
    const auto pickPoint = [&] { return int(gen() % b.s.points.size()); };
    const auto at = [&](int p) { return b.s.points[p].at; };
    for (int i = 0; i < 9; ++i) {
      const int p = pickPoint(), q = pickPoint(), l = lines[gen() % 4], m = lines[gen() % 4], c = rounds[gen() % 3];
      switch (gen() % 7) {
        case 0:
          if (p != q && g::dist(at(p), at(q)) > 0.1 * size) b.pp(Rule::Distance, p, q, g::dist(at(p), at(q)));
          break;
        case 1:
          if (p != q) b.pp(Rule::DistanceX, p, q, std::abs(at(p).x - at(q).x));
          break;
        case 2:
          if (p != q) b.pp(Rule::DistanceY, p, q, std::abs(at(p).y - at(q).y));
          break;
        case 3: b.rule({Rule::Radius, {-1, -1, -1}, {c, -1}, {}, b.s.curves[c].radius}); break;
        case 4:
          if (l != m) {
            const Vec2 d = at(b.b(l)) - at(b.a(l)), e = at(b.b(m)) - at(b.a(m));
            const double a = std::abs(std::atan2(g::cross(d, e), g::dot(d, e)));
            if (a > 0.2 && a < 2.9) b.cc(Rule::Angle, l, m, a);
          }
          break;
        case 5: {
          const Vec2 d = g::unit(at(b.b(l)) - at(b.a(l)));
          const double h = std::abs(g::cross(d, at(p) - at(b.a(l))));
          if (p != b.a(l) && p != b.b(l) && h > 0.1 * size) b.pc(Rule::DistanceLine, p, l, h);
          break;
        }
        case 6:
          if (p != q) b.pp(Rule::Distance, p, q, std::max(1e-3 * size, g::dist(at(p), at(q))));
          break;
      }
    }
    if (!holds(b.s)) continue;  // a rule contradicting another by rounding up a tiny distance
    ++total;
    const int dof = analyse(b.s).dof;
    Sketch k = b.s;
    for (auto& p : k.points) p.at = p.at + Vec2{u(gen), u(gen)} * (0.04 * size);
    for (auto& c : k.curves) c.radius *= c.kind == CurveKind::Line ? 1 : 1 + 0.05 * u(gen);
    const Solution r = solve(k);
    if (r.status != Status::Solved) continue;
    ++solvedCount;
    const Sketch s = apply(k, r);
    for (const auto& rule : s.rules) EXPECT_LT(residual(s, rule), 1e-6) << "seed " << seed;
    EXPECT_EQ(analyse(s).dof, dof) << "seed " << seed;
  }
  std::printf("[ solver ] %d of %d knocked sketches solved\n", solvedCount, total);
  EXPECT_GE(solvedCount, total * 95 / 100);
}

// ---------------------------------------------------------------- benchmark

namespace {
// `n` rounded rectangles in a row, sharing corners: 8 curves each, all dimensions given but the
// last width.
struct Chain {
  Build b;
  int firstWidth = -1, secondCorner = -1, lastCorner = -1;
};
Chain chain(int n) {
  Chain c;
  Build& b = c.b;
  const double w = 100, h = 60, r = 8;
  int prev = -1;
  for (int i = 0; i < n; ++i) {
    const double x0 = i * w;
    const Vec2 p[8] = {{x0, 0}, {x0 + w, 0}, {x0 + w + r, r}, {x0 + w + r, r + h},
                       {x0 + w, h + 2 * r}, {x0, h + 2 * r}, {x0 - r, r + h}, {x0 - r, r}};
    const Vec2 o[4] = {{x0 + w, r}, {x0 + w, r + h}, {x0, r + h}, {x0, r}};
    int l[4], a[4];
    for (int k = 0; k < 4; ++k) l[k] = b.line(p[2 * k], p[2 * k + 1]);
    for (int k = 0; k < 4; ++k) a[k] = b.arc(o[k], r, (k - 1) * kPi / 2, k * kPi / 2);
    for (int k = 0; k < 4; ++k) {
      b.pp(Rule::Coincident, b.b(l[k]), b.a(a[k]));
      b.pp(Rule::Coincident, b.b(a[k]), b.a(l[(k + 1) % 4]));
      b.pp(k % 2 ? Rule::Vertical : Rule::Horizontal, b.a(l[k]), b.b(l[k]));
      b.cc(Rule::Tangent, l[k], a[k]);
      b.cc(Rule::Tangent, a[k], l[(k + 1) % 4]);
      if (k) b.cc(Rule::Equal, a[0], a[k]);
    }
    b.rule({Rule::Radius, {-1, -1, -1}, {a[0], -1}, {}, r});
    if (i < n - 1) {
      const int d = b.pp(Rule::Distance, b.a(l[0]), b.b(l[0]), w);
      if (i == 0) c.firstWidth = d, c.secondCorner = b.b(l[0]);
    }
    b.pp(Rule::Distance, b.a(l[1]), b.b(l[1]), h);
    if (prev >= 0) b.pp(Rule::Coincident, prev, b.a(l[0]));
    else b.fix(b.a(l[0]));
    prev = c.lastCorner = b.b(l[0]);
  }
  return c;
}
double ms(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
}  // namespace

TEST(SolverBenchmark, ConnectedCurves) {
#ifdef NDEBUG
  const std::vector<int> sizes{5, 20};
#else
  const std::vector<int> sizes{5};  // the time says nothing in a debug or sanitizer build
#endif
  for (int n : sizes) {
    Chain c = chain(n);
    auto t = std::chrono::steady_clock::now();
    const Analysis a = analyse(c.b.s);
    const double analysis = ms(t);
    EXPECT_EQ(a.dof, 1) << n;
    c.b.s.rules[c.firstWidth].value = 140;
    t = std::chrono::steady_clock::now();
    const Sketch s = solved(c.b.s);
    const double change = ms(t);
    EXPECT_NEAR(s.points[c.secondCorner].at.x, 140, 1e-6);
    Targets to{{{c.lastCorner, s.points[c.lastCorner].at}}, {}};
    t = std::chrono::steady_clock::now();
    Drag d(s, to);
    const double prepare = ms(t);
    t = std::chrono::steady_clock::now();
    const int frames = 60;
    for (int f = 0; f < frames; ++f) {
      to.points[0].at.x += 2;
      const Solution& r = d.move(to);
      ASSERT_NEAR(r.points[c.lastCorner].x, to.points[0].at.x, 1e-5) << "frame " << f;
    }
    const double frame = ms(t) / frames;
    std::printf("[ benchmark ] solver, %d connected curves: dimension change %.1f ms, analysis %.1f ms, "
                "drag start %.1f ms, drag frame %.3f ms\n", 8 * n, change, analysis, prepare, frame);
#ifdef NDEBUG
    EXPECT_LT(change, 1500);
    EXPECT_LT(frame, 8);
#endif
  }
}
