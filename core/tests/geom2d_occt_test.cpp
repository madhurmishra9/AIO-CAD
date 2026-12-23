// SPDX-License-Identifier: GPL-3.0-or-later
// Property tests: the 2D kernel (ADR-017) agrees with OCCT's Geom2d on random curves.
#include <gtest/gtest.h>

#include <algorithm>
#include <random>

#include <Geom2dAPI_InterCurveCurve.hxx>
#include <Geom2dAPI_ProjectPointOnCurve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_Ellipse.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <TColStd_Array1OfInteger.hxx>
#include <TColStd_Array1OfReal.hxx>
#include <TColgp_Array1OfPnt2d.hxx>
#include <gp_Elips2d.hxx>

#include "geom2d/geom2d.h"

using namespace aiocad::geom2d;

namespace {

// A random clamped NURBS (degree 1 to 5) with some repeated interior knots.
Spline randomSpline(std::mt19937& rng, bool rational) {
  std::uniform_real_distribution<double> u(-50, 50), w(0.3, 3);
  std::uniform_int_distribution<int> deg(1, 5), extra(0, 6);
  Spline s;
  s.degree = deg(rng);
  const int n = s.degree + 1 + extra(rng);
  for (int i = 0; i < n; ++i) s.poles.push_back({u(rng), u(rng)});
  if (rational) {
    for (int i = 0; i < n; ++i) s.weights.push_back(w(rng));
  }
  for (int i = 0; i <= s.degree; ++i) s.knots.push_back(0);
  double k = 0;
  int mult = 0;
  for (int i = 0; i < n - s.degree - 1; ++i) {
    if (i == 0 || rng() % 4 || mult >= s.degree) {  // sometimes repeat a knot, at most `degree` times
      k += 1 + static_cast<double>(rng() % 3);
      mult = 0;
    }
    ++mult;
    s.knots.push_back(k);
  }
  const double last = k + 1 + static_cast<double>(rng() % 2);
  for (int i = 0; i <= s.degree; ++i) s.knots.push_back(last);
  return s;
}

Handle(Geom2d_BSplineCurve) toOcct(const Spline& s) {
  // OCCT wants distinct knots with multiplicities.
  std::vector<double> knots;
  std::vector<int> mults;
  for (double k : s.knots) {
    if (!knots.empty() && k == knots.back()) {
      ++mults.back();
    } else {
      knots.push_back(k);
      mults.push_back(1);
    }
  }
  TColgp_Array1OfPnt2d poles(1, static_cast<int>(s.poles.size()));
  for (size_t i = 0; i < s.poles.size(); ++i) poles(static_cast<int>(i) + 1) = gp_Pnt2d(s.poles[i].x, s.poles[i].y);
  TColStd_Array1OfReal k(1, static_cast<int>(knots.size()));
  TColStd_Array1OfInteger m(1, static_cast<int>(mults.size()));
  for (size_t i = 0; i < knots.size(); ++i) {
    k(static_cast<int>(i) + 1) = knots[i];
    m(static_cast<int>(i) + 1) = mults[i];
  }
  if (s.weights.empty()) return new Geom2d_BSplineCurve(poles, k, m, s.degree);
  TColStd_Array1OfReal w(1, static_cast<int>(s.weights.size()));
  for (size_t i = 0; i < s.weights.size(); ++i) w(static_cast<int>(i) + 1) = s.weights[i];
  return new Geom2d_BSplineCurve(poles, w, k, m, s.degree);
}

Handle(Geom2d_Curve) toOcct(const Ellipse& e) {
  const double R = norm(e.major);
  gp_Ax22d axes(gp_Pnt2d(e.c.x, e.c.y), gp_Dir2d(e.major.x, e.major.y), gp_Dir2d(-e.major.y, e.major.x));
  Handle(Geom2d_Ellipse) full = new Geom2d_Ellipse(gp_Elips2d(axes, R, R * e.ratio));
  const Range r = range(e);
  return new Geom2d_TrimmedCurve(full, r.t0, r.t1);
}

}  // namespace

TEST(Geom2dVsOcct, SplinePointsAgree) {
  std::mt19937 rng(42);
  for (int k = 0; k < 200; ++k) {
    const Spline s = randomSpline(rng, k % 2 == 1);
    ASSERT_NO_THROW(validate(s)) << k;
    const auto occt = toOcct(s);
    const Range r = range(s);
    for (int i = 0; i <= 40; ++i) {
      const double t = r.t0 + (r.t1 - r.t0) * i / 40.0;
      const gp_Pnt2d q = occt->Value(t);
      const Vec2 p = pointAt(s, t);
      EXPECT_NEAR(p.x, q.X(), 1e-9) << "spline " << k << " t=" << t;
      EXPECT_NEAR(p.y, q.Y(), 1e-9) << "spline " << k << " t=" << t;
    }
  }
}

TEST(Geom2dVsOcct, ClosestPointsAgree) {
  std::mt19937 rng(5);
  std::uniform_real_distribution<double> u(-80, 80);
  for (int k = 0; k < 60; ++k) {
    const Spline s = randomSpline(rng, k % 2 == 0);
    const auto occt = toOcct(s);
    for (int i = 0; i < 10; ++i) {
      const Vec2 p{u(rng), u(rng)};
      Geom2dAPI_ProjectPointOnCurve proj(gp_Pnt2d(p.x, p.y), occt);
      double best = std::min(dist(p, start(s)), dist(p, end(s)));
      if (proj.NbPoints() > 0) best = std::min(best, proj.LowerDistance());
      // Ours is never worse than OCCT's (both ends counted), and is a true distance to the curve.
      const Closest c = closest(s, p);
      EXPECT_LE(c.distance, best + 1e-7) << "spline " << k;
      EXPECT_NEAR(dist(pointAt(s, c.t), p), c.distance, 1e-9);
    }
  }
}

TEST(Geom2dVsOcct, IntersectionsAgree) {
  std::mt19937 rng(9);
  std::uniform_real_distribution<double> u(-40, 40), ang(0, 6.28);
  int compared = 0;
  for (int k = 0; k < 80; ++k) {
    const Spline s = randomSpline(rng, k % 3 == 0);
    const Ellipse e{{u(rng) * 0.3, u(rng) * 0.3}, polar(ang(rng), 20 + std::abs(u(rng)) * 0.5), 0.3 + std::abs(u(rng)) / 80, ang(rng),
                    ang(rng)};
    Geom2dAPI_InterCurveCurve occt(toOcct(s), toOcct(e), 1e-9);
    const auto ours = intersect(s, e);
    // Every OCCT point is found by us, and every one of ours lies on both curves.
    for (int i = 1; i <= occt.NbPoints(); ++i) {
      const gp_Pnt2d q = occt.Point(i);
      double nearest = 1e9;
      for (const auto& h : ours) nearest = std::min(nearest, dist(h.point, {q.X(), q.Y()}));
      EXPECT_LT(nearest, 1e-6) << "case " << k << " occt point " << i;
      ++compared;
    }
    for (const auto& h : ours) {
      EXPECT_LT(closest(s, h.point).distance, 1e-7)
          << "case " << k << " t1=" << h.t1 << " on-curve gap " << dist(pointAt(s, h.t1), h.point) << " degree "
          << s.degree << " range " << range(s).t0 << ".." << range(s).t1;
      EXPECT_LT(closest(e, h.point).distance, 1e-7);
    }
  }
  EXPECT_GT(compared, 40);
}
