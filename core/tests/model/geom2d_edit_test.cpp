// SPDX-License-Identifier: GPL-3.0-or-later
// Golden tests for the 2D edit algorithms (geom2d/edit.h).
#include "geom2d/edit.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>

#include "error.h"

using namespace aiocad;
using namespace aiocad::geom2d;

namespace {

constexpr double kDeg = kPi / 180;

void expectNear(Vec2 a, Vec2 b, double tol = 1e-9) {
  EXPECT_NEAR(a.x, b.x, tol);
  EXPECT_NEAR(a.y, b.y, tol);
}

const Line& asLine(const Curve& c) { return std::get<Line>(c); }
const Arc& asArc(const Curve& c) { return std::get<Arc>(c); }

}  // namespace

TEST(Geom2dEdit, SplitAndSubcurveKeepTheShape) {
  const Spline s{3, {{0, 0}, {10, 30}, {40, -20}, {60, 10}, {80, 0}}, {1, 2, 0.5, 1, 1}, {0, 0, 0, 0, 0.4, 1, 1, 1, 1}};
  const auto [l, r] = split(s, 0.7);
  for (double t : {0.0, 0.2, 0.5, 0.69}) expectNear(pointAt(l, t), pointAt(s, t), 1e-9);
  for (double t : {0.71, 0.8, 1.0}) expectNear(pointAt(r, t), pointAt(s, t), 1e-9);
  expectNear(end(l), pointAt(s, 0.7));
  expectNear(start(r), pointAt(s, 0.7));
  EXPECT_NO_THROW(validate(l));
  EXPECT_NO_THROW(validate(r));
  const Curve mid = subcurve(s, 0.2, 0.9);
  expectNear(start(mid), pointAt(s, 0.2));
  expectNear(end(mid), pointAt(s, 0.9));
  EXPECT_NEAR(range(mid).t0, 0.2, 1e-12);

  const Curve a = subcurve(Circle{{1, 1}, 2}, 350 * kDeg, 370 * kDeg);  // across the seam
  EXPECT_NEAR(asArc(a).start, 350 * kDeg, 1e-12);
  EXPECT_NEAR(asArc(a).end, 10 * kDeg, 1e-12);
  const auto e = std::get<Ellipse>(subcurve(Ellipse{{0, 0}, {10, 0}, 0.5, 0, kTwoPi}, 1, 2));
  expectNear(start(e), pointAt(Ellipse{{0, 0}, {10, 0}, 0.5, 0, kTwoPi}, 1));
  EXPECT_NEAR(e.t1 - e.t0, 1, 1e-12);
}

TEST(Geom2dEdit, TrimLinesArcsAndCircles) {
  // A line crossed by two verticals: trimming the middle leaves two pieces.
  const Line l{{0, 0}, {100, 0}};
  const std::vector<Curve> cutters{Line{{30, -10}, {30, 10}}, Line{{70, -10}, {70, 10}}};
  auto pieces = trim(l, cutters, {50, 1});
  ASSERT_EQ(pieces.size(), 2u);
  expectNear(asLine(pieces[0]).b, {30, 0});
  expectNear(asLine(pieces[1]).a, {70, 0});
  // Picking an end piece shortens the line.
  pieces = trim(l, cutters, {90, 0});
  ASSERT_EQ(pieces.size(), 1u);
  expectNear(asLine(pieces[0]).a, {0, 0});
  expectNear(asLine(pieces[0]).b, {70, 0});
  // Nothing crosses it: the whole line goes.
  EXPECT_TRUE(trim(l, {Line{{0, 5}, {100, 5}}}, {50, 0}).empty());

  // A circle cut by a line through its centre: trimming the top leaves the bottom half arc.
  const Circle c{{0, 0}, 10};
  pieces = trim(c, {Line{{-20, 0}, {20, 0}}}, {0, 10});
  ASSERT_EQ(pieces.size(), 1u);
  EXPECT_NEAR(asArc(pieces[0]).start, kPi, 1e-9);
  EXPECT_NEAR(normAngle(asArc(pieces[0]).end), 0, 1e-9);
  // Trimming the bottom leaves the top half, across no seam.
  pieces = trim(c, {Line{{-20, 0}, {20, 0}}}, {0, -10});
  ASSERT_EQ(pieces.size(), 1u);
  EXPECT_NEAR(normAngle(asArc(pieces[0]).start), 0, 1e-9);
  EXPECT_NEAR(asArc(pieces[0]).end, kPi, 1e-9);
  // One cut point on a closed curve: the loop goes.
  EXPECT_TRUE(trim(c, {Line{{10, -5}, {10, 5}}}, {0, 10}).empty());

  // An arc from 0° to 180° cut at 90° by a vertical line.
  const Arc a{{0, 0}, 10, 0, kPi};
  pieces = trim(a, {Line{{0, 0}, {0, 20}}}, {-7, 7});
  ASSERT_EQ(pieces.size(), 1u);
  EXPECT_NEAR(asArc(pieces[0]).start, 0, 1e-9);
  EXPECT_NEAR(asArc(pieces[0]).end, kPi / 2, 1e-9);
}

