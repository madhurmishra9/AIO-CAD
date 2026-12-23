// SPDX-License-Identifier: GPL-3.0-or-later
// Residuals of the rules, written independently of PlaneGCS so that they check its results.
#include <algorithm>
#include <cmath>
#include <optional>

#include "error.h"
#include "solver/internal.h"

namespace aiocad::solver {

using geom2d::cross;
using geom2d::dist;
using geom2d::dot;
using geom2d::norm;
using geom2d::unit;

namespace {

constexpr double kBad = HUGE_VAL;  // the rule can't hold on this geometry (a zero-length line)

struct Ends {
  Vec2 a, b;
  Vec2 dir() const { return unit(b - a); }
};
Ends ends(const Sketch& s, int c) { return {s.points[s.curves[c].a].at, s.points[s.curves[c].b].at}; }
Vec2 at(const Sketch& s, int p) { return s.points[p].at; }

double lineDistance(Vec2 p, const Ends& l) {
  const Vec2 d = l.dir();
  if (d == Vec2{}) return kBad;
  return cross(d, p - l.a);
}

struct Conic {
  Vec2 c, major;  // half axis
  double a = 0, b = 0;
};
Conic conic(const Sketch& s, const SketchCurve& c) {
  const Vec2 centre = s.points[c.centre].at;
  const Vec2 f = s.points[c.focus].at - centre;
  const double a = std::hypot(norm(f), c.radius);
  return {centre, unit(f) * a, a, c.radius};
}

geom2d::Curve asCurve(const Sketch& s, const SketchCurve& c) {
  if (c.kind == CurveKind::Line) return geom2d::Line{at(s, c.a), at(s, c.b)};
  if (c.kind != CurveKind::Ellipse) return geom2d::Circle{at(s, c.centre), c.radius};
  const Conic k = conic(s, c);
  const Vec2 major = norm(k.major) > 0 ? k.major : Vec2{k.a, 0};
  return geom2d::Ellipse{k.c, major, std::min(1.0, k.b / k.a)};
}

// A point's distance to an ellipse, to first order (exact on the curve).
double ellipseDistance(Vec2 p, const Conic& k) {
  const Vec2 u = norm(k.major) > 0 ? unit(k.major) : Vec2{1, 0};
  const Vec2 q = p - k.c;
  const double x = dot(q, u) / k.a, y = cross(u, q) / k.b;
  const double g = std::hypot(x / k.a, y / k.b);
  const double h = std::hypot(x, y);
  return g > 0 ? (h - 1) * h / g : -k.b;
}

Vec2 ellipseNormal(Vec2 p, const Conic& k) {
  const Vec2 u = norm(k.major) > 0 ? unit(k.major) : Vec2{1, 0};
  const Vec2 q = p - k.c;
  const double x = dot(q, u) / (k.a * k.a), y = cross(u, q) / (k.b * k.b);
  return unit(u * x + geom2d::perp(u) * y);
}

double onCurve(const Sketch& s, Vec2 p, const SketchCurve& c) {
  switch (c.kind) {
    case CurveKind::Line: return std::abs(lineDistance(p, {at(s, c.a), at(s, c.b)}));
    case CurveKind::Circle:
    case CurveKind::Arc: return std::abs(dist(p, at(s, c.centre)) - c.radius);
    case CurveKind::Ellipse: return std::abs(ellipseDistance(p, conic(s, c)));
  }
  return kBad;
}

// Touching without crossing. The gap for lines and circles; for ellipses, from the nearest points.
double tangency(const Sketch& s, const SketchCurve& a, const SketchCurve& b) {
  if (a.kind != CurveKind::Line && b.kind == CurveKind::Line) return tangency(s, b, a);
  if (b.kind != CurveKind::Ellipse && a.kind == CurveKind::Line) {
    return std::abs(std::abs(lineDistance(at(s, b.centre), {at(s, a.a), at(s, a.b)})) - b.radius);
  }
  if (a.kind != CurveKind::Ellipse && b.kind != CurveKind::Ellipse) {
    const double d = dist(at(s, a.centre), at(s, b.centre));
    return std::min(std::abs(d - (a.radius + b.radius)), std::abs(d - std::abs(a.radius - b.radius)));
  }
  if (a.kind == CurveKind::Line) {
    // The support function of the ellipse along the line's normal.
    const Conic k = conic(s, b);
    const Ends l{at(s, a.a), at(s, a.b)};
    const Vec2 n = geom2d::perp(l.dir());
    if (n == Vec2{}) return kBad;
    const Vec2 u = norm(k.major) > 0 ? unit(k.major) : Vec2{1, 0};
    return std::abs(std::abs(lineDistance(k.c, l)) - std::hypot(k.a * dot(n, u), k.b * cross(n, u)));
  }
  // An ellipse and a circle or ellipse: where they come closest, their distance and their normals.
  // The touching point is found by alternating projections from several starts.
  const geom2d::Curve ca = asCurve(s, a), cb = asCurve(s, b);
  const Conic ka = conic(s, a.kind == CurveKind::Ellipse ? a : b);
  const geom2d::Curve& e = a.kind == CurveKind::Ellipse ? ca : cb;
  const geom2d::Curve& o = a.kind == CurveKind::Ellipse ? cb : ca;
  const SketchCurve& oc = a.kind == CurveKind::Ellipse ? b : a;
  double best = kBad;
  for (int i = 0; i < 24; ++i) {
    // Newton on f(t) = signed distance's derivative, by golden steps between samples.
    const double t0 = i * geom2d::kTwoPi / 24, h = geom2d::kTwoPi / 24;
    auto gap = [&](double t) { return std::abs(geom2d::closest(o, geom2d::pointAt(e, t)).distance); };
    double lo = t0 - h, hi = t0 + h;
    if (gap(t0) > gap(lo) || gap(t0) > gap(hi)) continue;
    for (int k = 0; k < 80; ++k) {
      const double m1 = lo + (hi - lo) * 0.382, m2 = lo + (hi - lo) * 0.618;
      if (gap(m1) < gap(m2)) hi = m2; else lo = m1;
    }
    const double t = (lo + hi) / 2;
    const Vec2 p = geom2d::pointAt(e, t);
    const Vec2 n1 = ellipseNormal(p, ka);
    const Vec2 n2 = oc.kind == CurveKind::Ellipse ? ellipseNormal(p, conic(s, oc)) : unit(p - at(s, oc.centre));
    // The normals' angle is what tells touching from crossing. It is only found to about the
    // square root of the gap's accuracy, so it is scaled down to match.
    best = std::min(best, gap(t) + std::max(0.0, std::abs(cross(n1, n2)) - 1e-5));
  }
  return best;
}

double wrapPi(double a) { return std::remainder(a, geom2d::kTwoPi); }

}  // namespace

double signedAngle(const Sketch& s, const SketchRule& r) {
  Vec2 d0 = ends(s, r.c[0]).dir(), d1 = ends(s, r.c[1]).dir();
  if (r.reversed[0]) d0 = -d0;
  if (r.reversed[1]) d1 = -d1;
  return std::atan2(cross(d0, d1), dot(d0, d1));
}

double residual(const Sketch& s, const SketchRule& r) {
  switch (r.rule) {
    case Rule::Coincident: return dist(at(s, r.p[0]), at(s, r.p[1]));
    case Rule::PointOnCurve: return onCurve(s, at(s, r.p[0]), s.curves[r.c[0]]);
    case Rule::Horizontal: return std::abs(at(s, r.p[0]).y - at(s, r.p[1]).y);
    case Rule::Vertical: return std::abs(at(s, r.p[0]).x - at(s, r.p[1]).x);
    case Rule::Parallel: {
      const Vec2 a = ends(s, r.c[0]).dir(), b = ends(s, r.c[1]).dir();
      return a == Vec2{} || b == Vec2{} ? kBad : std::abs(cross(a, b));
    }
    case Rule::Perpendicular: {
      const Vec2 a = ends(s, r.c[0]).dir(), b = ends(s, r.c[1]).dir();
      return a == Vec2{} || b == Vec2{} ? kBad : std::abs(dot(a, b));
    }
    case Rule::Tangent: return tangency(s, s.curves[r.c[0]], s.curves[r.c[1]]);
    case Rule::Equal: {
      const SketchCurve &a = s.curves[r.c[0]], &b = s.curves[r.c[1]];
      if (a.kind == CurveKind::Line) {
        const Ends x = ends(s, r.c[0]), y = ends(s, r.c[1]);
        return std::abs(dist(x.a, x.b) - dist(y.a, y.b));
      }
      if (a.kind == CurveKind::Ellipse) {
        const Conic x = conic(s, a), y = conic(s, b);
        return std::max(std::abs(x.a - y.a), std::abs(x.b - y.b));
      }
      return std::abs(a.radius - b.radius);
    }
    case Rule::SymmetricLine: {
      const Ends l = ends(s, r.c[0]);
      const Vec2 d = l.dir();
      if (d == Vec2{}) return kBad;
      const Vec2 p = at(s, r.p[0]) - l.a, q = at(s, r.p[1]) - l.a;
      return std::hypot(dot(d, p) - dot(d, q), cross(d, p) + cross(d, q));
    }
    case Rule::SymmetricPoint: return dist((at(s, r.p[0]) + at(s, r.p[1])) * 0.5, at(s, r.p[2]));
    case Rule::Midpoint: {
      const Ends l = ends(s, r.c[0]);
      return dist((l.a + l.b) * 0.5, at(s, r.p[0]));
    }
    case Rule::FixPoint:
    case Rule::FixRadius: return 0;
    case Rule::Distance: return std::abs(dist(at(s, r.p[0]), at(s, r.p[1])) - r.value);
    case Rule::DistanceX: return std::abs(std::abs(at(s, r.p[0]).x - at(s, r.p[1]).x) - r.value);
    case Rule::DistanceY: return std::abs(std::abs(at(s, r.p[0]).y - at(s, r.p[1]).y) - r.value);
    case Rule::DistanceLine: return std::abs(std::abs(lineDistance(at(s, r.p[0]), ends(s, r.c[0]))) - r.value);
    case Rule::Angle: return std::abs(wrapPi(std::abs(signedAngle(s, r)) - r.value));
    case Rule::Radius: return std::abs(s.curves[r.c[0]].radius - r.value);
  }
  return kBad;
}

double measured(const Sketch& s, const SketchRule& r) {
  switch (r.rule) {
    case Rule::Distance: return dist(at(s, r.p[0]), at(s, r.p[1]));
    case Rule::DistanceX: return std::abs(at(s, r.p[0]).x - at(s, r.p[1]).x);
    case Rule::DistanceY: return std::abs(at(s, r.p[0]).y - at(s, r.p[1]).y);
    case Rule::DistanceLine: return std::abs(lineDistance(at(s, r.p[0]), ends(s, r.c[0])));
    case Rule::Angle: return std::abs(signedAngle(s, r));
    case Rule::Radius: return s.curves[r.c[0]].radius;
    default: return r.value;
  }
}

bool isLengthRule(Rule r) {
  return r == Rule::Distance || r == Rule::DistanceX || r == Rule::DistanceY || r == Rule::DistanceLine ||
         r == Rule::Radius;
}

double sizeOf(const Sketch& s) {
  geom2d::Box2 box;
  for (const auto& p : s.points) box.add(p.at);
  double size = box.diagonal();
  for (const auto& c : s.curves) size = std::max(size, c.kind == CurveKind::Line ? 0 : c.radius);
  return size;
}

namespace {
bool within(const Sketch& s, const SketchRule& r, double size) {
  const bool angular = r.rule == Rule::Parallel || r.rule == Rule::Perpendicular || r.rule == Rule::Angle;
  if (!angular) return residual(s, r) <= kLengthTolerance + 1e-12 * size;
  // A direction is as exact as its line's ends are: short lines far from the others get more room.
  double shortest = HUGE_VAL;
  for (int c : r.c) shortest = std::min(shortest, dist(ends(s, c).a, ends(s, c).b));
  return shortest > 0 && residual(s, r) <= 1e-9 + (kLengthTolerance * 0.1 + 1e-12 * size) / shortest;
}
}  // namespace

bool holds(const Sketch& s, const SketchRule& r) { return within(s, r, sizeOf(s)); }

bool structureHolds(const Sketch& s, double size) {
  const double tol = kLengthTolerance + 1e-12 * size;
  for (const auto& c : s.curves) {
    if ((c.kind != CurveKind::Arc && c.kind != CurveKind::Ellipse) || c.a < 0) continue;
    if (onCurve(s, at(s, c.a), c) > tol || onCurve(s, at(s, c.b), c) > tol) return false;
  }
  return true;
}

std::vector<char> holding(const Sketch& s) {
  const double size = sizeOf(s);
  std::vector<char> out(s.rules.size());
  for (size_t i = 0; i < s.rules.size(); ++i) out[i] = within(s, s.rules[i], size);
  return out;
}

bool holds(const Sketch& s) {
  const double size = sizeOf(s);
  for (const auto& r : s.rules) {
    if (!within(s, r, size)) return false;
  }
  return structureHolds(s, size);
}

void validate(const Sketch& s) {
  const auto bad = [](const char* m) { throw Error(ErrorKind::InvalidArgument, m); };
  const int np = int(s.points.size()), nc = int(s.curves.size());
  const auto finite = [](double v) { return std::isfinite(v) && std::abs(v) <= 1e12; };
  for (const auto& p : s.points) {
    if (!finite(p.at.x) || !finite(p.at.y)) bad("a sketch point is out of range");
  }
  const auto pt = [&](int p) { return p >= 0 && p < np; };
  for (const auto& c : s.curves) {
    const bool line = c.kind == CurveKind::Line, arc = c.kind == CurveKind::Arc;
    const bool ellipse = c.kind == CurveKind::Ellipse;
    if ((line || arc || (ellipse && c.a >= 0)) && !(pt(c.a) && pt(c.b))) bad("a sketch curve has no ends");
    if (!line && !pt(c.centre)) bad("a sketch curve has no centre");
    if (!line && !(c.radius > 0 && finite(c.radius))) bad("a sketch radius is out of range");
    if (ellipse && !pt(c.focus)) bad("a sketch ellipse has no focus");
  }
  const auto kind = [&](int c) -> std::optional<CurveKind> {
    if (c < 0 || c >= nc) return std::nullopt;
    return s.curves[c].kind;
  };
  const auto isLine = [&](int c) { return kind(c) == CurveKind::Line; };
  const auto isRound = [&](int c) { return kind(c) == CurveKind::Circle || kind(c) == CurveKind::Arc; };
  for (const auto& r : s.rules) {
    int points = 0;
    bool ok = true;
    switch (r.rule) {
      case Rule::Coincident:
      case Rule::Horizontal:
      case Rule::Vertical:
      case Rule::Distance:
      case Rule::DistanceX:
      case Rule::DistanceY: points = 2; ok = r.p[0] != r.p[1]; break;
      case Rule::PointOnCurve: points = 1; ok = kind(r.c[0]).has_value(); break;
      case Rule::Parallel:
      case Rule::Perpendicular:
      case Rule::Angle: ok = isLine(r.c[0]) && isLine(r.c[1]) && r.c[0] != r.c[1]; break;
      case Rule::Tangent:
        ok = kind(r.c[0]) && kind(r.c[1]) && r.c[0] != r.c[1] && !(isLine(r.c[0]) && isLine(r.c[1]));
        break;
      case Rule::Equal:
        ok = r.c[0] != r.c[1] && ((isLine(r.c[0]) && isLine(r.c[1])) || (isRound(r.c[0]) && isRound(r.c[1])) ||
                                  (kind(r.c[0]) == CurveKind::Ellipse && kind(r.c[1]) == CurveKind::Ellipse));
        break;
      case Rule::SymmetricLine: points = 2; ok = isLine(r.c[0]) && r.p[0] != r.p[1]; break;
      case Rule::SymmetricPoint: points = 3; ok = r.p[0] != r.p[1] && r.p[0] != r.p[2] && r.p[1] != r.p[2]; break;
      case Rule::Midpoint: points = 1; ok = isLine(r.c[0]); break;
      case Rule::DistanceLine: points = 1; ok = isLine(r.c[0]); break;
      case Rule::FixPoint: points = 1; break;
      case Rule::FixRadius: ok = kind(r.c[0]).has_value() && !isLine(r.c[0]); break;
      case Rule::Radius: ok = isRound(r.c[0]) && r.value > 0; break;
    }
    for (int i = 0; i < points; ++i) ok = ok && pt(r.p[i]);
    if (!ok || !finite(r.value) || r.value < 0) bad("a constraint doesn't fit its geometry");
    if (r.rule == Rule::Angle && r.value > geom2d::kPi + 1e-12) bad("an angle is out of range");
  }
}

}  // namespace aiocad::solver
