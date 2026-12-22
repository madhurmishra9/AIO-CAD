// SPDX-License-Identifier: GPL-3.0-or-later
// 2D kernel (ADR-017) against analytic answers. tests/geom2d_occt_test.cpp checks against OCCT.
#include <gtest/gtest.h>

#include <random>

#include "error.h"
#include "geom2d/geom2d.h"

using namespace aiocad::geom2d;

namespace {

constexpr double kEps = 1e-9;

void near(Vec2 a, Vec2 b, double eps = kEps) {
  EXPECT_NEAR(a.x, b.x, eps);
  EXPECT_NEAR(a.y, b.y, eps);
}

double deg(double d) { return d * kPi / 180; }

// A clamped uniform cubic B-spline through the given control points.
Spline clampedCubic(std::vector<Vec2> poles) {
  Spline s;
  s.degree = 3;
  s.poles = std::move(poles);
  const size_t n = s.poles.size();
  for (int i = 0; i < 4; ++i) s.knots.push_back(0);
  for (size_t i = 1; i + 3 < n; ++i) s.knots.push_back(static_cast<double>(i));
  for (int i = 0; i < 4; ++i) s.knots.push_back(static_cast<double>(n - 3));
  return s;
}

}  // namespace

TEST(Geom2d, Angles) {
  EXPECT_NEAR(normAngle(-kPi / 2), 1.5 * kPi, kEps);
  EXPECT_EQ(normAngle(kTwoPi), 0);
  EXPECT_NEAR(sweep(deg(350), deg(10)), deg(20), kEps);
  EXPECT_NEAR(sweep(1, 1), kTwoPi, kEps);
}

TEST(Geom2d, LineBasics) {
  const Curve l = Line{{0, 0}, {3, 4}};
  EXPECT_NO_THROW(validate(l));
  EXPECT_DOUBLE_EQ(length(l), 5);
  near(midpoint(l), {1.5, 2});
  near(pointAt(l, 0.2), {0.6, 0.8});
  const auto c = closest(l, {3, 0});
  near(c.point, {27.0 / 25, 36.0 / 25});
  EXPECT_NEAR(c.distance, 12.0 / 5, kEps);
  EXPECT_EQ(closest(l, {-5, -5}).t, 0);  // clamped to the start
  EXPECT_THROW(validate(Line{{1, 1}, {1, 1}}), aiocad::Error);
}

TEST(Geom2d, ArcBasics) {
  const Arc a{{0, 0}, 2, deg(350), deg(100)};  // crosses 0°
  const Curve c = a;
  EXPECT_NEAR(range(c).t1, deg(110), kEps);
  EXPECT_NEAR(length(c), 2 * deg(110), kEps);
  near(start(c), polar(deg(350), 2));
  near(end(c), polar(deg(100), 2));
  near(midpoint(c), polar(deg(45), 2));
  const Box2 b = bounds(c);
  EXPECT_NEAR(b.max.x, 2, kEps);  // passes 0°
  EXPECT_NEAR(b.max.y, 2, kEps);  // passes 90°
  EXPECT_NEAR(b.min.x, 2 * std::cos(deg(100)), kEps);
  EXPECT_NEAR(b.min.y, 2 * std::sin(deg(350)), kEps);
  // Outside the sweep, the nearest end wins.
  near(closest(c, {-3, -0.1}).point, end(c), 1e-9);
  EXPECT_THROW(validate(Arc{{0, 0}, 1, 1, 1}), aiocad::Error);
  EXPECT_THROW(validate(Circle{{0, 0}, 0}), aiocad::Error);
}

TEST(Geom2d, TessellationHonoursTolerance) {
  for (double tol : {1.0, 0.1, 0.001}) {
    const Curve c = Circle{{5, 5}, 100};
    const auto pts = tessellate(c, tol);
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
      const Vec2 m = (pts[i] + pts[i + 1]) * 0.5;
      EXPECT_LE(100 - dist(m, {5, 5}), tol * 1.0001);
    }
    near(pts.front(), pts.back(), 1e-9);
  }
  EXPECT_EQ(tessellate(Line{{0, 0}, {1, 0}}, 0.1).size(), 2u);
  EXPECT_LE(tessellate(Circle{{0, 0}, 1e6}, 1e-9, 500).size(), 500u);
}