TEST(Geom2dEdit, TrimEllipsesSplinesAndPolylines) {
  const Ellipse e{{0, 0}, {20, 0}, 0.5, 0, kTwoPi};
  auto pieces = trim(e, {Line{{0, -20}, {0, 20}}}, {-20, 0});  // remove the left half
  ASSERT_EQ(pieces.size(), 1u);
  const auto& r = std::get<Ellipse>(pieces[0]);
  expectNear(start(r), {0, -10}, 1e-7);  // CCW from the bottom, round the right, to the top
  expectNear(end(r), {0, 10}, 1e-7);
  expectNear(pointAt(r, (range(r).t0 + range(r).t1) / 2), {20, 0}, 1e-6);

  const Spline s{3, {{0, 0}, {30, 40}, {70, -40}, {100, 0}}, {}, {0, 0, 0, 0, 1, 1, 1, 1}};
  pieces = trim(s, {Line{{50, -50}, {50, 50}}}, {90, 0});
  ASSERT_EQ(pieces.size(), 1u);
  EXPECT_NEAR(end(pieces[0]).x, 50, 1e-7);
  expectNear(start(pieces[0]), {0, 0});

  // An L-shaped polyline crossed on its second leg.
  const Polyline pl{{{{0, 0}}, {{100, 0}}, {{100, 100}}}, false};
  auto pp = trim(pl, {Line{{90, 50}, {110, 50}}}, {100, 80});
  ASSERT_EQ(pp.size(), 1u);
  ASSERT_EQ(pp[0].vertices.size(), 3u);
  expectNear(pp[0].vertices[2].p, {100, 50});
  // A closed square crossed by a vertical line: removing the right part leaves an open U.
  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  pp = trim(sq, {Line{{50, -10}, {50, 110}}}, {100, 50});
  ASSERT_EQ(pp.size(), 1u);
  EXPECT_FALSE(pp[0].closed);
  ASSERT_EQ(pp[0].vertices.size(), 4u);
  expectNear(pp[0].vertices.front().p, {50, 100});
  expectNear(pp[0].vertices[1].p, {0, 100});
  expectNear(pp[0].vertices.back().p, {50, 0});
  // An arc segment keeps its curvature when cut: a half-circle bulge cut in the middle.
  const Polyline bulged{{{{0, 0}, 1}, {{20, 0}}}, false};  // bulge 1: a CCW half circle below the chord
  pp = trim(bulged, {Line{{10, -20}, {10, 20}}}, {18, -6});
  ASSERT_EQ(pp.size(), 1u);
  EXPECT_NEAR(pp[0].vertices[0].bulge, std::tan(kPi / 8), 1e-9);  // a quarter circle
}

TEST(Geom2dEdit, Extend) {
  const std::vector<Curve> wall{Line{{100, -50}, {100, 50}}};
  auto x = extend(Line{{0, 0}, {50, 0}}, wall, {45, 0});
  ASSERT_TRUE(x);
  expectNear(asLine(*x).b, {100, 0});
  expectNear(asLine(*x).a, {0, 0});
  // The start end, towards a boundary behind it.
  x = extend(Line{{0, 0}, {50, 0}}, {Line{{-30, -5}, {-30, 5}}}, {2, 0});
  ASSERT_TRUE(x);
  expectNear(asLine(*x).a, {-30, 0});
  EXPECT_FALSE(extend(Line{{0, 0}, {50, 0}}, {Line{{0, 10}, {50, 10}}}, {45, 0}));
  // An arc around its circle to a line.
  x = extend(Arc{{0, 0}, 10, 0, kPi / 4}, {Line{{0, 0}, {0, 20}}}, {7, 7});
  ASSERT_TRUE(x);
  EXPECT_NEAR(asArc(*x).end, kPi / 2, 1e-9);
  EXPECT_NEAR(asArc(*x).start, 0, 1e-12);
  // An elliptical arc.
  x = extend(Ellipse{{0, 0}, {20, 0}, 0.5, 0, kPi / 4}, {Line{{-40, 0}, {40, 0}}}, {14, 7});
  ASSERT_TRUE(x);
  expectNear(end(*x), {-20, 0}, 1e-7);
  EXPECT_THROW(extend(Circle{{0, 0}, 5}, wall, {5, 0}), Error);
  EXPECT_THROW(extend(Ellipse{{0, 0}, {5, 0}, 0.5, 0, kTwoPi}, wall, {5, 0}), Error);
  // A polyline's last segment.
  const Polyline pl{{{{0, 0}}, {{50, 0}}, {{50, 50}}}, false};
  auto px = extend(pl, {Line{{0, 80}, {100, 80}}}, {50, 45});
  ASSERT_TRUE(px);
  expectNear(px->vertices[2].p, {50, 80});
}

TEST(Geom2dEdit, OffsetExactCurves) {
  expectNear(asLine(offset(Line{{0, 0}, {10, 0}}, 2)).a, {0, 2});
  EXPECT_EQ(std::get<Circle>(offset(Circle{{0, 0}, 10}, 3)).r, 7);
  EXPECT_EQ(std::get<Circle>(offset(Circle{{0, 0}, 10}, -3)).r, 13);
  EXPECT_THROW(offset(Circle{{0, 0}, 10}, 10), Error);
  EXPECT_EQ(asArc(offset(Arc{{0, 0}, 10, 0, 1}, -1)).r, 11);
  EXPECT_EQ(offsetSide(Line{{0, 0}, {10, 0}}, {5, 1}), 1);
  EXPECT_EQ(offsetSide(Line{{0, 0}, {10, 0}}, {5, -1}), -1);
  EXPECT_EQ(offsetSide(Circle{{0, 0}, 10}, {1, 1}), 1);
  EXPECT_EQ(offsetSide(Circle{{0, 0}, 10}, {20, 1}), -1);
}

TEST(Geom2dEdit, OffsetEllipsesAndSplinesWithinTolerance) {
  const Ellipse e{{0, 0}, {50, 0}, 0.6, 0, kTwoPi};
  const Curve o = offset(e, -5, 1e-3);  // outwards
  ASSERT_TRUE(std::holds_alternative<Spline>(o));
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(0, kTwoPi);
  for (int i = 0; i < 200; ++i) {
    const double t = u(rng);
    const Vec2 q = pointAt(e, t) + perp(unit(derivativeAt(e, t))) * -5;
    EXPECT_LT(closest(o, q).distance, 2e-3) << t;
    // Every point of the offset is 5 from the ellipse.
    const Range r = range(o);
    const double s = r.t0 + (r.t1 - r.t0) * i / 199.0;
    EXPECT_NEAR(closest(e, pointAt(o, s)).distance, 5, 2e-3) << s;
  }
  const Spline sp{3, {{0, 0}, {30, 40}, {70, -40}, {100, 0}}, {}, {0, 0, 0, 0, 1, 1, 1, 1}};
  const Curve so = offset(sp, 2, 1e-3);
  for (int i = 0; i <= 50; ++i) {
    const Range r = range(so);
    EXPECT_NEAR(closest(sp, pointAt(so, r.t0 + (r.t1 - r.t0) * i / 50.0)).distance, 2, 2e-3);
  }
}

