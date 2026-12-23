// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom2d/geom2d.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <utility>

#include "error.h"

namespace aiocad::geom2d {

namespace {

constexpr int kMaxDegree = 10;
constexpr size_t kMaxPoles = 100000;

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

template <class... Ts>
struct Overloaded : Ts... {
  using Ts::operator()...;
};
template <class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

// ------------------------------------------------------------------ splines

size_t findSpan(const Spline& s, double t) {
  const size_t p = static_cast<size_t>(s.degree), n = s.poles.size();
  if (t >= s.knots[n]) {
    size_t k = n - 1;
    while (k > p && s.knots[k] >= s.knots[k + 1]) --k;  // last non-empty span
    return k;
  }
  if (t <= s.knots[p]) {
    size_t k = p;
    while (k < n - 1 && s.knots[k + 1] <= s.knots[p]) ++k;
    return k;
  }
  // knots[k] <= t < knots[k + 1], p <= k < n
  auto it = std::upper_bound(s.knots.begin() + static_cast<long>(p), s.knots.begin() + static_cast<long>(n), t);
  return static_cast<size_t>(it - s.knots.begin()) - 1;
}

Vec2 splinePoint(const Spline& s, double t) {
  const int p = s.degree;
  const size_t k = findSpan(s, t);
  struct H {
    double x, y, w;
  };
  std::array<H, kMaxDegree + 1> d{};
  for (int j = 0; j <= p; ++j) {
    const size_t i = k - static_cast<size_t>(p) + static_cast<size_t>(j);
    const double w = s.weights.empty() ? 1.0 : s.weights[i];
    d[static_cast<size_t>(j)] = {s.poles[i].x * w, s.poles[i].y * w, w};
  }
  for (int r = 1; r <= p; ++r) {
    for (int j = p; j >= r; --j) {
      const size_t lo = k - static_cast<size_t>(p) + static_cast<size_t>(j);
      const size_t hi = k + 1 + static_cast<size_t>(j) - static_cast<size_t>(r);
      const double den = s.knots[hi] - s.knots[lo];
      const double a = den > 0 ? (t - s.knots[lo]) / den : 0.0;
      auto& dj = d[static_cast<size_t>(j)];
      const auto& dm = d[static_cast<size_t>(j - 1)];
      dj = {(1 - a) * dm.x + a * dj.x, (1 - a) * dm.y + a * dj.y, (1 - a) * dm.w + a * dj.w};
    }
  }
  const auto& r = d[static_cast<size_t>(p)];
  return {r.x / r.w, r.y / r.w};
}

// ------------------------------------------------------------------ parameter sampling

struct Sample {
  double t;
  Vec2 p;
};

// Samples with chord error <= tol (approximately, for ellipses and splines).
std::vector<Sample> samples(const Curve& c, double tol, size_t maxPoints) {
  tol = std::max(tol, 1e-12);
  maxPoints = std::max<size_t>(maxPoints, 2);
  std::vector<Sample> out;
  const Range r = range(c);
  auto uniform = [&](double radius) {
    const double sw = r.t1 - r.t0;
    double step = tol < radius ? 2 * std::acos(1 - tol / radius) : sw;
    size_t n = static_cast<size_t>(std::ceil(sw / std::max(step, 1e-9)));
    n = std::clamp<size_t>(n, 1, maxPoints - 1);
    for (size_t i = 0; i <= n; ++i) {
      const double t = i == n ? r.t1 : r.t0 + sw * static_cast<double>(i) / static_cast<double>(n);
      out.push_back({t, pointAt(c, t)});
    }
  };
  std::visit(Overloaded{
                 [&](const Line& l) {
                   out.push_back({0, l.a});
                   out.push_back({1, l.b});
                 },
                 [&](const Circle& ci) { uniform(ci.r); },
                 [&](const Arc& a) { uniform(a.r); },
                 [&](const Ellipse& e) { uniform(norm(e.major)); },
                 [&](const Spline& s) {
                   // Each knot span: 4 fixed pieces, then halved until flat enough.
                   const size_t p = static_cast<size_t>(s.degree), n = s.poles.size();
                   const size_t budget = maxPoints;
                   out.push_back({s.knots[p], splinePoint(s, s.knots[p])});
                   auto refine = [&](auto&& self, Sample a, Sample b, int depth) -> void {
                     if (out.size() >= budget) return;
                     const double tm = 0.5 * (a.t + b.t);
                     const Vec2 pm = splinePoint(s, tm);
                     const Vec2 chord = b.p - a.p;
                     const double len = norm(chord);
                     const double dev = len > 0 ? std::abs(cross(chord, pm - a.p)) / len : dist(pm, a.p);
                     if (depth < 16 && dev > tol) {
                       self(self, a, {tm, pm}, depth + 1);
                       self(self, {tm, pm}, b, depth + 1);
                     } else {
                       out.push_back(b);
                     }
                   };
                   for (size_t k = p; k < n; ++k) {
                     const double k0 = s.knots[k], k1 = s.knots[k + 1];
                     if (!(k1 > k0)) continue;
                     Sample prev = out.back();
                     for (int i = 1; i <= 4; ++i) {
                       const double t = i == 4 ? k1 : k0 + (k1 - k0) * i / 4.0;
                       Sample next{t, splinePoint(s, t)};
                       refine(refine, prev, next, 0);
                       prev = next;
                     }
                   }
                   if (out.back().t != s.knots[n]) out.push_back({s.knots[n], splinePoint(s, s.knots[n])});
                 },
             },
             c);
  return out;
}

double characteristicSize(const Curve& c) {
  const Box2 b = bounds(c);
  return std::max(b.diagonal(), 1e-9);
}

// Minimises |C(t) - p| on [a, b] (golden section).
Closest minimise(const Curve& c, Vec2 p, double a, double b) {
  const double a0 = a, b0 = b;
  constexpr double g = 0.6180339887498949;
  double x1 = b - g * (b - a), x2 = a + g * (b - a);
  double f1 = dist(pointAt(c, x1), p), f2 = dist(pointAt(c, x2), p);
  for (int i = 0; i < 80 && b - a > 1e-15 * (1 + std::abs(a)); ++i) {
    if (f1 < f2) {
      b = x2;
      x2 = x1;
      f2 = f1;
      x1 = b - g * (b - a);
      f1 = dist(pointAt(c, x1), p);
    } else {
      a = x1;
      x1 = x2;
      f1 = f2;
      x2 = a + g * (b - a);
      f2 = dist(pointAt(c, x2), p);
    }
  }
  // The distance is flat at its minimum, so the search above only pins t to about sqrt(epsilon).
  // A few Newton steps on the stationarity condition g(t) = C'(t)·(C(t) - p) = 0 (g' by central
  // differences) make the foot of the perpendicular exact; a step that leaves [lo, hi] or moves
  // away is rejected.
  const double lo = a0, hi = b0;
  double t = 0.5 * (a + b);
  Vec2 q = pointAt(c, t);
  double d = dist(q, p);
  auto slope = [&](double u) { return dot(derivativeAt(c, u), pointAt(c, u) - p); };
  const double h = 1e-7 * std::max(1.0, hi - lo);
  for (int i = 0; i < 4; ++i) {
    const double dg = (slope(t + h) - slope(t - h)) / (2 * h);
    if (!(std::abs(dg) > 0)) break;
    const double tn = t - slope(t) / dg;
    if (!(tn >= lo && tn <= hi)) break;
    const Vec2 qn = pointAt(c, tn);
    const double dn = dist(qn, p);
    if (dn > d + 1e-12 * (1 + d)) break;  // equal to rounding at the minimum
    t = tn;
    q = qn;
    d = dn;
  }
  return {t, q, d};
}

// Roots of f on the curve's range, found from sign changes between samples, refined by bisection.
template <class F>
std::vector<double> roots(const Curve& c, F f) {
  std::vector<double> out;
  const auto s = samples(c, characteristicSize(c) * 1e-3, 4000);
  std::vector<double> ts;
  for (const auto& x : s) ts.push_back(x.t);
  // Ellipse and circle samples can be coarse; split every interval in four.
  std::vector<double> fine;
  for (size_t i = 0; i + 1 < ts.size(); ++i) {
    for (int k = 0; k < 4; ++k) fine.push_back(ts[i] + (ts[i + 1] - ts[i]) * k / 4.0);
  }
  fine.push_back(ts.back());
  double prevT = fine[0], prevF = f(prevT);
  if (prevF == 0) out.push_back(prevT);
  for (size_t i = 1; i < fine.size(); ++i) {
    const double t = fine[i], ft = f(t);
    if (ft == 0) {
      out.push_back(t);
    } else if ((prevF < 0) != (ft < 0) && prevF != 0) {
      double a = prevT, b = t, fa = prevF;
      for (int k = 0; k < 100 && b - a > 1e-15 * (1 + std::abs(a)); ++k) {
        const double m = 0.5 * (a + b), fm = f(m);
        if ((fm < 0) == (fa < 0)) {
          a = m;
          fa = fm;
        } else {
          b = m;
        }
      }
      out.push_back(0.5 * (a + b));
    }
    prevT = t;
    prevF = ft;
  }
  return out;
}

// ------------------------------------------------------------------ analytic intersections

struct CircleLike {
  Vec2 c;
  double r;
  bool arc;
  double start, sw;
};

std::optional<CircleLike> circleLike(const Curve& c) {
  if (auto ci = std::get_if<Circle>(&c)) return CircleLike{ci->c, ci->r, false, 0, kTwoPi};
  if (auto a = std::get_if<Arc>(&c)) return CircleLike{a->c, a->r, true, a->start, sweep(a->start, a->end)};
  return std::nullopt;
}

// Parameter of a point at `angle` on a circle-like curve, if within its range.
std::optional<double> paramOn(const CircleLike& k, double angle, double tol) {
  const double eps = tol / std::max(k.r, 1e-300);
  if (!k.arc) return normAngle(angle);
  double t = normAngle(angle - k.start);
  if (t > k.sw + eps) {
    if (t > kTwoPi - eps) return 0.0;
    return std::nullopt;
  }
  return std::min(t, k.sw);
}

std::optional<double> paramOnLine(const Line& l, Vec2 p, double tol) {
  const Vec2 d = l.b - l.a;
  const double len2 = dot(d, d);
  const double t = dot(p - l.a, d) / len2;
  const double eps = tol / std::sqrt(len2);
  if (t < -eps || t > 1 + eps) return std::nullopt;
  return std::clamp(t, 0.0, 1.0);
}

void lineLine(const Line& a, const Line& b, double tol, std::vector<Hit>& out) {
  const Vec2 r = a.b - a.a, s = b.b - b.a;
  const double den = cross(r, s);
  const double scale = norm(r) * norm(s);
  if (std::abs(den) <= 1e-14 * scale) return;  // parallel (overlaps aren't points)
  const double t = cross(b.a - a.a, s) / den;
  const double u = cross(b.a - a.a, r) / den;
  const double ea = tol / norm(r), eb = tol / norm(s);
  if (t < -ea || t > 1 + ea || u < -eb || u > 1 + eb) return;
  out.push_back({a.a + r * std::clamp(t, 0.0, 1.0), std::clamp(t, 0.0, 1.0), std::clamp(u, 0.0, 1.0)});
}

// Points of the infinite line through `l` on the circle (0, 1 or 2).
std::vector<Vec2> lineCirclePoints(const Line& l, Vec2 c, double r, double tol) {
  const Vec2 d = unit(l.b - l.a);
  const Vec2 foot = l.a + d * dot(c - l.a, d);
  const double h = dist(foot, c);
  if (h > r + tol) return {};
  if (h >= r - tol * 1e-3) return {foot};  // tangent
  const double half = std::sqrt(r * r - h * h);
  return {foot - d * half, foot + d * half};
}

void lineCircle(const Line& l, const CircleLike& k, bool swapped, double tol, std::vector<Hit>& out) {
  for (Vec2 p : lineCirclePoints(l, k.c, k.r, tol)) {
    auto tl = paramOnLine(l, p, tol);
    auto tc = paramOn(k, angleOf(p - k.c), tol);
    if (!tl || !tc) continue;
    out.push_back(swapped ? Hit{p, *tc, *tl} : Hit{p, *tl, *tc});
  }
}

void circleCircle(const CircleLike& a, const CircleLike& b, double tol, std::vector<Hit>& out) {
  const double d = dist(a.c, b.c);
  if (d < 1e-12 * std::max(a.r, b.r)) return;  // concentric
  if (d > a.r + b.r + tol || d < std::abs(a.r - b.r) - tol) return;
  const double x = (d * d + a.r * a.r - b.r * b.r) / (2 * d);
  const double h2 = a.r * a.r - x * x;
  const Vec2 u = (b.c - a.c) / d;
  const Vec2 base = a.c + u * x;
  std::vector<Vec2> pts;
  if (h2 <= (tol * 1e-3) * (tol * 1e-3) * 4) {
    pts.push_back(base);
  } else {
    const double h = std::sqrt(h2);
    pts.push_back(base + perp(u) * h);
    pts.push_back(base - perp(u) * h);
  }
  for (Vec2 p : pts) {
    auto ta = paramOn(a, angleOf(p - a.c), tol);
    auto tb = paramOn(b, angleOf(p - b.c), tol);
    if (ta && tb) out.push_back({p, *ta, *tb});
  }
}

// ------------------------------------------------------------------ numeric intersections

bool segmentHit(Vec2 p0, Vec2 p1, Vec2 q0, Vec2 q1, double& s, double& u) {
  const Vec2 r = p1 - p0, d = q1 - q0;
  const double den = cross(r, d);
  if (den == 0) return false;
  s = cross(q0 - p0, d) / den;
  u = cross(q0 - p0, r) / den;
  constexpr double e = 1e-9;
  return s >= -e && s <= 1 + e && u >= -e && u <= 1 + e;
}

void numericIntersect(const Curve& a, const Curve& b, double tol, std::vector<Hit>& out) {
  if (!bounds(a).inflated(tol).overlaps(bounds(b).inflated(tol))) return;
  const double size = std::max(characteristicSize(a), characteristicSize(b));
  const auto sa = samples(a, size * 1e-4, 20000), sb = samples(b, size * 1e-4, 20000);
  const Range ra = range(a), rb = range(b);
  // Chunks of 16 segments with boxes, to skip most pairs.
  struct Chunk {
    size_t first, last;
    Box2 box;
  };
  auto chunks = [](const std::vector<Sample>& s) {
    std::vector<Chunk> cs;
    for (size_t i = 0; i + 1 < s.size(); i += 16) {
      Chunk c{i, std::min(i + 16, s.size() - 1), {}};
      for (size_t k = c.first; k <= c.last; ++k) c.box.add(s[k].p);
      cs.push_back(c);
    }
    return cs;
  };
  const auto ca = chunks(sa), cb = chunks(sb);
  const double slack = size * 1e-4;
  for (const auto& x : ca) {
    for (const auto& y : cb) {
      if (!x.box.inflated(slack).overlaps(y.box.inflated(slack))) continue;
      for (size_t i = x.first; i < x.last; ++i) {
        for (size_t j = y.first; j < y.last; ++j) {
          double s = 0, u = 0;
          if (!segmentHit(sa[i].p, sa[i + 1].p, sb[j].p, sb[j + 1].p, s, u)) continue;
          double t1 = sa[i].t + (sa[i + 1].t - sa[i].t) * s;
          double t2 = sb[j].t + (sb[j + 1].t - sb[j].t) * u;
          // Newton on A(t1) - B(t2) = 0.
          for (int it = 0; it < 30; ++it) {
            const Vec2 f = pointAt(a, t1) - pointAt(b, t2);
            if (norm(f) < tol * 1e-3) break;
            const Vec2 da = derivativeAt(a, t1), db = derivativeAt(b, t2);
            const double det = cross(da, -db);
            if (std::abs(det) < 1e-300) break;
            // [da -db] [dt1 dt2]^T = -f
            const double dt1 = cross(-f, -db) / det;
            const double dt2 = cross(da, -f) / det;
            t1 = std::clamp(t1 + dt1, ra.t0, ra.t1);
            t2 = std::clamp(t2 + dt2, rb.t0, rb.t1);
          }
          const Vec2 pa = pointAt(a, t1), pb = pointAt(b, t2);
          if (dist(pa, pb) > std::max(tol, size * 1e-9)) continue;
          const Vec2 p = (pa + pb) * 0.5;
          bool dup = false;
          for (const auto& h : out) dup = dup || dist(h.point, p) <= std::max(tol, size * 1e-9) * 10;
          if (!dup) out.push_back({p, t1, t2});
        }
      }
    }
  }
}

// Conjugate diameters (c + U cos t + V sin t over t in [a0, a0 + sw]) to a DXF ellipse.
Ellipse ellipseFrom(Vec2 c, Vec2 U, Vec2 V, double a0, double sw, bool full) {
  double phi = 0.5 * std::atan2(2 * dot(U, V), dot(U, U) - dot(V, V));
  Vec2 A = U * std::cos(phi) + V * std::sin(phi);
  Vec2 B = -U * std::sin(phi) + V * std::cos(phi);
  if (norm(B) > norm(A)) {  // P = B cos s' - A sin s', s' = s - π/2
    const Vec2 a = A;
    A = B;
    B = -a;
    phi += kPi / 2;
  }
  double s0 = a0 - phi;  // P(s) = c + A cos s + B sin s
  if (cross(A, B) < 0) {  // clockwise: s -> -s, B -> -B; the range [s0, s0 + sw] becomes [-s0 - sw, -s0]
    B = -B;
    s0 = -s0 - sw;
  }
  Ellipse e;
  e.c = c;
  e.major = A;
  e.ratio = std::clamp(norm(B) / norm(A), 1e-12, 1.0);
  if (full) {
    e.t0 = 0;
    e.t1 = kTwoPi;
  } else {
    e.t0 = normAngle(s0);
    e.t1 = normAngle(s0 + sw);
  }
  return e;
}

}  // namespace

// ------------------------------------------------------------------ basics

double normAngle(double a) {
  if (!std::isfinite(a)) return 0;
  double r = std::fmod(a, kTwoPi);
  if (r < 0) r += kTwoPi;
  if (r >= kTwoPi) r = 0;
  return r;
}

double sweep(double a0, double a1) {
  double s = normAngle(a1 - a0);
  if (s <= 1e-14) s = kTwoPi;
  return s;
}

void Box2::add(Vec2 p) {
  min = {std::min(min.x, p.x), std::min(min.y, p.y)};
  max = {std::max(max.x, p.x), std::max(max.y, p.y)};
}

void Box2::add(const Box2& b) {
  if (b.empty()) return;
  add(b.min);
  add(b.max);
}

bool Box2::overlaps(const Box2& b) const {
  return !empty() && !b.empty() && min.x <= b.max.x && b.min.x <= max.x && min.y <= b.max.y && b.min.y <= max.y;
}

bool Box2::contains(Vec2 p) const { return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y; }

// ------------------------------------------------------------------ curves

void validate(const Curve& c) {
  std::visit(Overloaded{
                 [](const Line& l) {
                   if (!finite(l.a) || !finite(l.b)) bad("line: coordinates must be finite");
                   if (l.a == l.b) bad("line: start and end are the same point");
                 },
                 [](const Circle& ci) {
                   if (!finite(ci.c) || !std::isfinite(ci.r) || !(ci.r > 0)) bad("circle: radius must be > 0");
                 },
                 [](const Arc& a) {
                   if (!finite(a.c) || !std::isfinite(a.r) || !(a.r > 0)) bad("arc: radius must be > 0");
                   if (!std::isfinite(a.start) || !std::isfinite(a.end)) bad("arc: angles must be finite");
                   if (normAngle(a.end - a.start) <= 1e-14) bad("arc: start and end angles are equal");
                 },
                 [](const Ellipse& e) {
                   if (!finite(e.c) || !finite(e.major) || norm(e.major) <= 0) bad("ellipse: major axis must be > 0");
                   if (!std::isfinite(e.ratio) || !(e.ratio > 0) || e.ratio > 1 + 1e-12) {
                     bad("ellipse: axis ratio must be in (0, 1]");
                   }
                   if (!std::isfinite(e.t0) || !std::isfinite(e.t1)) bad("ellipse: parameters must be finite");
                 },
                 [](const Spline& s) {
                   if (s.degree < 1 || s.degree > kMaxDegree) bad("spline: degree must be 1 to 10");
                   const size_t n = s.poles.size(), p = static_cast<size_t>(s.degree);
                   if (n < p + 1 || n > kMaxPoles) bad("spline: needs degree + 1 control points (at most 100000)");
                   if (s.knots.size() != n + p + 1) bad("spline: needs control points + degree + 1 knots");
                   for (size_t i = 0; i < s.knots.size(); ++i) {
                     if (!std::isfinite(s.knots[i])) bad("spline: knots must be finite");
                     if (i > 0 && s.knots[i] < s.knots[i - 1]) bad("spline: knots must not decrease");
                   }
                   if (!(s.knots[n] > s.knots[p])) bad("spline: empty parameter range");
                   for (Vec2 q : s.poles) {
                     if (!finite(q)) bad("spline: control points must be finite");
                   }
                   if (!s.weights.empty()) {
                     if (s.weights.size() != n) bad("spline: one weight per control point");
                     for (double w : s.weights) {
                       if (!std::isfinite(w) || !(w > 0)) bad("spline: weights must be > 0");
                     }
                   }
                 },
             },
             c);
}

Range range(const Curve& c) {
  return std::visit(Overloaded{
                        [](const Line&) { return Range{0, 1}; },
                        [](const Circle&) { return Range{0, kTwoPi}; },
                        [](const Arc& a) { return Range{0, sweep(a.start, a.end)}; },
                        [](const Ellipse& e) { return Range{e.t0, e.t0 + sweep(e.t0, e.t1)}; },
                        [](const Spline& s) {
                          return Range{s.knots[static_cast<size_t>(s.degree)], s.knots[s.poles.size()]};
                        },
                    },
                    c);
}

bool closed(const Curve& c) {
  return std::visit(Overloaded{
                        [](const Line&) { return false; },
                        [](const Circle&) { return true; },
                        [](const Arc&) { return false; },
                        [](const Ellipse& e) { return sweep(e.t0, e.t1) >= kTwoPi; },
                        [&](const Spline&) {
                          const Range r = range(c);
                          return dist(pointAt(c, r.t0), pointAt(c, r.t1)) <= 1e-9 * characteristicSize(c);
                        },
                    },
                    c);
}

Vec2 pointAt(const Curve& c, double t) {
  return std::visit(Overloaded{
                        [t](const Line& l) { return l.a + (l.b - l.a) * t; },
                        [t](const Circle& ci) { return ci.c + polar(t, ci.r); },
                        [t](const Arc& a) { return a.c + polar(a.start + t, a.r); },
                        [t](const Ellipse& e) { return e.c + e.major * std::cos(t) + e.minor() * std::sin(t); },
                        [t](const Spline& s) { return splinePoint(s, t); },
                    },
                    c);
}

Vec2 derivativeAt(const Curve& c, double t) {
  return std::visit(Overloaded{
                        [](const Line& l) { return l.b - l.a; },
                        [t](const Circle& ci) { return polar(t + kPi / 2, ci.r); },
                        [t](const Arc& a) { return polar(a.start + t + kPi / 2, a.r); },
                        [t](const Ellipse& e) { return -e.major * std::sin(t) + e.minor() * std::cos(t); },
                        [&](const Spline&) {
                          const Range r = range(c);
                          const double h = (r.t1 - r.t0) * 1e-7;
                          const double a = std::max(r.t0, t - h), b = std::min(r.t1, t + h);
                          return (pointAt(c, b) - pointAt(c, a)) / (b - a);
                        },
                    },
                    c);
}

Vec2 midpoint(const Curve& c) {
  const Range r = range(c);
  return pointAt(c, 0.5 * (r.t0 + r.t1));
}

Box2 bounds(const Curve& c) {
  Box2 b;
  std::visit(Overloaded{
                 [&](const Line& l) {
                   b.add(l.a);
                   b.add(l.b);
                 },
                 [&](const Circle& ci) {
                   b.add(ci.c - Vec2{ci.r, ci.r});
                   b.add(ci.c + Vec2{ci.r, ci.r});
                 },
                 [&](const Arc& a) {
                   const double sw = sweep(a.start, a.end);
                   b.add(a.c + polar(a.start, a.r));
                   b.add(a.c + polar(a.end, a.r));
                   for (int k = 0; k < 4; ++k) {
                     if (normAngle(k * kPi / 2 - a.start) <= sw) b.add(a.c + polar(k * kPi / 2, a.r));
                   }
                 },
                 [&](const Ellipse& e) {
                   const Range r = range(c);
                   const bool full = r.t1 - r.t0 >= kTwoPi;
                   b.add(pointAt(c, r.t0));
                   b.add(pointAt(c, r.t1));
                   const Vec2 m = e.minor();
                   for (double base : {std::atan2(m.x, e.major.x), std::atan2(m.y, e.major.y)}) {
                     for (double t : {base, base + kPi}) {
                       if (full || normAngle(t - r.t0) <= r.t1 - r.t0) b.add(pointAt(c, t));
                     }
                   }
                 },
                 [&](const Spline& s) {
                   for (Vec2 p : s.poles) b.add(p);
                 },
             },
             c);
  return b;
}

double length(const Curve& c) {
  if (auto l = std::get_if<Line>(&c)) return dist(l->a, l->b);
  if (auto ci = std::get_if<Circle>(&c)) return kTwoPi * ci->r;
  if (auto a = std::get_if<Arc>(&c)) return a->r * sweep(a->start, a->end);
  // Gauss-Legendre (5 points) over pieces between samples.
  static constexpr std::array<double, 5> x{0, -0.5384693101056831, 0.5384693101056831, -0.9061798459386640,
                                           0.9061798459386640};
  static constexpr std::array<double, 5> w{0.5688888888888889, 0.4786286704993665, 0.4786286704993665,
                                           0.2369268850561891, 0.2369268850561891};
  const auto s = samples(c, characteristicSize(c) * 1e-3, 20000);
  double total = 0;
  for (size_t i = 0; i + 1 < s.size(); ++i) {
    const double h = 0.5 * (s[i + 1].t - s[i].t), m = 0.5 * (s[i + 1].t + s[i].t);
    for (size_t k = 0; k < 5; ++k) total += w[k] * h * norm(derivativeAt(c, m + h * x[k]));
  }
  return total;
}

std::vector<Vec2> tessellate(const Curve& c, double tolerance, size_t maxPoints) {
  std::vector<Vec2> out;
  for (const auto& s : samples(c, tolerance, maxPoints)) out.push_back(s.p);
  return out;
}

Closest closest(const Curve& c, Vec2 p) {
  if (auto l = std::get_if<Line>(&c)) {
    const Vec2 d = l->b - l->a;
    const double t = std::clamp(dot(p - l->a, d) / dot(d, d), 0.0, 1.0);
    const Vec2 q = l->a + d * t;
    return {t, q, dist(q, p)};
  }
  if (auto k = circleLike(c)) {
    if (p == k->c) {
      const Vec2 q = pointAt(c, 0);
      return {0, q, k->r};
    }
    const double ang = angleOf(p - k->c);
    if (auto t = paramOn(*k, ang, 0)) {
      const Vec2 q = k->c + polar(ang, k->r);
      return {*t, q, dist(q, p)};
    }
    const Vec2 s = pointAt(c, 0), e = pointAt(c, k->sw);
    return dist(s, p) <= dist(e, p) ? Closest{0, s, dist(s, p)} : Closest{k->sw, e, dist(e, p)};
  }
  // Ellipses and splines: rank the sample intervals by the distance to their chord (the curve is
  // within `tol` of it), then refine the promising ones with a golden-section search.
  const double tol = characteristicSize(c) * 1e-3;
  const auto s = samples(c, tol, 4000);
  auto chordDistance = [&](size_t i) {
    const Vec2 a = s[i].p, d = s[i + 1].p - a;
    const double len2 = dot(d, d);
    const double u = len2 > 0 ? std::clamp(dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
    return dist(a + d * u, p);
  };
  std::vector<std::pair<double, size_t>> order;
  for (size_t i = 0; i + 1 < s.size(); ++i) order.push_back({chordDistance(i), i});
  std::sort(order.begin(), order.end());
  Closest r{s[0].t, s[0].p, dist(s[0].p, p)};
  if (dist(s.back().p, p) < r.distance) r = {s.back().t, s.back().p, dist(s.back().p, p)};
  for (size_t k = 0; k < order.size() && k < 32; ++k) {
    if (order[k].first > order[0].first + 2 * tol) break;
    const size_t i = order[k].second;
    const Closest m = minimise(c, p, s[i].t, s[i + 1].t);
    if (m.distance < r.distance) r = m;
  }
  return r;
}

std::vector<Hit> intersect(const Curve& a, const Curve& b, double tol) {
  tol = std::max(tol, 1e-12);
  std::vector<Hit> out;
  const auto* la = std::get_if<Line>(&a);
  const auto* lb = std::get_if<Line>(&b);
  const auto ka = circleLike(a), kb = circleLike(b);
  if (la && lb) {
    lineLine(*la, *lb, tol, out);
  } else if (la && kb) {
    lineCircle(*la, *kb, false, tol, out);
  } else if (ka && lb) {
    lineCircle(*lb, *ka, true, tol, out);
  } else if (ka && kb) {
    circleCircle(*ka, *kb, tol, out);
  } else {
    numericIntersect(a, b, tol, out);
  }
  return out;
}

std::vector<Vec2> tangentPoints(const Curve& c, Vec2 from) {
  std::vector<Vec2> out;
  if (auto k = circleLike(c)) {
    const double d = dist(from, k->c);
    if (d <= k->r) return out;
    const double base = angleOf(from - k->c), off = std::acos(k->r / d);
    for (double ang : {base + off, base - off}) {
      if (paramOn(*k, ang, 1e-9)) out.push_back(k->c + polar(ang, k->r));
    }
    return out;
  }
  if (auto e = std::get_if<Ellipse>(&c)) {
    // Tangency is affine-invariant: solve on the unit circle in the ellipse's own frame.
    const Vec2 M = e->major, m = e->minor();
    const double det = cross(M, m);
    const Vec2 q = from - e->c;
    const Vec2 local{cross(q, m) / det, cross(M, q) / det};  // q = M·x + m·y
    const double d = norm(local);
    if (d <= 1) return out;
    const double base = angleOf(local), off = std::acos(1 / d);
    const Range r = range(c);
    const bool full = r.t1 - r.t0 >= kTwoPi;
    for (double t : {base + off, base - off}) {
      if (full || normAngle(t - r.t0) <= r.t1 - r.t0 + 1e-12) out.push_back(pointAt(c, t));
    }
    return out;
  }
  return out;
}

std::vector<Vec2> perpendicularPoints(const Curve& c, Vec2 from) {
  std::vector<Vec2> out;
  if (auto l = std::get_if<Line>(&c)) {
    if (auto t = paramOnLine(*l, l->a + unit(l->b - l->a) * dot(from - l->a, unit(l->b - l->a)), 1e-9)) {
      out.push_back(pointAt(c, *t));
    }
    return out;
  }
  if (auto k = circleLike(c)) {
    if (from == k->c) return out;
    const double ang = angleOf(from - k->c);
    for (double a : {ang, ang + kPi}) {
      if (paramOn(*k, a, 1e-9)) out.push_back(k->c + polar(a, k->r));
    }
    return out;
  }
  for (double t : roots(c, [&](double t) { return dot(pointAt(c, t) - from, derivativeAt(c, t)); })) {
    out.push_back(pointAt(c, t));
  }
  return out;
}

// ------------------------------------------------------------------ transforms

Affine Affine::rotate(double angle, Vec2 about) {
  const double co = std::cos(angle), si = std::sin(angle);
  Affine m{co, -si, si, co, 0, 0};
  const Vec2 moved = m.apply(about);
  m.tx = about.x - moved.x;
  m.ty = about.y - moved.y;
  return m;
}

Affine Affine::scale(double sx, double sy, Vec2 about) {
  return {sx, 0, 0, sy, about.x - sx * about.x, about.y - sy * about.y};
}

Affine Affine::mirror(Vec2 p, Vec2 q) {
  const Vec2 u = unit(q - p);
  // Reflection matrix about a line through the origin with direction u: [[ux²-uy², 2uxuy], [2uxuy, uy²-ux²]].
  Affine m{u.x * u.x - u.y * u.y, 2 * u.x * u.y, 2 * u.x * u.y, u.y * u.y - u.x * u.x, 0, 0};
  const Vec2 moved = m.apply(p);
  m.tx = p.x - moved.x;
  m.ty = p.y - moved.y;
  return m;
}

Affine Affine::then(const Affine& n) const {
  return {n.a * a + n.b * c, n.a * b + n.b * d, n.c * a + n.d * c, n.c * b + n.d * d,
          n.a * tx + n.b * ty + n.tx, n.c * tx + n.d * ty + n.ty};
}

bool Affine::similarity(double tol) const {
  const double s = std::max({std::abs(a), std::abs(b), std::abs(c), std::abs(d), 1e-300});
  const bool direct = std::abs(a - d) <= tol * s && std::abs(b + c) <= tol * s;
  const bool mirrored = std::abs(a + d) <= tol * s && std::abs(b - c) <= tol * s;
  return (direct || mirrored) && std::abs(det()) > 0;
}

Curve transform(const Curve& c, const Affine& m) {
  if (!(std::abs(m.det()) > 0)) bad("transform: the matrix is singular");
  return std::visit(Overloaded{
                        [&](const Line& l) -> Curve { return Line{m.apply(l.a), m.apply(l.b)}; },
                        [&](const Circle& ci) -> Curve {
                          if (m.similarity()) return Circle{m.apply(ci.c), ci.r * m.scaleFactor()};
                          return ellipseFrom(m.apply(ci.c), m.applyVector({ci.r, 0}), m.applyVector({0, ci.r}), 0,
                                             kTwoPi, true);
                        },
                        [&](const Arc& a) -> Curve {
                          const Vec2 c2 = m.apply(a.c);
                          if (m.similarity()) {
                            double s = angleOf(m.apply(a.c + polar(a.start, a.r)) - c2);
                            double e = angleOf(m.apply(a.c + polar(a.end, a.r)) - c2);
                            if (m.det() < 0) std::swap(s, e);
                            return Arc{c2, a.r * m.scaleFactor(), normAngle(s), normAngle(e)};
                          }
                          return ellipseFrom(c2, m.applyVector({a.r, 0}), m.applyVector({0, a.r}), a.start,
                                             sweep(a.start, a.end), false);
                        },
                        [&](const Ellipse& e) -> Curve {
                          const Range r = range(c);
                          return ellipseFrom(m.apply(e.c), m.applyVector(e.major), m.applyVector(e.minor()), r.t0,
                                             r.t1 - r.t0, r.t1 - r.t0 >= kTwoPi);
                        },
                        [&](const Spline& s) -> Curve {
                          Spline o = s;
                          for (auto& p : o.poles) p = m.apply(p);
                          return o;
                        },
                    },
                    c);
}

// ------------------------------------------------------------------ polylines

std::vector<Segment> segments(const Polyline& pl) {
  std::vector<Segment> out;
  const size_t n = pl.vertices.size();
  if (n < 2) return out;
  const size_t count = pl.closed ? n : n - 1;
  for (size_t i = 0; i < count; ++i) {
    const Vertex& v = pl.vertices[i];
    const Vec2 p0 = v.p, p1 = pl.vertices[(i + 1) % n].p;
    const double d = dist(p0, p1);
    if (d <= 1e-12) continue;
    if (std::abs(v.bulge) <= 1e-12 || !std::isfinite(v.bulge)) {
      out.push_back({Line{p0, p1}, false});
      continue;
    }
    const double b = v.bulge;
    const Vec2 mid = (p0 + p1) * 0.5;
    const Vec2 n2 = perp((p1 - p0) / d);
    const double offset = (d / 2) * (1 - b * b) / (2 * b);  // signed: midpoint to centre
    const Vec2 c = mid + n2 * offset;
    const double r = dist(c, p0);
    const double a0 = angleOf(p0 - c), a1 = angleOf(p1 - c);
    if (b > 0) {
      out.push_back({Arc{c, r, normAngle(a0), normAngle(a1)}, false});
    } else {
      out.push_back({Arc{c, r, normAngle(a1), normAngle(a0)}, true});
    }
  }
  return out;
}

double bulgeOf(const Arc& arc, bool reversed) {
  const double b = std::tan(sweep(arc.start, arc.end) / 4);
  return reversed ? -b : b;
}

Polyline transform(const Polyline& pl, const Affine& m) {
  if (!(std::abs(m.det()) > 0)) bad("transform: the matrix is singular");
  const bool hasArcs = std::any_of(pl.vertices.begin(), pl.vertices.end(),
                                   [](const Vertex& v) { return std::abs(v.bulge) > 1e-12; });
  if (hasArcs && !m.similarity()) bad("a polyline with arcs can only be moved, rotated, mirrored or scaled uniformly");
  Polyline o = pl;
  for (auto& v : o.vertices) {
    v.p = m.apply(v.p);
    if (m.det() < 0) v.bulge = -v.bulge;
  }
  return o;
}

}  // namespace aiocad::geom2d