TEST(Geom2d, EllipseBasics) {
  Ellipse e{{1, 2}, {4, 0}, 0.5, 0, kTwoPi};
  const Curve c = e;
  EXPECT_TRUE(closed(c));
  near(pointAt(c, kPi / 2), {1, 4});
  const Box2 b = bounds(c);
  near(b.min, {-3, 0});
  near(b.max, {5, 4});
  // Perimeter (Ramanujan II is accurate to ~1e-10 relative here).
  const double A = 4, B = 2, h = (A - B) * (A - B) / ((A + B) * (A + B));
  EXPECT_NEAR(length(c), kPi * (A + B) * (1 + 3 * h / (10 + std::sqrt(4 - 3 * h))), 1e-6);
  // Rotated 30°: the box of a rotated ellipse is analytic too.
  Ellipse r{{0, 0}, polar(deg(30), 4), 0.5, 0, kTwoPi};
  const Box2 rb = bounds(r);
  const double hw = std::sqrt(16 * std::pow(std::cos(deg(30)), 2) + 4 * std::pow(std::sin(deg(30)), 2));
  EXPECT_NEAR(rb.max.x, hw, 1e-9);
  const auto cl = closest(r, {10, 10});
  // The closest point's normal points at the query.
  const Vec2 tangent = derivativeAt(r, cl.t);
  EXPECT_NEAR(dot(tangent, Vec2{10, 10} - cl.point), 0, 1e-6);
}

TEST(Geom2d, SplineEvaluation) {
  // A clamped quadratic Bézier: B(t) = (1-t)²P0 + 2t(1-t)P1 + t²P2.
  Spline s;
  s.degree = 2;
  s.poles = {{0, 0}, {1, 2}, {2, 0}};
  s.knots = {0, 0, 0, 1, 1, 1};
  EXPECT_NO_THROW(validate(s));
  near(pointAt(s, 0.5), {1, 1});
  near(pointAt(s, 0), {0, 0});
  near(pointAt(s, 1), {2, 0});
  near(derivativeAt(s, 0.5), {2, 0}, 1e-6);
  // A rational quadratic with w = (1, cos45°, 1) is an exact quarter circle.
  Spline q;
  q.degree = 2;
  q.poles = {{1, 0}, {1, 1}, {0, 1}};
  q.weights = {1, std::sqrt(0.5), 1};
  q.knots = {0, 0, 0, 1, 1, 1};
  for (double t = 0; t <= 1; t += 0.125) EXPECT_NEAR(norm(pointAt(q, t)), 1, 1e-12);
  EXPECT_NEAR(length(q), kPi / 2, 1e-7);
  // Bad definitions are rejected.
  Spline bad = s;
  bad.knots = {0, 0, 1, 0.5, 1, 1};
  EXPECT_THROW(validate(bad), aiocad::Error);
  bad = s;
  bad.weights = {1, -1, 1};
  EXPECT_THROW(validate(bad), aiocad::Error);
  bad = s;
  bad.knots.pop_back();
  EXPECT_THROW(validate(bad), aiocad::Error);
}

TEST(Geom2d, SplineTessellationIsAccurate) {
  const Spline s = clampedCubic({{0, 0}, {10, 30}, {20, -30}, {30, 30}, {40, 0}, {50, 10}});
  const auto pts = tessellate(s, 0.01);
  ASSERT_GT(pts.size(), 10u);
  near(pts.front(), {0, 0});
  near(pts.back(), {50, 10});
  // Every chord midpoint lies within the tolerance of the curve.
  for (size_t i = 0; i + 1 < pts.size(); ++i) {
    EXPECT_LE(closest(s, (pts[i] + pts[i + 1]) * 0.5).distance, 0.0105);
  }
}

TEST(Geom2d, LineIntersections) {
  auto h = intersect(Line{{0, 0}, {2, 2}}, Line{{0, 2}, {2, 0}});
  ASSERT_EQ(h.size(), 1u);
  near(h[0].point, {1, 1});
  EXPECT_NEAR(h[0].t1, 0.5, kEps);
  EXPECT_TRUE(intersect(Line{{0, 0}, {1, 0}}, Line{{0, 1}, {1, 1}}).empty());       // parallel
  EXPECT_TRUE(intersect(Line{{0, 0}, {1, 0}}, Line{{2, -1}, {2, 1}}).empty());      // beyond the end
  EXPECT_EQ(intersect(Line{{0, 0}, {1, 0}}, Line{{1, -1}, {1, 1}}).size(), 1u);     // touching an end
}