TEST(Geom2dEdit, OffsetPolylines) {
  // A square offset inwards by 10 (CCW: left is inside).
  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  Polyline o = offset(sq, 10).at(0);
  ASSERT_EQ(o.vertices.size(), 4u);
  EXPECT_TRUE(o.closed);
  expectNear(o.vertices[0].p, {10, 10});
  expectNear(o.vertices[1].p, {90, 10});
  expectNear(o.vertices[2].p, {90, 90});
  expectNear(o.vertices[3].p, {10, 90});
  // Outwards: the corners are mitred (the offset lines meet).
  o = offset(sq, -10).at(0);
  expectNear(o.vertices[0].p, {-10, -10});
  // An open polyline with an arc: the arc's radius grows by the offset on its outside.
  const Polyline slot{{{{0, 0}}, {{100, 0}, 1}, {{100, 40}}, {{0, 40}}}, false};
  o = offset(slot, -5).at(0);  // to the right, outside the slot
  ASSERT_EQ(o.vertices.size(), 4u);
  expectNear(o.vertices[0].p, {0, -5});
  expectNear(o.vertices[1].p, {100, -5});
  expectNear(o.vertices[2].p, {100, 45});
  EXPECT_NEAR(o.vertices[1].bulge, 1, 1e-9);  // still a half circle, radius 25
  // Round the outside of a hairpin; inside it there is no room.
  const Polyline u{{{{0, 0}}, {{50, 0}}, {{0, 0.0001}}}, false};
  EXPECT_EQ(offset(u, -2).size(), 1u);
  EXPECT_THROW(offset(u, 2), Error);
  // At a sharp corner, the side is the one the corner points to.
  const Polyline spike{{{{0, 0}}, {{100, 0}}, {{0, 20}}}, false};
  EXPECT_EQ(offsetSide(spike, {110, 5}), -1);
  EXPECT_EQ(offsetSide(spike, {110, -5}), -1);
  EXPECT_EQ(offsetSide(spike, {50, 5}), 1);
}

TEST(Geom2dEdit, OffsetComesApart) {
  // Two rooms joined by a corridor 10 wide: 6 inside, the corridor is gone and two loops are left.
  // They end where the arcs round the corners at its mouths meet.
  const Polyline rooms{{{{0, 0}}, {{50, 0}}, {{50, 20}}, {{100, 20}}, {{100, 0}}, {{150, 0}},
                        {{150, 50}}, {{100, 50}}, {{100, 30}}, {{50, 30}}, {{50, 50}}, {{0, 50}}}, true};
  auto o = offset(rooms, 6);
  ASSERT_EQ(o.size(), 2u);
  for (const Polyline& p : o) {
    EXPECT_TRUE(p.closed);
    double left = HUGE_VAL, right = -HUGE_VAL;
    for (const Vertex& v : p.vertices) left = std::min(left, v.p.x), right = std::max(right, v.p.x);
    EXPECT_NEAR(right - left, 50 - std::sqrt(11) - 6, 1e-9);
  }
  // A corridor exactly twice as wide as the distance: nothing of zero width is left in it.
  o = offset(rooms, 5);
  ASSERT_EQ(o.size(), 2u);
  // Too far: nothing is left.
  EXPECT_THROW(offset(rooms, 26), Error);
  // An arc smaller than the distance goes: a rounded square becomes a sharp one.
  const double b = std::tan(kPi / 8);
  const Polyline rounded{{{{5, 0}}, {{95, 0}, b}, {{100, 5}}, {{100, 95}, b}, {{95, 100}}, {{5, 100}, b},
                          {{0, 95}}, {{0, 5}, b}}, true};
  o = offset(rounded, 10);
  ASSERT_EQ(o.size(), 1u);
  ASSERT_EQ(o[0].vertices.size(), 4u);
  for (const Vertex& v : o[0].vertices) {
    EXPECT_EQ(v.bulge, 0);
    EXPECT_NEAR(std::abs(v.p.x - 50), 40, 1e-9);
    EXPECT_NEAR(std::abs(v.p.y - 50), 40, 1e-9);
  }
  // Far from the origin, as survey drawings are.
  Polyline far = rooms;
  for (Vertex& v : far.vertices) v.p = v.p + Vec2{5e8, 4e9};
  EXPECT_EQ(offset(far, 6).size(), 2u);
  // One that crosses itself is offset in one piece.
  const Polyline eight{{{{0, 0}}, {{100, 100}}, {{100, 0}}, {{0, 100}}}, true};
  EXPECT_EQ(offset(eight, 5).size(), 1u);
}

TEST(Geom2dEdit, OffsetsOfRandomShapesAreCleanAndComplete) {
  std::mt19937 rng(23);
  std::uniform_real_distribution<double> u(0, 1);
  int loops = 0, arcs = 0, empty = 0;
  for (int round = 0; round < 600; ++round) {
    // Star-shaped about the origin, so it doesn't cross itself; some sides are arcs.
    Polyline pl;
    pl.closed = round % 3 != 0;
    const int n = 4 + int(u(rng) * 20);
    for (int i = 0; i < n; ++i) {
      const double a = kTwoPi * (i + 0.8 * u(rng)) / n * (pl.closed ? 1 : 0.9);
      const bool arc = round % 2 == 1 && u(rng) < 0.4;
      pl.vertices.push_back({polar(a, 30 + 70 * u(rng)), arc ? 0.5 * (u(rng) - 0.5) : 0.0});
    }
    const auto segs = segments(pl);
    bool crosses = false;
    for (size_t i = 0; i < segs.size(); ++i) {
      for (size_t j = i + 1; j < segs.size(); ++j) {
        for (const Hit& h : intersect(segs[i].curve, segs[j].curve)) {
          const bool corner = std::any_of(pl.vertices.begin(), pl.vertices.end(),
                                          [&](const Vertex& v) { return dist(v.p, h.point) < 1e-6; });
          crosses |= !corner;
        }
      }
    }
    if (crosses) continue;
    const double d = (u(rng) < 0.5 ? -1 : 1) * (1 + 25 * u(rng));
    auto distance = [](const std::vector<Segment>& to, Vec2 p) {
      double best = HUGE_VAL;
      for (const auto& s : to) best = std::min(best, closest(s.curve, p).distance);
      return best;
    };
    std::vector<Polyline> out;
    try {
      out = offset(pl, d);
    } catch (const Error&) {
      ++empty;
    }
    std::vector<Segment> got;
    for (const Polyline& o : out) {
      SCOPED_TRACE(round);
      if (pl.closed) EXPECT_TRUE(o.closed);
      loops += o.closed;
      for (const Segment& s : segments(o)) {
        got.push_back(s);
        arcs += std::holds_alternative<Arc>(s.curve);
        // Nowhere nearer than the distance, and on the right side.
        const Range r = range(s.curve);
        for (int k = 0; k <= 8; ++k) {
          const Vec2 p = pointAt(s.curve, r.t0 + (r.t1 - r.t0) * k / 8);
          EXPECT_GT(distance(segs, p), std::abs(d) - 1e-6);
          if (k == 4) EXPECT_EQ(offsetSide(pl, p), d > 0 ? 1 : -1);
        }
      }
    }
    // It doesn't cross itself.
    for (size_t i = 0; i < got.size(); ++i) {
      for (size_t j = i + 1; j < got.size(); ++j) {
        for (const Hit& h : intersect(got[i].curve, got[j].curve)) {
          EXPECT_LT(std::min(dist(h.point, start(got[i].curve)), dist(h.point, end(got[i].curve))), 1e-6) << round;
        }
      }
    }
    // Nothing is missing: whatever is square to a side at the distance, and not nearer to
    // another one, is on it.
    for (const Segment& s : segs) {
      const Range r = range(s.curve);
      for (int k = 1; k < 20; ++k) {
        const double t = r.t0 + (r.t1 - r.t0) * k / 20;
        const Vec2 p = pointAt(s.curve, t) + perp(unit(derivativeAt(s.curve, t))) * (s.reversed ? -d : d);
        if (distance(segs, p) < std::abs(d) - 1e-6) continue;
        EXPECT_LT(distance(got, p), 1e-5) << round;
      }
    }
  }
  EXPECT_GT(loops, 300);
  EXPECT_GT(arcs, 300);
  EXPECT_LT(empty, 100);
  std::printf("%d loops, %d arcs, %d with nothing left\n", loops, arcs, empty);
}

TEST(Geom2dEdit, ExtendSplines) {
  // Clamped, not clamped (DXF writes those too) and rational: straight on to the line.
  const Spline clamped{3, {{0, 0}, {30, 40}, {70, -40}, {100, 0}}, {}, {0, 0, 0, 0, 1, 1, 1, 1}};
  const Spline open{3, {{0, 0}, {30, 40}, {70, -40}, {100, 0}, {120, 30}}, {}, {0, 1, 2, 3, 4, 5, 6, 7, 8}};
  Spline rational = clamped;
  rational.weights = {1, 2, 0.5, 3};
  for (const Spline& s : {clamped, open, rational}) {
    for (bool atStart : {false, true}) {
      const Curve wall = atStart ? Line{{-50, -500}, {-50, 500}} : Line{{200, -500}, {200, 500}};
      const Vec2 end0 = atStart ? start(s) : end(s);
      const Range r = range(s);
      const Vec2 dir = unit(derivativeAt(s, atStart ? r.t0 : r.t1)) * (atStart ? -1.0 : 1.0);
      const auto x = extend(s, {wall}, end0);
      ASSERT_TRUE(x);
      EXPECT_NO_THROW(validate(*x));
      const Vec2 to = atStart ? start(*x) : end(*x);
      EXPECT_NEAR(to.x, atStart ? -50 : 200, 1e-7);
      EXPECT_NEAR(cross(dir, to - end0), 0, 1e-7);
      expectNear(atStart ? end(*x) : start(*x), atStart ? end(s) : start(s));
      // The old part is as it was, and the new one is straight.
      for (int k = 0; k <= 20; ++k) {
        EXPECT_LT(closest(*x, pointAt(s, r.t0 + (r.t1 - r.t0) * k / 20)).distance, 1e-6);
        EXPECT_LT(closest(*x, end0 + (to - end0) * (k / 20.0)).distance, 1e-6);
      }
      EXPECT_NEAR(length(*x), length(s) + dist(end0, to), 1e-3);
    }
  }
  EXPECT_FALSE(extend(clamped, {Line{{-50, 500}, {200, 500}}}, {100, 0}));  // nothing in the way
}