TEST(Geom2d, CircleIntersections) {
  auto h = intersect(Line{{-5, 0}, {5, 0}}, Circle{{0, 0}, 3});
  ASSERT_EQ(h.size(), 2u);
  near(h[0].point, {-3, 0});
  near(h[1].point, {3, 0});
  EXPECT_NEAR(h[1].t2, 0, kEps);
  h = intersect(Circle{{0, 0}, 3}, Line{{-5, 3}, {5, 3}});  // tangent, swapped order
  ASSERT_EQ(h.size(), 1u);
  near(h[0].point, {0, 3});
  EXPECT_NEAR(h[0].t1, kPi / 2, 1e-6);
  h = intersect(Circle{{0, 0}, 5}, Circle{{8, 0}, 5});
  ASSERT_EQ(h.size(), 2u);
  near(h[0].point, {4, 3});
  near(h[1].point, {4, -3});
  // An arc only hits within its sweep.
  h = intersect(Arc{{0, 0}, 5, 0, deg(90)}, Circle{{8, 0}, 5});
  ASSERT_EQ(h.size(), 1u);
  near(h[0].point, {4, 3});
  EXPECT_TRUE(intersect(Circle{{0, 0}, 1}, Circle{{0, 0}, 2}).empty());
  EXPECT_TRUE(intersect(Circle{{0, 0}, 1}, Circle{{5, 0}, 1}).empty());
}

TEST(Geom2d, NumericIntersections) {
  // An ellipse and a line through its centre.
  const Ellipse e{{0, 0}, {4, 0}, 0.5, 0, kTwoPi};
  auto h = intersect(e, Line{{-10, 0}, {10, 0}});
  ASSERT_EQ(h.size(), 2u);
  for (const auto& x : h) EXPECT_NEAR(std::abs(x.point.x), 4, 1e-9);
  // Ellipse with a circle: x²/16 + y²/4 = 1 and x² + y² = 9 → x² = 20/3, y² = 7/3.
  h = intersect(e, Circle{{0, 0}, 3});
  ASSERT_EQ(h.size(), 4u);
  for (const auto& x : h) {
    EXPECT_NEAR(x.point.x * x.point.x, 20.0 / 3, 1e-8);
    EXPECT_NEAR(x.point.y * x.point.y, 7.0 / 3, 1e-8);
  }
  // A wavy spline across a line: as many hits as sign changes along the curve.
  const Spline s = clampedCubic({{0, -10}, {10, 30}, {20, -40}, {30, 40}, {40, -30}, {50, 20}, {60, -10}});
  int crossings = 0;
  double prev = start(s).y;
  for (int i = 1; i <= 20000; ++i) {
    const double y = pointAt(s, range(s).t1 * i / 20000.0).y;
    crossings += (y < 0) != (prev < 0);
    prev = y;
  }
  ASSERT_GE(crossings, 4);
  h = intersect(s, Line{{-1, 0}, {61, 0}});
  ASSERT_EQ(h.size(), static_cast<size_t>(crossings));
  for (const auto& x : h) {
    EXPECT_NEAR(x.point.y, 0, 1e-8);
    near(pointAt(s, x.t1), x.point, 1e-7);
  }
}

TEST(Geom2d, TangentAndPerpendicularPoints) {
  auto t = tangentPoints(Circle{{0, 0}, 1}, {2, 0});
  ASSERT_EQ(t.size(), 2u);
  for (Vec2 p : t) EXPECT_NEAR(dot(p, p - Vec2{2, 0}), 0, kEps);  // radius ⟂ tangent
  EXPECT_TRUE(tangentPoints(Circle{{0, 0}, 1}, {0.5, 0}).empty());
  EXPECT_EQ(tangentPoints(Arc{{0, 0}, 1, 0, deg(90)}, {2, 0}).size(), 1u);
  const Ellipse e{{0, 0}, {4, 0}, 0.5, 0, kTwoPi};
  t = tangentPoints(e, {0, 5});
  ASSERT_EQ(t.size(), 2u);
  for (Vec2 p : t) {
    const Closest c = closest(e, p);
    EXPECT_NEAR(cross(derivativeAt(e, c.t), Vec2{0, 5} - p), 0, 1e-6);
  }
  auto pp = perpendicularPoints(Line{{0, 0}, {10, 0}}, {3, 7});
  ASSERT_EQ(pp.size(), 1u);
  near(pp[0], {3, 0});
  EXPECT_EQ(perpendicularPoints(Circle{{0, 0}, 2}, {5, 0}).size(), 2u);
  pp = perpendicularPoints(e, {0, 10});  // the two vertices on the y axis... and none else from far away
  ASSERT_EQ(pp.size(), 2u);
}