TEST(Geom2dEdit, FilletPolylineCorners) {
  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  const double quarter = std::tan(kPi / 8);
  auto f = filletCorner(sq, 0, 1, 10);
  EXPECT_EQ(f.vertexNow, (std::vector<std::optional<size_t>>{0, std::nullopt, 3, 4}));
  EXPECT_EQ(f.bNow, 2u);
  ASSERT_EQ(f.polyline.vertices.size(), 5u);
  expectNear(f.polyline.vertices[1].p, {90, 0});
  EXPECT_NEAR(f.polyline.vertices[1].bulge, quarter, 1e-12);
  expectNear(f.polyline.vertices[2].p, {100, 10});
  // Either order, and the corner at the seam of a closed polyline.
  f = filletCorner(sq, 0, 3, 10);
  ASSERT_EQ(f.polyline.vertices.size(), 5u);
  EXPECT_NEAR(length(segments(f.polyline)[0].curve), kPi * 5, 1e-9);
  // An existing round corner gets another radius, or becomes sharp again.
  const Polyline once = filletCorner(sq, 0, 1, 10).polyline;
  f = filletCorner(once, 0, 2, 25);
  ASSERT_EQ(f.polyline.vertices.size(), 5u);
  expectNear(f.polyline.vertices[1].p, {75, 0});
  expectNear(f.polyline.vertices[2].p, {100, 25});
  f = filletCorner(once, 2, 0, 0);
  ASSERT_EQ(f.polyline.vertices.size(), 4u);
  expectNear(f.polyline.vertices[1].p, {100, 0});
  EXPECT_EQ(f.polyline.vertices[1].bulge, 0);
  // Between a side and an arc: tangent to both.
  const Polyline mixed{{{{0, 0}}, {{100, 0}, 0.3}, {{100, 80}}, {{0, 80}}}, false};
  f = filletCorner(mixed, 0, 1, 8);
  ASSERT_EQ(f.polyline.vertices.size(), 5u);
  const auto segs = segments(f.polyline);
  for (size_t i : {0u, 1u}) {
    auto dir = [&](const Segment& s, bool atEnd) {
      const Range r = range(s.curve);
      const Vec2 d = unit(derivativeAt(s.curve, atEnd != s.reversed ? r.t1 : r.t0));
      return s.reversed ? -d : d;
    };
    EXPECT_NEAR(cross(dir(segs[i], true), dir(segs[i + 1], false)), 0, 1e-9);
    EXPECT_GT(dot(dir(segs[i], true), dir(segs[i + 1], false)), 0);
  }
  EXPECT_NEAR(std::get<Arc>(segs[1].curve).r, 8, 1e-9);
  // Refused, with the reason: no room, no corner, not beside each other.
  EXPECT_THROW(filletCorner(sq, 0, 1, 101), Error);
  EXPECT_THROW(filletCorner(sq, 0, 0, 5), Error);
  EXPECT_THROW(filletCorner(sq, 0, 2, 0), Error);  // parallel
  const Polyline zig{{{{0, 0}}, {{10, 0}}, {{10, 10}}, {{20, 10}}, {{20, 20}}}, false};
  EXPECT_THROW(filletCorner(zig, 0, 3, 1), Error);
  const Polyline straight{{{{0, 0}}, {{10, 0}}, {{20, 0}}}, false};
  EXPECT_THROW(filletCorner(straight, 0, 1, 1), Error);
}

TEST(Geom2dEdit, FilletAllCorners) {
  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  auto all = filletCorners(sq, 10);
  EXPECT_EQ(all.rounded, 4u);
  EXPECT_EQ(all.left, 0u);
  ASSERT_EQ(all.polyline.vertices.size(), 8u);
  double around = 0;
  for (const auto& x : segments(all.polyline)) around += length(x.curve);
  EXPECT_NEAR(around, 4 * 80 + 2 * kPi * 10, 1e-9);
  EXPECT_EQ(all.vertexNow, (std::vector<std::optional<size_t>>(4)));
  // Each side is the straight one it was.
  for (size_t i = 0; i < 4; ++i) {
    ASSERT_TRUE(all.sideNow[i]);
    const Curve now = segments(all.polyline)[*all.sideNow[i]].curve, was = segments(sq)[i].curve;
    ASSERT_TRUE(std::holds_alternative<Line>(now));
    EXPECT_NEAR(length(now), 80, 1e-9);
    expectNear(pointAt(now, 0.5), pointAt(was, 0.5));
  }
  // What is round already isn't a corner; an open one keeps its ends.
  EXPECT_EQ(filletCorners(all.polyline, 5).rounded, 0u);
  EXPECT_EQ(filletCorners(all.polyline, 5).left, 0u);
  const Polyline open{{{{0, 0}}, {{100, 0}}, {{100, 5}}, {{0, 5}}, {{0, 50}}}, false};
  all = filletCorners(open, 4);  // two of its corners share a side of 5
  EXPECT_EQ(all.rounded, 2u);
  EXPECT_EQ(all.left, 1u);
  EXPECT_EQ(all.vertexNow.front(), 0u);
  EXPECT_EQ(all.vertexNow.back(), all.polyline.vertices.size() - 1);
  EXPECT_EQ(filletCorners(open, 400).rounded, 0u);
  EXPECT_THROW(filletCorners(sq, 0), Error);
  // Two sides only, and a side without length.
  EXPECT_EQ(filletCorners({{{{0, 0}}, {{10, 0}}, {{10, 0}}, {{10, 10}}}, false}, 1).rounded, 0u);
  EXPECT_EQ(filletCorners({{{{0, 0}}, {{10, 0}}}, false}, 1).rounded, 0u);
  EXPECT_EQ(filletCorners({{{{0, 0}, 1}, {{10, 0}, 1}}, true}, 1).rounded, 0u);  // a circle
}

TEST(Geom2dEdit, FilletLines) {
  // An L corner at the origin, legs along +X and +Y.
  const Line a{{0, 0}, {100, 0}}, b{{0, 0}, {0, 100}};
  Fillet f = fillet(a, {50, 0}, b, {0, 50}, 10);
  ASSERT_TRUE(f.arc && f.a && f.b);
  expectNear(f.arc->c, {10, 10});
  EXPECT_EQ(f.arc->r, 10);
  expectNear(asLine(*f.a).a, {10, 0});
  expectNear(asLine(*f.a).b, {100, 0});
  expectNear(asLine(*f.b).a, {0, 10});
  EXPECT_NEAR(sweep(f.arc->start, f.arc->end), kPi / 2, 1e-9);
  // Lines that don't reach each other are extended.
  f = fillet(Line{{20, 0}, {100, 0}}, {50, 0}, Line{{0, 20}, {0, 100}}, {0, 50}, 5);
  expectNear(asLine(*f.a).a, {5, 0});
  expectNear(asLine(*f.b).a, {0, 5});
  // Crossing lines: the picks choose the quadrant.
  const Line h{{-50, 0}, {50, 0}}, v{{0, -50}, {0, 50}};
  f = fillet(h, {-30, 0}, v, {0, -30}, 5);
  expectNear(f.arc->c, {-5, -5});
  expectNear(asLine(*f.a).a, {-50, 0});
  expectNear(asLine(*f.a).b, {-5, 0});
  // Radius 0: a sharp corner.
  f = fillet(Line{{20, 0}, {100, 0}}, {50, 0}, Line{{0, 20}, {0, 100}}, {0, 50}, 0);
  EXPECT_FALSE(f.arc);
  expectNear(asLine(*f.a).a, {0, 0});
  expectNear(asLine(*f.b).a, {0, 0});
  EXPECT_THROW(fillet(h, {1, 0}, Line{{0, 5}, {10, 5}}, {1, 5}, 1), Error);  // parallel
  EXPECT_THROW(fillet(Line{{0, 0}, {10, 0}}, {5, 0}, Line{{0, 0}, {0, 10}}, {0, 5}, 50), Error);
}

TEST(Geom2dEdit, FilletArcsAndCircles) {
  // A line and a circle: the fillet arc is tangent to both.
  const Line l{{-100, 0}, {100, 0}};
  const Circle c{{0, 30}, 20};
  Fillet f = fillet(l, {-40, 0}, c, {-20, 30}, 8);
  ASSERT_TRUE(f.arc);
  EXPECT_FALSE(f.b);                            // circles are left whole
  EXPECT_NEAR(f.arc->c.y, 8, 1e-9);             // 8 above the line
  EXPECT_NEAR(dist(f.arc->c, c.c), 28, 1e-9);   // externally tangent
  expectNear(asLine(*f.a).a, {-100, 0});        // the left part stays
  EXPECT_LT(f.arc->c.x, 0);
  // An arc and a line meeting at a corner.
  const Arc a{{0, 0}, 50, 0, kPi / 2};  // quarter arc from (50,0) to (0,50)
  const Line down{{0, 50}, {0, -50}};
  f = fillet(a, {35, 35}, down, {0, 10}, 5);
  ASSERT_TRUE(f.arc && f.a && f.b);
  EXPECT_NEAR(dist(f.arc->c, a.c), 45, 1e-9);  // internally tangent to the arc
  EXPECT_NEAR(f.arc->c.x, 5, 1e-9);
  const Arc& ta = asArc(*f.a);
  EXPECT_NEAR(ta.start, 0, 1e-12);
  EXPECT_LT(ta.end, kPi / 2);
}

TEST(Geom2dEdit, ChamferLines) {
  const Line a{{0, 0}, {100, 0}}, b{{0, 0}, {0, 100}};
  Chamfer c = chamfer(a, {50, 0}, b, {0, 50}, 10, 20);
  expectNear(c.a.a, {10, 0});
  expectNear(c.a.b, {100, 0});
  expectNear(c.b.a, {0, 20});
  ASSERT_TRUE(c.edge);
  expectNear(c.edge->a, {10, 0});
  expectNear(c.edge->b, {0, 20});
  // Lines that don't reach the corner are lengthened; a line keeps its direction.
  c = chamfer(Line{{100, 0}, {30, 0}}, {80, 0}, Line{{0, 40}, {0, 90}}, {0, 60}, 10, 10);
  expectNear(c.a.a, {100, 0});
  expectNear(c.a.b, {10, 0});
  expectNear(c.b.a, {0, 10});
  // Of crossing lines, the picked parts stay.
  c = chamfer(Line{{-50, 0}, {50, 0}}, {-20, 0}, Line{{0, -50}, {0, 50}}, {0, 20}, 5, 5);
  expectNear(c.a.a, {-50, 0});
  expectNear(c.a.b, {-5, 0});
  expectNear(c.b.a, {0, 5});
  // No distance: a sharp corner. One distance: the edge starts at the corner.
  c = chamfer(Line{{30, 0}, {100, 0}}, {50, 0}, b, {0, 50}, 0, 0);
  EXPECT_FALSE(c.edge);
  expectNear(c.a.a, {0, 0});
  c = chamfer(a, {50, 0}, b, {0, 50}, 0, 20);
  ASSERT_TRUE(c.edge);
  expectNear(c.edge->a, {0, 0});
  EXPECT_THROW(chamfer(a, {50, 0}, b, {0, 50}, 100, 10), Error);
  EXPECT_THROW(chamfer(a, {50, 0}, b, {0, 50}, -1, 10), Error);
  EXPECT_THROW(chamfer(a, {50, 0}, Line{{0, 5}, {100, 5}}, {50, 5}, 1, 1), Error);
}