TEST(Geom2d, Transforms) {
  const Affine r = Affine::rotate(kPi / 2, {1, 1});
  near(r.apply({2, 1}), {1, 2});
  const Affine m = Affine::mirror({0, 0}, {1, 1});
  near(m.apply({1, 0}), {0, 1});
  EXPECT_TRUE(m.similarity());
  EXPECT_LT(m.det(), 0);
  EXPECT_FALSE(Affine::scale(2, 1).similarity());

  // A mirrored arc stays the same set of points.
  const Arc a{{1, 0}, 2, deg(10), deg(80)};
  const Curve ma = transform(a, m);
  ASSERT_TRUE(std::holds_alternative<Arc>(ma));
  for (double t = 0; t <= 1; t += 0.25) {
    const Vec2 p = m.apply(pointAt(a, range(a).t1 * t));
    EXPECT_LT(closest(ma, p).distance, 1e-9);
  }
  // A non-uniformly scaled arc becomes an elliptical arc over the same points.
  const Affine s = Affine::scale(3, 1).then(Affine::rotate(0.3));
  const Curve ea = transform(a, s);
  ASSERT_TRUE(std::holds_alternative<Ellipse>(ea));
  EXPECT_NO_THROW(validate(ea));
  for (double t = 0; t <= 1.0001; t += 0.125) {
    const Vec2 p = s.apply(pointAt(a, range(a).t1 * t));
    EXPECT_LT(closest(ea, p).distance, 1e-7) << t;
  }
  near(start(ea), s.apply(start(a)), 1e-9);
  near(end(ea), s.apply(end(a)), 1e-9);
  // The same, mirrored as well (orientation flips).
  const Affine sm = s.then(Affine::mirror({0, 0}, {0, 1}));
  const Curve em = transform(a, sm);
  for (double t = 0; t <= 1.0001; t += 0.125) {
    EXPECT_LT(closest(em, sm.apply(pointAt(a, range(a).t1 * t))).distance, 1e-7) << t;
  }
  // An ellipse through any affine map stays on the mapped points.
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(-2, 2);
  for (int k = 0; k < 50; ++k) {
    Ellipse e{{u(rng), u(rng)}, {u(rng) + 3, u(rng)}, 0.2 + 0.2 * std::abs(u(rng)), u(rng), u(rng) + 4};
    Affine t{u(rng), u(rng), u(rng), u(rng), u(rng), u(rng)};
    if (std::abs(t.det()) < 0.1) continue;
    const Curve te = transform(e, t);
    EXPECT_NO_THROW(validate(te));
    const Range rr = range(e);
    for (double f = 0; f <= 1.0001; f += 0.1) {
      EXPECT_LT(closest(te, t.apply(pointAt(e, rr.t0 + (rr.t1 - rr.t0) * f))).distance, 1e-6);
    }
    // A mirroring map reverses the direction, so the start becomes the end (curves run CCW).
    near(t.det() > 0 ? start(te) : end(te), t.apply(start(e)), 1e-8);
  }
  EXPECT_THROW(transform(Line{{0, 0}, {1, 0}}, Affine{1, 1, 1, 1, 0, 0}), aiocad::Error);
}

TEST(Geom2d, Polylines) {
  // A 10×10 square with a semicircular bulge on its right side.
  Polyline pl;
  pl.vertices = {{{0, 0}, 0}, {{10, 0}, 1}, {{10, 10}, 0}, {{0, 10}, 0}};
  pl.closed = true;
  const auto segs = segments(pl);
  ASSERT_EQ(segs.size(), 4u);
  ASSERT_TRUE(std::holds_alternative<Arc>(segs[1].curve));
  const Arc& arc = std::get<Arc>(segs[1].curve);
  near(arc.c, {10, 5});
  EXPECT_NEAR(arc.r, 5, kEps);
  EXPECT_FALSE(segs[1].reversed);
  near(midpoint(arc), {15, 5});  // bulges outward (CCW from (10,0) to (10,10))
  EXPECT_NEAR(bulgeOf(arc, false), 1, kEps);
  // Negative bulge: clockwise.
  pl.vertices[1].bulge = -0.5;
  const auto cw = segments(pl);
  EXPECT_TRUE(cw[1].reversed);
  EXPECT_NEAR(bulgeOf(std::get<Arc>(cw[1].curve), true), -0.5, kEps);
  EXPECT_LT(midpoint(cw[1].curve).x, 10);  // bows inward
  // Mirroring negates bulges; non-uniform scaling of arcs is refused.
  const Polyline mirrored = transform(pl, Affine::mirror({0, 0}, {0, 1}));
  EXPECT_NEAR(mirrored.vertices[1].bulge, 0.5, kEps);
  EXPECT_THROW(transform(pl, Affine::scale(2, 1)), aiocad::Error);
  pl.vertices[1].bulge = 0;
  EXPECT_NO_THROW(transform(pl, Affine::scale(2, 1)));
  // Repeated vertices are skipped.
  Polyline dup;
  dup.vertices = {{{0, 0}, 0}, {{0, 0}, 0}, {{1, 0}, 0}};
  EXPECT_EQ(segments(dup).size(), 1u);
}