TEST(Geom2dEdit, ChamferPolylineCorners) {
  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  auto c = chamferCorner(sq, 0, 1, 10, 20);
  ASSERT_EQ(c.polyline.vertices.size(), 5u);
  expectNear(c.polyline.vertices[1].p, {90, 0});
  expectNear(c.polyline.vertices[2].p, {100, 20});
  EXPECT_EQ(c.vertexNow, (std::vector<std::optional<size_t>>{0, std::nullopt, 3, 4}));
  EXPECT_EQ(c.bNow, 2u);
  // The distances go with the sides, whichever was picked first.
  c = chamferCorner(sq, 1, 0, 20, 10);
  expectNear(c.polyline.vertices[1].p, {90, 0});
  expectNear(c.polyline.vertices[2].p, {100, 20});
  // A chamfer or a fillet that is there becomes another one, or sharp.
  const Polyline once = c.polyline;
  c = chamferCorner(once, 0, 2, 30, 30);
  ASSERT_EQ(c.polyline.vertices.size(), 5u);
  expectNear(c.polyline.vertices[1].p, {70, 0});
  c = chamferCorner(once, 0, 2, 0, 0);
  ASSERT_EQ(c.polyline.vertices.size(), 4u);
  expectNear(c.polyline.vertices[1].p, {100, 0});
  c = chamferCorner(filletCorner(sq, 3, 0, 10).polyline, 4, 1, 5, 5);  // across the seam
  EXPECT_EQ(c.polyline.vertices.size(), 5u);
  EXPECT_THROW(chamferCorner(sq, 0, 1, 100, 10), Error);
  EXPECT_THROW(chamferCorner(sq, 0, 1, 0, 0), Error);
  EXPECT_THROW(chamferCorner(sq, 0, 2, 1, 1), Error);
  EXPECT_THROW(chamferCorner({{{{0, 0}, 0.5}, {{100, 0}}, {{100, 100}}}, false}, 0, 1, 5, 5), Error);

  auto all = chamferCorners(sq, 10, 20);
  EXPECT_EQ(all.rounded, 4u);
  EXPECT_EQ(all.polyline.vertices.size(), 8u);
  // Before each corner 10, after it 20.
  for (size_t i = 0; i < 4; ++i) {
    ASSERT_TRUE(all.sideNow[i]);
    EXPECT_NEAR(length(segments(all.polyline)[*all.sideNow[i]].curve), 70, 1e-9);
  }
  // Beside an arc it doesn't fit.
  all = chamferCorners({{{{0, 0}}, {{100, 0}, 0.3}, {{100, 80}}, {{0, 80}}, {{0, 40}}}, false}, 5, 5);
  EXPECT_EQ(all.rounded, 1u);
  EXPECT_EQ(all.left, 2u);
  EXPECT_THROW(chamferCorners(sq, 0, 0), Error);
}

TEST(Geom2dEdit, Break) {
  auto two = breakAt(Curve{Line{{0, 0}, {100, 0}}}, {60, 5}, {20, -5});  // in either order
  ASSERT_EQ(two.size(), 2u);
  expectNear(asLine(two[0]).b, {20, 0});
  expectNear(asLine(two[1]).a, {60, 0});
  two = breakAt(Curve{Line{{0, 0}, {100, 0}}}, {30, 0}, {30, 0});
  ASSERT_EQ(two.size(), 2u);
  expectNear(asLine(two[0]).b, asLine(two[1]).a);
  two = breakAt(Curve{Line{{0, 0}, {100, 0}}}, {30, 0}, {200, 0});  // past the end
  ASSERT_EQ(two.size(), 1u);
  expectNear(asLine(two[0]).b, {30, 0});
  EXPECT_THROW(breakAt(Curve{Line{{0, 0}, {100, 0}}}, {-5, 0}, {200, 0}), Error);
  EXPECT_THROW(breakAt(Curve{Line{{0, 0}, {100, 0}}}, {0, 0}, {-5, 0}), Error);
  // A circle loses what is counter-clockwise from the first point.
  auto one = breakAt(Curve{Circle{{0, 0}, 10}}, {10, 0}, {0, 10});
  ASSERT_EQ(one.size(), 1u);
  EXPECT_NEAR(length(one[0]), 15 * kPi, 1e-9);
  one = breakAt(Curve{Circle{{0, 0}, 10}}, {0, 10}, {10, 0});
  EXPECT_NEAR(length(one[0]), 5 * kPi, 1e-9);
  EXPECT_THROW(breakAt(Curve{Circle{{0, 0}, 10}}, {10, 0}, {20, 0}), Error);

  const Polyline sq{{{{0, 0}}, {{100, 0}}, {{100, 100}}, {{0, 100}}}, true};
  auto pl = breakAt(sq, {50, 0}, {50, 0});
  ASSERT_EQ(pl.size(), 1u);
  EXPECT_FALSE(pl[0].closed);
  expectNear(pl[0].vertices.front().p, {50, 0});
  expectNear(pl[0].vertices.back().p, {50, 0});
  for (const auto& [p, q] : {std::pair{Vec2{50, 0}, Vec2{100, 30}}, {Vec2{100, 30}, Vec2{50, 0}}, {Vec2{0, 40}, Vec2{40, 0}}}) {
    pl = breakAt(sq, p, q);
    ASSERT_EQ(pl.size(), 1u);
    double left = 0;
    for (const auto& s : segments(pl[0])) left += length(s.curve);
    EXPECT_NEAR(left, 320, 1e-9);
  }
  pl = breakAt({{{{0, 0}}, {{100, 0}}, {{100, 100}}}, false}, {100, 0}, {100, 0});
  ASSERT_EQ(pl.size(), 2u);
  EXPECT_EQ(pl[0].vertices.size(), 2u);
}

TEST(Geom2dEdit, JoinInLine) {
  auto l = joinInLine({Line{{10, 10}, {20, 20}}, Line{{50, 50}, {40, 40}}, Line{{0, 0}, {5, 5}}});
  ASSERT_TRUE(l);
  expectNear(asLine(*l).a, {0, 0});
  expectNear(asLine(*l).b, {50, 50});
  EXPECT_FALSE(joinInLine({Line{{0, 0}, {10, 0}}, Line{{20, 1}, {30, 1}}}));
  EXPECT_FALSE(joinInLine({Line{{0, 0}, {10, 0}}}));
  EXPECT_FALSE(joinInLine({Line{{0, 0}, {10, 0}}, Circle{{0, 0}, 1}}));
  const auto arc = [](double a, double b) { return Curve{Arc{{1, 2}, 10, normAngle(a * kDeg), normAngle(b * kDeg)}}; };
  // The largest gap stays; of equal ones the one behind the first arc.
  auto a = joinInLine({arc(0, 90), arc(100, 180)});
  EXPECT_NEAR(length(*a), 10 * kPi, 1e-9);
  a = joinInLine({arc(90, 180), arc(0, 80), arc(180, 200)});
  EXPECT_NEAR(asArc(*a).start, 0, 1e-9);
  EXPECT_NEAR(asArc(*a).end, 200 * kDeg, 1e-9);
  a = joinInLine({arc(0, 90), arc(180, 270)});
  EXPECT_NEAR(asArc(*a).start, 0, 1e-9);
  EXPECT_NEAR(asArc(*a).end, 270 * kDeg, 1e-9);
  a = joinInLine({arc(300, 60), arc(200, 310)});  // over each other, across 0
  EXPECT_NEAR(asArc(*a).start, 200 * kDeg, 1e-9);
  EXPECT_NEAR(asArc(*a).end, 60 * kDeg, 1e-9);
  a = joinInLine({arc(10, 120), arc(120, 250), arc(250, 10)});
  EXPECT_TRUE(std::holds_alternative<Circle>(*a));
  EXPECT_FALSE(joinInLine({arc(0, 90), Arc{{1, 2}, 11, 2, 3}}));
  // The same ellipse, once measured from its other end.
  const auto e = joinInLine({Ellipse{{0, 0}, {10, 0}, 0.5, 0, 1}, Ellipse{{0, 0}, {-10, 0}, 0.5, 1 + kPi, 2 + kPi}});
  ASSERT_TRUE(e);
  expectNear(start(*e), {10, 0});
  expectNear(end(*e), pointAt(Ellipse{{0, 0}, {10, 0}, 0.5, 0, kTwoPi}, 2));
}

TEST(Geom2dEdit, JoinTouching) {
  const auto line = [](Vec2 a, Vec2 b) { return Polyline{{{a}, {b}}, false}; };
  // Given in any order and direction; the first one says which way it runs.
  auto c = joinTouching({line({0, 0}, {10, 0}), line({20, 10}, {10, 0}), line({0, 0}, {-5, 5}), line({70, 70}, {80, 80})});
  ASSERT_EQ(c.size(), 1u);
  ASSERT_EQ(c[0].links.size(), 3u);
  EXPECT_EQ(c[0].links[0].piece, 2u);
  EXPECT_TRUE(c[0].links[0].reversed);
  EXPECT_EQ(c[0].links[1].at, 1u);
  ASSERT_EQ(c[0].polyline.vertices.size(), 4u);
  expectNear(c[0].polyline.vertices[0].p, {-5, 5});
  expectNear(c[0].polyline.vertices[3].p, {20, 10});
  EXPECT_FALSE(c[0].polyline.closed);
  // An arc against its direction keeps its shape.
  c = joinTouching({line({0, 0}, {10, 0}), Polyline{{{{10, 20}, -1}, {{10, 0}}}, false}});
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(c[0].polyline.vertices[1].bulge, 1);
  // Two rectangles at once.
  std::vector<Polyline> sides;
  for (double x : {0.0, 100.0}) {
    sides.push_back(line({x, 0}, {x + 50, 0}));
    sides.push_back(line({x, 20}, {x + 50, 20}));
    sides.push_back(line({x, 0}, {x, 20}));
    sides.push_back(line({x + 50, 20}, {x + 50, 0}));
  }
  c = joinTouching(sides);
  ASSERT_EQ(c.size(), 2u);
  for (const auto& k : c) {
    EXPECT_TRUE(k.polyline.closed);
    EXPECT_EQ(k.polyline.vertices.size(), 4u);
  }
  // The same line twice isn't a shape; closed ones and lone ones join nothing.
  EXPECT_TRUE(joinTouching({line({0, 0}, {10, 0}), line({10, 0}, {0, 0})}).empty());
  EXPECT_TRUE(joinTouching({Polyline{{{{0, 0}}, {{1, 0}}, {{1, 1}}}, true}, line({0, 0}, {-5, 0})}).empty());
  EXPECT_TRUE(joinTouching({}).empty());
}

TEST(Geom2dEdit, BrokenAndJoinedIsAsBefore) {
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(-100, 100), f(0, 1), bulge(-1, 1);
  for (int round = 0; round < 500; ++round) {
    Polyline pl;
    const size_t n = 2 + rng() % 8;
    for (size_t i = 0; i < n; ++i) pl.vertices.push_back({{u(rng), u(rng)}, rng() % 2 ? bulge(rng) : 0});
    pl.closed = n > 2 && rng() % 2;
    const auto measure = [](const Polyline& p) {
      double sum = 0;
      for (const auto& s : segments(p)) sum += length(s.curve);
      return sum;
    };
    const double sides = double(pl.closed ? n : n - 1);
    const Vec2 at = pointAt(pl, f(rng) * sides);
    std::vector<Polyline> parts = breakAt(pl, at, at);
    if (parts.size() == 2 && rng() % 2) std::swap(parts[0], parts[1]);
    double sum = 0;
    for (const auto& p : parts) sum += measure(p);
    EXPECT_NEAR(sum, measure(pl), 1e-6) << round;
    if (parts.size() < 2) continue;
    const auto again = joinTouching(parts);
    ASSERT_EQ(again.size(), 1u) << round;
    EXPECT_NEAR(measure(again[0].polyline), measure(pl), 1e-6) << round;
    // All corners cut or left, and none lost.
    try {
      const auto all = chamferCorners(pl, 1, 2);
      EXPECT_EQ(all.polyline.vertices.size(), n + all.rounded) << round;
      EXPECT_EQ(all.polyline.closed, pl.closed);
    } catch (const Error& e) {
      ADD_FAILURE() << round << ": " << e.what();
    }
  }
}
