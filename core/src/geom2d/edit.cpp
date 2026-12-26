// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom2d/edit.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <numeric>
#include <string>
#include <utility>

#include "error.h"

namespace aiocad::geom2d {

namespace {

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

template <class... Ts>
struct Overloaded : Ts... {
  using Ts::operator()...;
};
template <class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

double sizeOf(const Curve& c) {
  const Box2 b = bounds(c);
  return std::max({b.max.x - b.min.x, b.max.y - b.min.y, 1e-9});
}

// Parameter tolerance: hits closer than this (in parameter) to each other or to an end are one.
double paramTol(const Curve& c) {
  const Range r = range(c);
  return std::max((r.t1 - r.t0) * 1e-9, 1e-12);
}

double period(const Curve& c) {
  if (std::holds_alternative<Circle>(c) || std::holds_alternative<Ellipse>(c)) return kTwoPi;
  const Range r = range(c);
  return r.t1 - r.t0;  // closed splines
}

// Sorted, de-duplicated parameters on `c` where `cutters` cross it.
std::vector<double> cutParams(const Curve& c, const std::vector<Curve>& cutters) {
  std::vector<double> ts;
  const double tol = sizeOf(c) * 1e-9;
  for (const Curve& k : cutters) {
    for (const Hit& h : intersect(c, k, tol)) ts.push_back(h.t1);
  }
  std::sort(ts.begin(), ts.end());
  const double eps = paramTol(c);
  std::vector<double> out;
  for (double t : ts) {
    if (out.empty() || t - out.back() > eps) out.push_back(t);
  }
  return out;
}

// ------------------------------------------------------------------ splines

struct H {
  double x, y, w;
};

std::vector<H> homogeneous(const Spline& s) {
  std::vector<H> h(s.poles.size());
  for (size_t i = 0; i < h.size(); ++i) {
    const double w = s.weights.empty() ? 1.0 : s.weights[i];
    h[i] = {s.poles[i].x * w, s.poles[i].y * w, w};
  }
  return h;
}

Spline fromHomogeneous(int degree, const std::vector<H>& h, std::vector<double> knots, bool rational) {
  Spline s;
  s.degree = degree;
  s.knots = std::move(knots);
  s.poles.resize(h.size());
  if (rational) s.weights.resize(h.size());
  for (size_t i = 0; i < h.size(); ++i) {
    s.poles[i] = {h[i].x / h[i].w, h[i].y / h[i].w};
    if (rational) s.weights[i] = h[i].w;
  }
  return s;
}

// Boehm knot insertion of u, `times` times.
void insertKnot(int degree, std::vector<H>& P, std::vector<double>& U, double u, int times) {
  const size_t p = static_cast<size_t>(degree);
  for (int r = 0; r < times; ++r) {
    // span k: U[k] <= u < U[k + 1], p <= k < P.size()
    size_t k = static_cast<size_t>(std::upper_bound(U.begin(), U.end(), u) - U.begin()) - 1;
    k = std::clamp(k, p, P.size() - 1);
    std::vector<H> Q(P.size() + 1);
    for (size_t i = 0; i <= k - p; ++i) Q[i] = P[i];
    for (size_t i = k - p + 1; i <= k; ++i) {
      const double den = U[i + p] - U[i];
      const double a = den > 0 ? (u - U[i]) / den : 0.0;
      Q[i] = {(1 - a) * P[i - 1].x + a * P[i].x, (1 - a) * P[i - 1].y + a * P[i].y, (1 - a) * P[i - 1].w + a * P[i].w};
    }
    for (size_t i = k + 1; i < Q.size(); ++i) Q[i] = P[i - 1];
    P = std::move(Q);
    U.insert(U.begin() + static_cast<long>(k) + 1, u);
  }
}

// ------------------------------------------------------------------ polylines

struct PolySeg {
  std::optional<Segment> seg;  // nullopt: zero length
  size_t vertex = 0;           // from vertex `vertex` to the next
};

std::optional<Segment> segmentOf(const Polyline& pl, size_t i) {
  const size_t n = pl.vertices.size();
  Polyline two{{pl.vertices[i], {pl.vertices[(i + 1) % n].p, 0}}, false};
  auto s = segments(two);
  if (s.empty()) return std::nullopt;
  return s[0];
}

size_t segmentCount(const Polyline& pl) {
  const size_t n = pl.vertices.size();
  if (n < 2) return 0;
  return pl.closed ? n : n - 1;
}

// Curve parameter of a segment at fraction f along the polyline's direction.
double segParam(const Segment& s, double f) {
  const Range r = range(s.curve);
  return s.reversed ? r.t1 - f * (r.t1 - r.t0) : r.t0 + f * (r.t1 - r.t0);
}
double segFraction(const Segment& s, double t) {
  const Range r = range(s.curve);
  const double f = (t - r.t0) / (r.t1 - r.t0);
  return s.reversed ? 1 - f : f;
}

// The unit direction of travel at fraction f.
Vec2 directionAt(const Segment& s, double f) {
  const Vec2 d = unit(derivativeAt(s.curve, segParam(s, f)));
  return s.reversed ? -d : d;
}

// A bulge for the part f0..f1 of a segment whose bulge is b.
double partialBulge(double b, double f0, double f1) {
  if (b == 0) return 0;
  return std::tan((f1 - f0) * std::atan(b));
}

// ------------------------------------------------------------------ carriers for fillets

struct Carrier {
  bool line = true;
  Vec2 p, d;     // line: point and unit direction
  Vec2 c;        // circle: centre
  double r = 0;  // circle: radius
};

Carrier carrierOf(const Curve& c) {
  return std::visit(Overloaded{
                        [](const Line& l) { return Carrier{true, l.a, unit(l.b - l.a), {}, 0}; },
                        [](const Circle& k) { return Carrier{false, {}, {}, k.c, k.r}; },
                        [](const Arc& a) { return Carrier{false, {}, {}, a.c, a.r}; },
                        [](const auto&) -> Carrier { bad("fillet works on lines, arcs and circles"); },
                    },
                    c);
}

// Intersections of two infinite carriers.
std::vector<Vec2> meet(const Carrier& a, const Carrier& b) {
  std::vector<Vec2> out;
  if (a.line && b.line) {
    const double den = cross(a.d, b.d);
    if (std::abs(den) < 1e-12) return out;
    const double t = cross(b.p - a.p, b.d) / den;
    out.push_back(a.p + a.d * t);
    return out;
  }
  if (a.line != b.line) {
    const Carrier& l = a.line ? a : b;
    const Carrier& k = a.line ? b : a;
    const Vec2 f = l.p + l.d * dot(k.c - l.p, l.d);  // foot of the centre
    const double h = dist(f, k.c);
    if (h > k.r * (1 + 1e-12)) return out;
    const double s = std::sqrt(std::max(0.0, k.r * k.r - h * h));
    out.push_back(f - l.d * s);
    if (s > 0) out.push_back(f + l.d * s);
    return out;
  }
  const double d = dist(a.c, b.c);
  if (d <= 0 || d > a.r + b.r + 1e-12 * (a.r + b.r) || d < std::abs(a.r - b.r) * (1 - 1e-12)) return out;
  const double x = (d * d + a.r * a.r - b.r * b.r) / (2 * d);
  const double y = std::sqrt(std::max(0.0, a.r * a.r - x * x));
  const Vec2 u = (b.c - a.c) / d;
  out.push_back(a.c + u * x + perp(u) * y);
  if (y > 0) out.push_back(a.c + u * x - perp(u) * y);
  return out;
}

std::vector<Carrier> offsetsOf(const Carrier& k, double r) {
  if (k.line) {
    const Vec2 n = perp(k.d);
    return {Carrier{true, k.p + n * r, k.d, {}, 0}, Carrier{true, k.p - n * r, k.d, {}, 0}};
  }
  std::vector<Carrier> out{Carrier{false, {}, {}, k.c, k.r + r}};
  if (k.r - r > 0) out.push_back(Carrier{false, {}, {}, k.c, k.r - r});
  return out;
}

Vec2 footOn(const Carrier& k, Vec2 p) {
  if (k.line) return k.p + k.d * dot(p - k.p, k.d);
  const Vec2 u = p == k.c ? Vec2{1, 0} : unit(p - k.c);
  return k.c + u * k.r;
}

// Which side of a carrier p is on: lines by the cross product, circles inside (-1) / outside (+1).
int sideOf(const Carrier& k, Vec2 p) {
  const double s = k.line ? cross(k.d, p - k.p) : dist(p, k.c) - k.r;
  return s > 0 ? 1 : (s < 0 ? -1 : 0);
}

// `c` (a line or an arc) cut or lengthened to end at `t`, keeping the part on the pick's side.
// Circles stay as they are (nullopt).
std::optional<Curve> trimTo(const Curve& c, Vec2 t, Vec2 pick) {
  if (const auto* l = std::get_if<Line>(&c)) {
    const Vec2 d = l->b - l->a;
    const double u = dot(t - l->a, d) / dot(d, d);
    const double up = dot(pick - l->a, d) / dot(d, d);
    Line out = up >= u ? Line{t, l->b} : Line{l->a, t};
    if (dist(out.a, out.b) <= norm(d) * 1e-9) bad("the radius is too large for these lines");
    return out;
  }
  if (const auto* a = std::get_if<Arc>(&c)) {
    const double at = normAngle(angleOf(t - a->c));
    const double ap = normAngle(angleOf(pick - a->c));
    const Arc keepEnd{a->c, a->r, at, a->end}, keepStart{a->c, a->r, a->start, at};
    auto contains = [&](const Arc& x) { return sweep(x.start, ap) <= sweep(x.start, x.end) + 1e-12; };
    const bool e = contains(keepEnd), s = contains(keepStart);
    const Arc* pickArc;
    if (e != s) {
      pickArc = e ? &keepEnd : &keepStart;
    } else {
      pickArc = sweep(keepEnd.start, keepEnd.end) <= sweep(keepStart.start, keepStart.end) ? &keepEnd : &keepStart;
    }
    if (sweep(pickArc->start, pickArc->end) >= kTwoPi - 1e-12) bad("the radius is too large for this arc");
    return *pickArc;
  }
  return std::nullopt;  // circles
}

// `c` (a line or an arc) cut or lengthened to start at the fillet's tangent point `t`, keeping the
// part that runs away from the fillet arc (which leaves `t` towards `other`, the other tangent
// point). Circles stay as they are (nullopt).
std::optional<Curve> trimAway(const Curve& c, Vec2 t, Vec2 other) {
  if (const auto* l = std::get_if<Line>(&c)) {
    const Vec2 d = l->b - l->a;
    const double len2 = dot(d, d);
    const double u = dot(t - l->a, d) / len2;
    const bool arcTowardsB = dot(other - t, d) > 0;  // the arc leaves towards b: keep the a side
    const double eps = 1e-9;
    if (arcTowardsB) {
      if (u <= eps) bad("the radius is too large for these lines");
      return Line{l->a, t};
    }
    if (u >= 1 - eps) bad("the radius is too large for these lines");
    return Line{t, l->b};
  }
  if (const auto* a = std::get_if<Arc>(&c)) {
    const double at = normAngle(angleOf(t - a->c));
    const bool arcCcw = dot(other - t, perp(t - a->c)) > 0;  // the fillet leaves t counter-clockwise
    const Arc out = arcCcw ? Arc{a->c, a->r, a->start, at} : Arc{a->c, a->r, at, a->end};
    // The kept arc must still hold the far end's half of the original arc.
    const double orig = sweep(a->start, a->end), now = sweep(out.start, out.end);
    if (now >= kTwoPi - 1e-9 || now > orig + (kTwoPi - orig) / 2) bad("the radius is too large for this arc");
    return out;
  }
  return std::nullopt;
}

// ------------------------------------------------------------------ extend helpers

double boundsReach(const std::vector<Curve>& boundaries, Vec2 from) {
  Box2 b;
  for (const Curve& k : boundaries) b.add(bounds(k));
  if (b.empty()) return 0;
  double r = 0;
  for (Vec2 q : {b.min, b.max, Vec2{b.min.x, b.max.y}, Vec2{b.max.x, b.min.y}}) r = std::max(r, dist(q, from));
  return 2 * r + 1;
}

// The spline with a straight piece from its start (atStart) or end to `to`.
Spline lengthened(Spline s, bool atStart, Vec2 to) {
  if (atStart) {
    // The same at the end of the spline run backwards.
    auto backwards = [](Spline x) {
      std::reverse(x.poles.begin(), x.poles.end());
      std::reverse(x.weights.begin(), x.weights.end());
      std::reverse(x.knots.begin(), x.knots.end());
      const double sum = x.knots.front() + x.knots.back();
      for (double& k : x.knots) k = sum - k;
      return x;
    };
    return backwards(lengthened(backwards(std::move(s)), false, to));
  }
  const size_t p = static_cast<size_t>(s.degree);
  const double t1 = range(Curve{s}).t1;
  const double speed = norm(derivativeAt(Curve{s}, t1));
  const bool rational = !s.weights.empty();
  // End the spline on its last pole: p copies of the last knot.
  const auto have = static_cast<size_t>(std::count(s.knots.begin(), s.knots.end(), t1));
  if (have < p) {
    auto P = homogeneous(s);
    insertKnot(s.degree, P, s.knots, t1, static_cast<int>(p - have));
    s = fromHomogeneous(s.degree, P, s.knots, rational);
  }
  s.knots.erase(std::lower_bound(s.knots.begin(), s.knots.end(), t1), s.knots.end());
  s.poles.resize(s.knots.size());
  if (rational) s.weights.resize(s.poles.size());
  s.knots.insert(s.knots.end(), p, t1);
  // The piece runs at the speed the spline ends with.
  const Vec2 from = s.poles.back();
  const double w = rational ? s.weights.back() : 1;
  for (size_t i = 1; i <= p; ++i) {
    s.poles.push_back(from + (to - from) * (static_cast<double>(i) / static_cast<double>(p)));
    if (rational) s.weights.push_back(w);
  }
  s.knots.insert(s.knots.end(), p + 1, t1 + dist(from, to) / speed);
  return s;
}

// The extended curve at its start (atStart) or end.
std::optional<Curve> extendEnd(const Curve& c, bool atStart, const std::vector<Curve>& boundaries) {
  if (const auto* l = std::get_if<Line>(&c)) {
    const Vec2 from = atStart ? l->a : l->b;
    const Vec2 dir = unit(atStart ? l->a - l->b : l->b - l->a);
    const double reach = boundsReach(boundaries, from);
    if (reach <= 0) return std::nullopt;
    const Line ray{from, from + dir * reach};
    const double eps = norm(l->b - l->a) * 1e-9;
    double best = HUGE_VAL;
    for (const Curve& k : boundaries) {
      for (const Hit& h : intersect(ray, k, reach * 1e-12)) {
        const double d = h.t1 * reach;
        if (d > eps && d < best) best = d;
      }
    }
    if (!std::isfinite(best)) return std::nullopt;
    const Vec2 to = from + dir * best;
    return atStart ? Line{to, l->b} : Line{l->a, to};
  }
  if (std::holds_alternative<Arc>(c) || std::holds_alternative<Ellipse>(c)) {
    if (closed(c)) bad("a closed curve has no ends to extend");
    const Range r = range(c);
    const double sw = r.t1 - r.t0;
    Curve carrier;
    double endAngle;  // carrier parameter of the end being extended
    if (const auto* a = std::get_if<Arc>(&c)) {
      carrier = Circle{a->c, a->r};
      endAngle = atStart ? a->start : a->end;
    } else {
      Ellipse e = std::get<Ellipse>(c);
      endAngle = atStart ? r.t0 : r.t1;
      e.t0 = 0;
      e.t1 = kTwoPi;
      carrier = e;
    }
    const double eps = 1e-9;
    double best = HUGE_VAL;
    for (const Curve& k : boundaries) {
      for (const Hit& h : intersect(carrier, k, sizeOf(c) * 1e-9)) {
        // Angular distance beyond the end, in the direction of extension.
        const double d = atStart ? normAngle(endAngle - h.t1) : normAngle(h.t1 - endAngle);
        if (d > eps && d < kTwoPi - sw - eps && d < best) best = d;
      }
    }
    if (!std::isfinite(best)) return std::nullopt;
    if (const auto* a = std::get_if<Arc>(&c)) {
      Arc o = *a;
      if (atStart) {
        o.start = normAngle(a->start - best);
      } else {
        o.end = normAngle(a->end + best);
      }
      return o;
    }
    Ellipse o = std::get<Ellipse>(c);
    o.t0 = atStart ? r.t0 - best : r.t0;
    o.t1 = atStart ? r.t1 : r.t1 + best;
    return o;
  }
  if (const auto* s = std::get_if<Spline>(&c)) {
    if (closed(c)) bad("a closed curve has no ends to extend");
    // Straight on along the end's tangent, as one more piece of the spline.
    const Range r = range(c);
    const Vec2 from = atStart ? start(c) : end(c);
    Vec2 dir = unit(derivativeAt(c, atStart ? r.t0 : r.t1));
    if (atStart) dir = -dir;
    if (norm(dir) < 0.5) bad("this spline has no direction at that end");
    const auto to = extendEnd(Line{from - dir * sizeOf(c), from}, false, boundaries);
    if (!to) return std::nullopt;
    return lengthened(*s, atStart, std::get<Line>(*to).b);
  }
  bad("a circle has no ends to extend");
}

// ------------------------------------------------------------------ offset helpers

// Solves a banded system A x = b in place (A has bandwidth `bw` below and above the diagonal,
// stored as rows of 2·bw + 1). No pivoting: B-spline collocation matrices are totally positive.
void solveBanded(std::vector<std::vector<double>>& A, size_t bw, std::vector<Vec2>& b) {
  const size_t n = b.size();
  auto at = [&](size_t i, size_t j) -> double& { return A[i][j + bw - i]; };
  for (size_t k = 0; k < n; ++k) {
    const double piv = at(k, k);
    if (std::abs(piv) < 1e-300) bad("offset: the curve couldn't be approximated");
    for (size_t i = k + 1; i < std::min(n, k + bw + 1); ++i) {
      const double f = at(i, k) / piv;
      if (f == 0) continue;
      for (size_t j = k; j < std::min(n, k + bw + 1); ++j) at(i, j) -= f * at(k, j);
      b[i] = b[i] - b[k] * f;
    }
  }
  for (size_t k = n; k-- > 0;) {
    Vec2 s = b[k];
    for (size_t j = k + 1; j < std::min(n, k + bw + 1); ++j) s = s - b[j] * at(k, j);
    b[k] = s / at(k, k);
  }
}

// B-spline basis functions N_{k-p..k, p}(u) (The NURBS Book A2.2).
void basis(const std::vector<double>& U, size_t k, double u, int p, std::vector<double>& N) {
  N.assign(static_cast<size_t>(p) + 1, 0.0);
  std::vector<double> left(N.size()), right(N.size());
  N[0] = 1;
  for (size_t j = 1; j <= static_cast<size_t>(p); ++j) {
    left[j] = u - U[k + 1 - j];
    right[j] = U[k + j] - u;
    double saved = 0;
    for (size_t r = 0; r < j; ++r) {
      const double den = right[r + 1] + left[j - r];
      const double tmp = den != 0 ? N[r] / den : 0;
      N[r] = saved + right[r + 1] * tmp;
      saved = left[j - r] * tmp;
    }
    N[j] = saved;
  }
}

Vec2 offsetPoint(const Curve& c, double t, double d) {
  const Vec2 der = derivativeAt(c, t);
  return pointAt(c, t) + perp(unit(der)) * d;
}

}  // namespace

// ------------------------------------------------------------------ pieces

std::pair<Spline, Spline> split(const Spline& s, double u) {
  const Range r = range(s);
  if (!(u > r.t0 && u < r.t1)) bad("split: parameter outside the spline");
  const int p = s.degree;
  auto P = homogeneous(s);
  auto U = s.knots;
  const int mult = static_cast<int>(std::count(U.begin(), U.end(), u));
  if (mult < p) insertKnot(p, P, U, u, p - mult);
  // j: index of the last knot equal to u; the shared pole is j - p.
  const size_t j = static_cast<size_t>(std::upper_bound(U.begin(), U.end(), u) - U.begin()) - 1;
  const size_t shared = j - static_cast<size_t>(p);
  std::vector<double> lk(U.begin(), U.begin() + static_cast<long>(j) + 1);
  lk.push_back(u);
  std::vector<double> rk{u};
  rk.insert(rk.end(), U.begin() + static_cast<long>(j - static_cast<size_t>(p) + 1), U.end());
  // With multiplicity > p already (a kink), keep only p + 1 copies on each side.
  std::vector<H> lp(P.begin(), P.begin() + static_cast<long>(shared) + 1);
  std::vector<H> rp(P.begin() + static_cast<long>(shared), P.end());
  while (lk.size() > lp.size() + static_cast<size_t>(p) + 1) lk.pop_back();
  while (rk.size() > rp.size() + static_cast<size_t>(p) + 1) rk.erase(rk.begin());
  const bool rational = !s.weights.empty();
  return {fromHomogeneous(p, lp, std::move(lk), rational), fromHomogeneous(p, rp, std::move(rk), rational)};
}

Curve subcurve(const Curve& c, double t0, double t1) {
  if (!(t1 > t0)) bad("subcurve: empty range");
  return std::visit(Overloaded{
                        [&](const Line& l) -> Curve { return Line{l.a + (l.b - l.a) * t0, l.a + (l.b - l.a) * t1}; },
                        [&](const Circle& k) -> Curve {
                          return Arc{k.c, k.r, normAngle(t0), normAngle(t1)};
                        },
                        [&](const Arc& a) -> Curve {
                          return Arc{a.c, a.r, normAngle(a.start + t0), normAngle(a.start + t1)};
                        },
                        [&](const Ellipse& e) -> Curve {
                          Ellipse o = e;
                          o.t0 = normAngle(t0);
                          o.t1 = o.t0 + (t1 - t0);
                          if (o.t1 - o.t0 >= kTwoPi) o.t1 = o.t0 + kTwoPi;
                          return o;
                        },
                        [&](const Spline& s) -> Curve {
                          const Range r = range(s);
                          const double eps = paramTol(c);
                          if (t1 > r.t1 + eps) bad("a closed spline can't be cut across its seam into one piece");
                          Spline out = s;
                          if (t0 > r.t0 + eps) out = split(out, t0).second;
                          if (t1 < r.t1 - eps) out = split(out, t1).first;
                          return out;
                        },
                    },
                    c);
}

Vec2 pointAt(const Polyline& pl, double s) {
  const size_t n = segmentCount(pl);
  if (n == 0) return pl.vertices.empty() ? Vec2{} : pl.vertices[0].p;
  s = std::clamp(s, 0.0, static_cast<double>(n));
  size_t i = std::min(static_cast<size_t>(s), n - 1);
  const double f = s - static_cast<double>(i);
  auto seg = segmentOf(pl, i);
  if (!seg) return pl.vertices[i].p;
  return pointAt(seg->curve, segParam(*seg, f));
}

double closestParam(const Polyline& pl, Vec2 p) {
  double best = HUGE_VAL, param = 0;
  for (size_t i = 0; i < segmentCount(pl); ++i) {
    auto seg = segmentOf(pl, i);
    if (!seg) continue;
    const Closest c = closest(seg->curve, p);
    if (c.distance < best) {
      best = c.distance;
      param = static_cast<double>(i) + segFraction(*seg, c.t);
    }
  }
  return param;
}

Polyline subpolyline(const Polyline& pl, double s0, double s1) {
  const size_t n = segmentCount(pl);
  if (n == 0 || !(s1 > s0)) bad("subpolyline: empty range");
  Polyline out;
  // Walk segment by segment from s0 to s1 (indices modulo n for closed polylines).
  double s = s0;
  while (s1 - s > 1e-12) {
    const double base = std::floor(s + 1e-12);
    const size_t i = static_cast<size_t>(base) % n;
    const double f0 = std::max(0.0, s - base);
    const double f1 = std::min(1.0, s1 - base);
    const double b = pl.vertices[i].bulge;
    out.vertices.push_back({pointAt(pl, static_cast<double>(i) + f0), partialBulge(b, f0, f1)});
    s = base + f1;
    if (f1 >= 1.0) s = base + 1;
  }
  const double endBase = std::floor(s1 - 1e-12);
  const size_t ie = static_cast<size_t>(endBase) % n;
  out.vertices.push_back({pointAt(pl, static_cast<double>(ie) + (s1 - endBase)), 0});
  return out;
}

// ------------------------------------------------------------------ trim

namespace {

// The part of a closed curve from `lo` round to `hi`, at most a period further. A spline's can't cross
// its seam in one piece: then it is two.
std::vector<Curve> wayRound(const Curve& c, double lo, double hi) {
  if (!std::holds_alternative<Spline>(c)) return {subcurve(c, lo, hi)};
  const Range r = range(c);
  const double eps = paramTol(c), per = period(c);
  if (lo >= r.t1 - eps) {
    lo -= per;
    hi -= per;
  }
  if (hi <= r.t1 + eps) return {subcurve(c, lo, std::min(hi, r.t1))};
  std::vector<Curve> out;
  if (r.t1 - lo > eps) out.push_back(subcurve(c, lo, r.t1));
  if (hi - per - r.t0 > eps) out.push_back(subcurve(c, r.t0, hi - per));
  return out;
}

}  // namespace

std::vector<Curve> trim(const Curve& c, const std::vector<Curve>& cutters, Vec2 pick) {
  const Range r = range(c);
  const double tp = closest(c, pick).t;
  std::vector<double> ts = cutParams(c, cutters);
  const double eps = paramTol(c);
  if (!closed(c)) {
    ts.erase(std::remove_if(ts.begin(), ts.end(), [&](double t) { return t <= r.t0 + eps || t >= r.t1 - eps; }),
             ts.end());
    double a = r.t0, b = r.t1;
    for (double t : ts) {
      if (t < tp) a = t;
      if (t > tp) {
        b = t;
        break;
      }
    }
    std::vector<Curve> out;
    if (a > r.t0 + eps) out.push_back(subcurve(c, r.t0, a));
    if (b < r.t1 - eps) out.push_back(subcurve(c, b, r.t1));
    return out;
  }
  if (ts.size() < 2) return {};  // the whole loop is the picked piece
  const double per = period(c);
  // The cut points around tp: a (before) and b (after), going round.
  double a = ts.back() - per, b = ts.front() + per;
  for (double t : ts) {
    if (t <= tp) a = t;
  }
  for (double t : ts) {
    if (t > tp) {
      b = t;
      break;
    }
  }
  return wayRound(c, b, a + per);  // what remains
}

std::vector<Polyline> trim(const Polyline& pl, const std::vector<Curve>& cutters, Vec2 pick) {
  const size_t n = segmentCount(pl);
  if (n == 0) bad("trim: the polyline has no segments");
  std::vector<double> ss;
  for (size_t i = 0; i < n; ++i) {
    auto seg = segmentOf(pl, i);
    if (!seg) continue;
    for (double t : cutParams(seg->curve, cutters)) ss.push_back(static_cast<double>(i) + segFraction(*seg, t));
  }
  std::sort(ss.begin(), ss.end());
  std::vector<double> u;
  for (double s : ss) {
    if (u.empty() || s - u.back() > 1e-9) u.push_back(s);
  }
  const double sp = closestParam(pl, pick);
  const double total = static_cast<double>(n);
  if (!pl.closed) {
    u.erase(std::remove_if(u.begin(), u.end(), [&](double s) { return s <= 1e-9 || s >= total - 1e-9; }), u.end());
    double a = 0, b = total;
    for (double s : u) {
      if (s < sp) a = s;
      if (s > sp) {
        b = s;
        break;
      }
    }
    std::vector<Polyline> out;
    if (a > 1e-9) out.push_back(subpolyline(pl, 0, a));
    if (b < total - 1e-9) out.push_back(subpolyline(pl, b, total));
    return out;
  }
  if (u.size() < 2) return {};
  double a = u.back() - total, b = u.front() + total;
  for (double s : u) {
    if (s <= sp) a = s;
  }
  for (double s : u) {
    if (s > sp) {
      b = s;
      break;
    }
  }
  return {subpolyline(pl, b, a + total)};
}

// ------------------------------------------------------------------ extend

std::optional<Curve> extend(const Curve& c, const std::vector<Curve>& boundaries, Vec2 pick) {
  if (closed(c)) bad("a closed curve has no ends to extend");
  const Range r = range(c);
  const double tp = closest(c, pick).t;
  return extendEnd(c, tp < (r.t0 + r.t1) / 2, boundaries);
}

std::optional<Polyline> extend(const Polyline& pl, const std::vector<Curve>& boundaries, Vec2 pick) {
  if (pl.closed) bad("a closed polyline has no ends to extend");
  const size_t n = segmentCount(pl);
  if (n == 0) bad("extend: the polyline has no segments");
  const bool atStart = closestParam(pl, pick) < static_cast<double>(n) / 2;
  const size_t i = atStart ? 0 : n - 1;
  auto seg = segmentOf(pl, i);
  if (!seg) bad("extend: the end segment has zero length");
  // The segment's travel start is the curve's end if it's a reversed arc.
  const bool curveStart = atStart != seg->reversed;
  auto ext = extendEnd(seg->curve, curveStart, boundaries);
  if (!ext) return std::nullopt;
  Polyline out = pl;
  const Vec2 p = curveStart ? start(*ext) : end(*ext);
  if (atStart) {
    out.vertices[0].p = p;
  } else {
    out.vertices[n].p = p;
  }
  if (const auto* a = std::get_if<Arc>(&*ext)) out.vertices[i].bulge = bulgeOf(*a, seg->reversed);
  return out;
}

// ------------------------------------------------------------------ offset

int offsetSide(const Curve& c, Vec2 pick) {
  const Closest k = closest(c, pick);
  if (const auto* ci = std::get_if<Circle>(&c)) return dist(pick, ci->c) < ci->r ? 1 : -1;
  if (const auto* a = std::get_if<Arc>(&c)) return dist(pick, a->c) < a->r ? 1 : -1;
  return cross(derivativeAt(c, k.t), pick - k.point) >= 0 ? 1 : -1;
}

int offsetSide(const Polyline& pl, Vec2 pick) {
  const double s = closestParam(pl, pick);
  const size_t n = segmentCount(pl);
  const size_t i = std::min(static_cast<size_t>(s), n - 1);
  auto seg = segmentOf(pl, i);
  if (!seg) return 1;
  // Nearest to a corner: the pick is on the side that the polyline turns away from.
  const double f = s - static_cast<double>(i);
  std::optional<Segment> before, after;
  if (f < 1e-9 && (pl.closed || i > 0)) before = segmentOf(pl, (i + n - 1) % n), after = seg;
  if (f > 1 - 1e-9 && (pl.closed || i + 1 < n)) before = seg, after = segmentOf(pl, (i + 1) % n);
  if (before && after) {
    const double turn = cross(directionAt(*before, 1), directionAt(*after, 0));
    if (std::abs(turn) > 1e-9) return turn > 0 ? -1 : 1;
  }
  const double t = segParam(*seg, f);
  Vec2 d = derivativeAt(seg->curve, t);
  if (seg->reversed) d = -d;
  return cross(d, pick - pointAt(seg->curve, t)) >= 0 ? 1 : -1;
}

Spline interpolate(const std::vector<Vec2>& Q, int p) {
  const size_t n = Q.size();
  if (n < 2) bad("interpolate: needs two points");
  p = std::min<int>(p, static_cast<int>(n) - 1);
  std::vector<double> ub(n, 0.0);
  double total = 0;
  for (size_t k = 1; k < n; ++k) total += dist(Q[k], Q[k - 1]);
  if (!(total > 0)) bad("interpolate: the points coincide");
  for (size_t k = 1; k < n; ++k) ub[k] = ub[k - 1] + dist(Q[k], Q[k - 1]) / total;
  ub[n - 1] = 1;
  const size_t pp = static_cast<size_t>(p);
  std::vector<double> U(n + pp + 1, 0.0);
  for (size_t j = n; j < U.size(); ++j) U[j] = 1;
  for (size_t j = 1; j + pp < n; ++j) {
    double s = 0;
    for (size_t i = j; i < j + pp; ++i) s += ub[i];
    U[j + pp] = s / static_cast<double>(p);
  }
  Spline tmp;
  tmp.degree = p;
  tmp.knots = U;
  tmp.poles.assign(n, {});
  std::vector<std::vector<double>> A(n, std::vector<double>(2 * pp + 1, 0.0));
  std::vector<double> N;
  for (size_t k = 0; k < n; ++k) {
    size_t span;
    if (ub[k] >= 1) {
      span = n - 1;
    } else {
      span = static_cast<size_t>(std::upper_bound(U.begin(), U.end(), ub[k]) - U.begin()) - 1;
      span = std::clamp(span, pp, n - 1);
    }
    basis(U, span, ub[k], p, N);
    for (size_t j = 0; j <= pp; ++j) {
      const size_t col = span - pp + j;
      if (col + pp < k || col > k + pp) bad("interpolate: the points are too unevenly spaced");
      A[k][col + pp - k] = N[j];
    }
  }
  std::vector<Vec2> b = Q;
  solveBanded(A, pp, b);
  tmp.poles = std::move(b);
  return tmp;
}

Curve offset(const Curve& c, double d, double tol) {
  if (!std::isfinite(d) || d == 0) bad("offset: the distance must be a non-zero number");
  return std::visit(
      Overloaded{
          [&](const Line& l) -> Curve {
            const Vec2 n = perp(unit(l.b - l.a)) * d;
            return Line{l.a + n, l.b + n};
          },
          [&](const Circle& k) -> Curve {
            if (k.r - d <= 0) bad("the offset distance is larger than the radius");
            return Circle{k.c, k.r - d};
          },
          [&](const Arc& a) -> Curve {
            if (a.r - d <= 0) bad("the offset distance is larger than the radius");
            return Arc{a.c, a.r - d, a.start, a.end};
          },
          [&](const auto&) -> Curve {
            // Ellipses and splines: interpolate the exact offset points until the fit is within tol.
            const Range r = range(c);
            tol = std::max(tol, sizeOf(c) * 1e-9);
            for (size_t n = 16; n <= 4096; n *= 2) {
              std::vector<Vec2> pts(n + 1);
              std::vector<double> ts(n + 1);
              for (size_t i = 0; i <= n; ++i) {
                ts[i] = r.t0 + (r.t1 - r.t0) * static_cast<double>(i) / static_cast<double>(n);
                pts[i] = offsetPoint(c, ts[i], d);
              }
              const Spline s = interpolate(pts);
              double err = 0;
              for (size_t i = 0; i < n && err <= tol; ++i) {
                const Vec2 q = offsetPoint(c, (ts[i] + ts[i + 1]) / 2, d);
                err = std::max(err, closest(s, q).distance);
              }
              if (err <= tol) return s;
            }
            bad("offset: the curve couldn't be approximated within tolerance");
          },
      },
      c);
}

namespace {

// Each segment offset and joined to the next, loops and all: for polylines that cross themselves,
// where "too close to the polyline" would cut the offset at every crossing.
Polyline offsetWithLoops(const Polyline& pl, double d) {
  struct Piece {
    Curve curve;  // offset Line or Arc, in the polyline's direction (start → end)
    bool reversed;
    size_t vertex;
    Vec2 s, e;
  };
  std::vector<Piece> pieces;
  for (size_t i = 0; i < segmentCount(pl); ++i) {
    auto seg = segmentOf(pl, i);
    if (!seg) continue;
    // A reversed arc runs clockwise: its left is outside.
    const double dd = seg->reversed ? -d : d;
    const Curve o = offset(seg->curve, dd);
    Vec2 s = start(o), e = end(o);
    if (seg->reversed) std::swap(s, e);
    pieces.push_back({o, seg->reversed, i, s, e});
  }
  if (pieces.empty()) bad("offset: the polyline has no segments");
  auto carrier = [](const Piece& p) { return carrierOf(p.curve); };
  Polyline out;
  out.closed = pl.closed;
  const size_t m = pieces.size();
  // Joint between piece i and piece i + 1.
  std::vector<Vec2> joint(m);
  std::vector<bool> roundJoin(m, false);
  const size_t joints = pl.closed ? m : m - 1;
  for (size_t i = 0; i < joints; ++i) {
    const Piece& A = pieces[i];
    const Piece& B = pieces[(i + 1) % m];
    if (dist(A.e, B.s) <= std::abs(d) * 1e-9) {
      joint[i] = A.e;
      continue;
    }
    const Vec2 v = pl.vertices[B.vertex].p;  // the original corner
    std::optional<Vec2> best;
    for (Vec2 q : meet(carrier(A), carrier(B))) {
      if (dist(q, v) > 10 * std::abs(d) + dist(A.e, B.s)) continue;
      if (!best || dist(q, A.e) + dist(q, B.s) < dist(*best, A.e) + dist(*best, B.s)) best = q;
    }
    if (best) {
      joint[i] = *best;
    } else {
      roundJoin[i] = true;
    }
  }
  auto bulgeFor = [](const Piece& p, Vec2 from, Vec2 to) {
    const auto* a = std::get_if<Arc>(&p.curve);
    if (!a) return 0.0;
    const double a0 = angleOf(from - a->c), a1 = angleOf(to - a->c);
    if (!p.reversed) return std::tan(sweep(a0, a1) / 4);
    return -std::tan(sweep(a1, a0) / 4);
  };
  for (size_t i = 0; i < m; ++i) {
    const Piece& P = pieces[i];
    const bool hasPrev = pl.closed || i > 0;
    const size_t prev = (i + m - 1) % m;
    Vec2 from = P.s;
    if (hasPrev && !roundJoin[prev]) from = joint[prev];
    Vec2 to = P.e;
    if ((pl.closed || i + 1 < m) && !roundJoin[i]) to = joint[i];
    out.vertices.push_back({from, bulgeFor(P, from, to)});
    if ((pl.closed || i + 1 < m) && roundJoin[i]) {
      // Round join around the original corner, from this piece's end to the next one's start.
      const Vec2 v = pl.vertices[pieces[(i + 1) % m].vertex].p;
      const Vec2 nxt = pieces[(i + 1) % m].s;
      const double a0 = angleOf(to - v), a1 = angleOf(nxt - v);
      const double ccw = sweep(a0, a1);
      const double b = ccw <= kPi ? std::tan(ccw / 4) : -std::tan((kTwoPi - ccw) / 4);
      out.vertices.push_back({to, b});
    } else if (!pl.closed && i + 1 == m) {
      out.vertices.push_back({to, 0});
    }
  }
  return out;
}

// Calls f(i, j) for every pair of overlapping boxes a[i], b[j].
template <class F>
void forOverlaps(const std::vector<Box2>& a, const std::vector<Box2>& b, F&& f) {
  auto byX = [](const std::vector<Box2>& v) {
    std::vector<size_t> o(v.size());
    std::iota(o.begin(), o.end(), size_t{0});
    std::sort(o.begin(), o.end(), [&](size_t i, size_t j) { return v[i].min.x < v[j].min.x; });
    return o;
  };
  const auto oa = byX(a), ob = byX(b);
  std::vector<size_t> openA, openB;
  auto meetAll = [](std::vector<size_t>& open, const std::vector<Box2>& boxes, const Box2& box, auto&& hit) {
    std::erase_if(open, [&](size_t i) { return boxes[i].max.x < box.min.x; });
    for (size_t i : open) {
      if (boxes[i].min.y <= box.max.y && boxes[i].max.y >= box.min.y) hit(i);
    }
  };
  for (size_t i = 0, j = 0; i < oa.size() || j < ob.size();) {
    if (j == ob.size() || (i < oa.size() && a[oa[i]].min.x <= b[ob[j]].min.x)) {
      const size_t x = oa[i++];
      meetAll(openB, b, a[x], [&](size_t y) { f(x, y); });
      openA.push_back(x);
    } else {
      const size_t y = ob[j++];
      meetAll(openA, a, b[y], [&](size_t x) { f(x, y); });
      openB.push_back(y);
    }
  }
}

std::vector<Box2> boxesOf(const std::vector<Curve>& curves, double inflate) {
  std::vector<Box2> out;
  for (const Curve& c : curves) out.push_back(bounds(c).inflated(inflate));
  return out;
}

// Does the polyline cross itself (not counting corners and touching ends)?
bool crossesItself(const std::vector<Segment>& segs, double eps) {
  std::vector<Curve> curves;
  for (const auto& s : segs) curves.push_back(s.curve);
  const auto boxes = boxesOf(curves, eps);
  bool crosses = false;
  forOverlaps(boxes, boxes, [&](size_t i, size_t j) {
    if (crosses || i >= j) return;
    for (const Hit& h : intersect(curves[i], curves[j])) {
      auto inside = [&](const Curve& c) { return dist(h.point, start(c)) > eps && dist(h.point, end(c)) > eps; };
      if (inside(curves[i]) && inside(curves[j])) crosses = true;
    }
  });
  return crosses;
}

// A curve of the offset: a segment moved sideways, or the arc round a corner that joins two.
struct OffsetCurve {
  Curve curve;
  bool reversed = false;  // it runs against the curve's own direction
  bool join = false;
  size_t segment = 0;  // the segment, or the one before the corner
  Vec2 centre;         // of a join: the corner
  double away = 0;     // a segment: +1 if the offset is on the left of the curve's direction, -1 right
};

struct OffsetPiece {
  size_t source = 0;  // index of its OffsetCurve
  double f0 = 0, f1 = 1;  // the part of it, in the direction of travel
  Curve curve;
  bool reversed = false;
  Vec2 from, to;
};

double paramAt(const OffsetCurve& c, double f) { return segParam(Segment{c.curve, c.reversed}, f); }

// The curve of an arc or line from `from` to `to`, on the carrier of `c` and in its direction.
Curve between(const Curve& c, bool reversed, Vec2 from, Vec2 to) {
  const auto* a = std::get_if<Arc>(&c);
  if (!a) return reversed ? Line{to, from} : Line{from, to};
  const double a0 = normAngle(angleOf(from - a->c)), a1 = normAngle(angleOf(to - a->c));
  return reversed ? Arc{a->c, a->r, a1, a0} : Arc{a->c, a->r, a0, a1};
}

// The offset: every point of it is |d| from the polyline and none is nearer. The curves of the
// raw offset are cut where they cross anything that is |d| from the polyline; the parts that are
// nearer to it than that go, and the rest is linked up again. Then round corners become sharp
// where there is room.
std::vector<Polyline> cleanOffset(const Polyline& pl, const std::vector<Segment>& segs, double d, double scale) {
  const double eps = scale * 1e-10, off = std::abs(d);
  const size_t n = segs.size();
  // Everything at distance |d|, on both sides; `mine` on the side asked for.
  std::vector<OffsetCurve> all;
  std::vector<size_t> mine;
  for (int side : {1, -1}) {
    const bool wanted = side == (d > 0 ? 1 : -1);
    for (size_t i = 0; i < n; ++i) {
      const auto& s = segs[i];
      const double left = side * (s.reversed ? -off : off);  // of the curve's own direction
      const auto* a = std::get_if<Arc>(&s.curve);
      if (!a || a->r - left > eps) {
        if (wanted) mine.push_back(all.size());
        all.push_back({offset(s.curve, left), s.reversed, false, i, {}, left > 0 ? 1.0 : -1.0});
      }
      if (!pl.closed && i + 1 == n) continue;
      const auto& t = segs[(i + 1) % n];
      const Vec2 in = directionAt(s, 1), out = directionAt(t, 0);
      const double turn = cross(in, out);
      if (std::abs(turn) < 1e-9 && dot(in, out) > 0) continue;  // smooth
      if (turn * side > 1e-9) continue;                         // the inside of the corner
      const Vec2 v = pointAt(s.curve, segParam(s, 1));
      const double a0 = angleOf(perp(in) * side), a1 = angleOf(perp(out) * side);
      // Round the corner: clockwise on the left, counter-clockwise on the right.
      const Arc arc = side > 0 ? Arc{v, off, normAngle(a1), normAngle(a0)} : Arc{v, off, normAngle(a0), normAngle(a1)};
      if (sweep(arc.start, arc.end) * off < eps || sweep(arc.start, arc.end) > kPi + 1e-6) continue;
      if (wanted) mine.push_back(all.size());
      all.push_back({arc, side > 0, true, i, v, 0});
    }
  }
  std::vector<Curve> cutters;
  for (const auto& c : all) cutters.push_back(c.curve);
  if (!pl.closed) {
    cutters.push_back(Circle{pointAt(segs[0].curve, segParam(segs[0], 0)), off});
    cutters.push_back(Circle{pointAt(segs[n - 1].curve, segParam(segs[n - 1], 1)), off});
  }

  // Cut.
  std::vector<Curve> curves;
  for (size_t i : mine) curves.push_back(all[i].curve);
  std::vector<std::vector<double>> cuts(mine.size());
  forOverlaps(boxesOf(curves, eps), boxesOf(cutters, eps), [&](size_t i, size_t j) {
    if (mine[i] == j) return;
    for (const Hit& h : intersect(curves[i], cutters[j])) {
      cuts[i].push_back(segFraction(Segment{curves[i], all[mine[i]].reversed}, h.t1));
    }
  });
  std::vector<OffsetPiece> pieces;
  std::vector<Vec2> middle, further;  // of each piece, and a little further from the polyline
  const double step = scale * 1e-7;
  for (size_t i = 0; i < mine.size(); ++i) {
    const auto& c = all[mine[i]];
    const double len = length(c.curve);
    auto& f = cuts[i];
    f.push_back(1);
    std::sort(f.begin(), f.end());
    double from = 0;
    for (double to : f) {
      if ((to - from) * len < eps) continue;
      if (1 - to != 0 && (1 - to) * len < eps) to = 1;
      const double t = paramAt(c, (from + to) / 2);
      const Vec2 m = pointAt(c.curve, t);
      const Vec2 u = c.join ? unit(m - c.centre) : perp(unit(derivativeAt(c.curve, t))) * c.away;
      pieces.push_back({mine[i], from, to, c.curve, c.reversed, pointAt(c.curve, paramAt(c, from)),
                        pointAt(c.curve, paramAt(c, to))});
      middle.push_back(m);
      further.push_back(m + u * step);
      from = to;
      if (to == 1) break;
    }
  }

  // Keep what isn't nearer to the polyline than |d|. Where two parts of the offset lie on each
  // other (a gap of exactly 2 |d|), going further from one goes nearer to the other: both go.
  std::vector<bool> keep(pieces.size(), true);
  {
    std::vector<Box2> points, near;
    for (Vec2 m : middle) points.push_back({m, m});
    for (const auto& s : segs) near.push_back(bounds(s.curve).inflated(off + eps));
    forOverlaps(points, near, [&](size_t i, size_t j) {
      if (!keep[i]) return;
      const double at = closest(segs[j].curve, middle[i]).distance;
      if (at < off - eps || (at < off + eps && closest(segs[j].curve, further[i]).distance < off - step / 2)) {
        keep[i] = false;
      }
    });
  }
  {
    std::vector<OffsetPiece> kept;
    for (size_t i = 0; i < pieces.size(); ++i) {
      if (keep[i]) kept.push_back(std::move(pieces[i]));
    }
    pieces = std::move(kept);
  }
  const size_t m = pieces.size();

  // Link each piece to the one that starts where it ends.
  constexpr size_t none = SIZE_MAX;
  std::vector<size_t> next(m, none), prev(m, none);
  for (size_t i = 0; i < m; ++i) {
    size_t best = none;
    double gap = scale * 1e-7;
    for (size_t k = 1; k <= m; ++k) {  // the ones that follow it first
      const size_t j = (i + k) % m;
      if (prev[j] != none) continue;
      const double g = dist(pieces[i].to, pieces[j].from);
      if (g < gap) best = j, gap = g;
      if (g < eps) break;
    }
    if (best != none) next[i] = best, prev[best] = i;
  }

  struct Chain {
    std::vector<OffsetPiece> pieces;
    bool closed = false;
  };
  std::vector<Chain> chains;
  std::vector<bool> used(m, false);
  auto walk = [&](size_t first, bool loop) {
    Chain chain;
    chain.closed = loop;
    for (size_t i = first; i != none && !used[i]; i = next[i]) {
      used[i] = true;
      auto& ps = chain.pieces;
      if (!ps.empty() && ps.back().source == pieces[i].source && ps.back().f1 == pieces[i].f0) {
        ps.back().f1 = pieces[i].f1;  // it was cut there for nothing
        ps.back().to = pieces[i].to;
      } else {
        ps.push_back(pieces[i]);
      }
    }
    double len = 0;
    for (const auto& p : chain.pieces) len += dist(p.from, p.to);
    if (len > step) chains.push_back(std::move(chain));
  };
  for (size_t i = 0; i < m; ++i) {
    if (prev[i] == none) walk(i, false);
  }
  for (size_t i = 0; i < m; ++i) {
    if (used[i]) continue;
    // Don't start a loop halfway along a curve.
    size_t first = i;
    for (size_t k = prev[i]; k != i && pieces[k].source == pieces[first].source; k = prev[k]) first = k;
    walk(first, true);
  }

  // Sharp corners: the curves beside a whole round join run on until they meet, if they do so near
  // the corner and nothing is in the way.
  struct Tip {
    size_t chain, at;  // the join
    Vec2 q;
    Curve a, b;  // the two sides
  };
  std::vector<Tip> tips;
  for (size_t ci = 0; ci < chains.size(); ++ci) {
    const auto& ps = chains[ci].pieces;
    const size_t k = ps.size();
    for (size_t i = 0; i < k; ++i) {
      if (!all[ps[i].source].join || ps[i].f0 != 0 || ps[i].f1 != 1 || k < 3) continue;
      if (!chains[ci].closed && (i == 0 || i + 1 == k)) continue;
      const auto &A = ps[(i + k - 1) % k], &B = ps[(i + 1) % k];
      if (all[A.source].join || all[B.source].join || A.f1 != 1 || B.f0 != 0) continue;
      std::optional<Tip> best;
      double bestLen = HUGE_VAL;
      for (Vec2 q : meet(carrierOf(A.curve), carrierOf(B.curve))) {
        if (dist(q, all[ps[i].source].centre) > 10 * off || dist(q, A.to) < eps || dist(q, B.from) < eps) continue;
        const Curve a = between(A.curve, A.reversed, A.to, q), b = between(B.curve, B.reversed, q, B.from);
        // Onwards, not back along the curve or nearly all the way round.
        const Segment sa{a, A.reversed}, sb{b, B.reversed};
        if (dot(directionAt(sa, 0), directionAt(Segment{A.curve, A.reversed}, 1)) <= 0) continue;
        if (dot(directionAt(sb, 1), directionAt(Segment{B.curve, B.reversed}, 0)) <= 0) continue;
        const double len = length(a) + length(b);
        if (len > 40 * off || len >= bestLen) continue;
        bestLen = len;
        best = Tip{ci, i, q, a, b};
      }
      if (best) tips.push_back(*best);
    }
  }
  {
    std::vector<Curve> sides, others;
    std::vector<std::pair<size_t, size_t>> where;
    for (const Tip& t : tips) sides.push_back(t.a), sides.push_back(t.b);
    for (size_t ci = 0; ci < chains.size(); ++ci) {
      for (size_t i = 0; i < chains[ci].pieces.size(); ++i) {
        const auto& p = chains[ci].pieces[i];
        others.push_back(between(p.curve, p.reversed, p.from, p.to));
        where.push_back({ci, i});
      }
    }
    std::vector<bool> ok(tips.size(), true);
    const auto sideBoxes = boxesOf(sides, eps);
    forOverlaps(sideBoxes, boxesOf(others, eps), [&](size_t s, size_t o) {
      const Tip& t = tips[s / 2];
      const auto [ci, i] = where[o];
      const size_t k = chains[ci].pieces.size();
      const bool beside = ci == t.chain && (i == t.at || (i + 1) % k == t.at || (t.at + 1) % k == i);
      if (!ok[s / 2] || beside) return;
      if (!intersect(sides[s], others[o]).empty()) ok[s / 2] = false;
    });
    std::vector<std::pair<size_t, size_t>> clashes;  // (later, earlier)
    forOverlaps(sideBoxes, sideBoxes, [&](size_t s, size_t o) {
      if (s / 2 > o / 2 && !intersect(sides[s], sides[o]).empty()) clashes.push_back({s / 2, o / 2});
    });
    std::sort(clashes.begin(), clashes.end());
    for (const auto& [later, earlier] : clashes) {
      if (ok[earlier]) ok[later] = false;
    }
    for (size_t i = tips.size(); i-- > 0;) {  // backwards: `at` stays right
      if (!ok[i]) continue;
      auto& ps = chains[tips[i].chain].pieces;
      const size_t k = ps.size(), at = tips[i].at;
      ps[(at + k - 1) % k].to = tips[i].q;
      ps[(at + 1) % k].from = tips[i].q;
      ps[at].source = none;
    }
  }

  std::vector<Polyline> out;
  for (const Chain& chain : chains) {
    Polyline o;
    o.closed = chain.closed;
    for (const auto& p : chain.pieces) {
      if (p.source == none) continue;
      const Curve c = between(p.curve, p.reversed, p.from, p.to);
      const auto* a = std::get_if<Arc>(&c);
      o.vertices.push_back({p.from, a ? bulgeOf(*a, p.reversed) : 0.0});
    }
    if (!chain.closed) o.vertices.push_back({chain.pieces.back().to, 0});
    out.push_back(std::move(o));
  }
  return out;
}

}  // namespace

std::vector<Polyline> offset(const Polyline& pl, double d) {
  if (!std::isfinite(d) || d == 0) bad("offset: the distance must be a non-zero number");
  Box2 box;
  for (const auto& s : segments(pl)) box.add(bounds(s.curve));
  if (box.empty()) bad("offset: the polyline has no segments");
  // Near the origin, whatever its coordinates are.
  const Vec2 o = box.centre();
  Polyline near = pl;
  for (Vertex& v : near.vertices) v.p = v.p - o;
  const auto segs = segments(near);
  const double scale = std::max(box.diagonal(), std::abs(d));
  auto out = crossesItself(segs, scale * 1e-9) ? std::vector{offsetWithLoops(near, d)} : cleanOffset(near, segs, d, scale);
  if (out.empty()) bad("the offset distance is too large: nothing would be left");
  for (Polyline& p : out) {
    for (Vertex& v : p.vertices) v.p = v.p + o;
  }
  return out;
}

// ------------------------------------------------------------------ fillet

Fillet fillet(const Curve& a, Vec2 pickA, const Curve& b, Vec2 pickB, double r) {
  if (!std::isfinite(r) || r < 0) bad("fillet: the radius must be >= 0");
  const Carrier ka = carrierOf(a), kb = carrierOf(b);
  if (ka.line && kb.line && std::abs(cross(ka.d, kb.d)) < 1e-12) bad("the lines are parallel");
  // Picks projected onto their curves.
  const Vec2 pa = closest(a, pickA).point, pb = closest(b, pickB).point;
  Fillet out;
  if (r == 0) {
    std::optional<Vec2> x;
    for (Vec2 q : meet(ka, kb)) {
      if (!x || dist(q, pa) + dist(q, pb) < dist(*x, pa) + dist(*x, pb)) x = q;
    }
    if (!x) bad("these curves don't meet");
    out.a = trimTo(a, *x, pa);
    out.b = trimTo(b, *x, pb);
    return out;
  }
  struct Candidate {
    Vec2 c, ta, tb;
    double score;
    bool sided;
  };
  std::optional<Candidate> best;
  for (const Carrier& oa : offsetsOf(ka, r)) {
    for (const Carrier& ob : offsetsOf(kb, r)) {
      for (Vec2 c : meet(oa, ob)) {
        const Vec2 ta = footOn(ka, c), tb = footOn(kb, c);
        // The fillet sits on the side of each curve where the other picked part is.
        const bool sided = sideOf(ka, c) == sideOf(ka, pb) && sideOf(kb, c) == sideOf(kb, pa);
        const Candidate cand{c, ta, tb, dist(ta, pa) + dist(tb, pb), sided};
        if (!best || (cand.sided && !best->sided) || (cand.sided == best->sided && cand.score < best->score)) {
          best = cand;
        }
      }
    }
  }
  if (!best) bad("the radius is too large for these curves");
  out.a = trimAway(a, best->ta, best->tb);
  out.b = trimAway(b, best->tb, best->ta);
  const double a0 = angleOf(best->ta - best->c), a1 = angleOf(best->tb - best->c);
  if (sweep(a0, a1) <= kPi) {
    out.arc = Arc{best->c, r, normAngle(a0), normAngle(a1)};
  } else {
    out.arc = Arc{best->c, r, normAngle(a1), normAngle(a0)};
  }
  return out;
}

namespace {

constexpr const char* kChamferTooLarge = "the distances are too large for this corner";

void checkChamfer(double da, double db) {
  if (!std::isfinite(da) || !std::isfinite(db) || da < 0 || db < 0) bad("the chamfer distances must be >= 0");
}

}  // namespace

Chamfer chamfer(const Line& a, Vec2 pickA, const Line& b, Vec2 pickB, double da, double db) {
  checkChamfer(da, db);
  const auto x = meet(carrierOf(a), carrierOf(b));
  if (x.empty()) bad("the lines are parallel");
  // The part of a line on the pick's side of the corner stays, from `d` away on.
  const auto cut = [&](const Line& l, Vec2 pick, double d) -> std::pair<Line, Vec2> {
    const Vec2 u = unit(l.b - l.a);
    const double at = dot(u, x[0] - l.a), len = dist(l.a, l.b);
    const bool end = std::clamp(dot(u, pick - l.a), 0.0, len) >= at;  // towards b
    const double left = end ? len - at : at;
    if (left - d <= len * 1e-9) bad(kChamferTooLarge);
    const Vec2 p = d == 0 ? x[0] : x[0] + u * (end ? d : -d);
    return {end ? Line{p, l.b} : Line{l.a, p}, p};
  };
  const auto [la, p] = cut(a, pickA, da);
  const auto [lb, q] = cut(b, pickB, db);
  Chamfer out{la, lb, std::nullopt};
  if (da > 0 || db > 0) out.edge = Line{p, q};
  return out;
}

namespace {

// What goes between the two sides of a corner: from p on the first to q on the second.
struct Between {
  Vec2 p, q;
  double bulge = 0;  // of the segment p-q, which isn't there if p == q
};
struct Corner {
  Segment a, b;
  Vec2 at;             // where side a ends
  size_t between = 0;  // sides that are between them now
  bool swapped = false;  // the sides were given against the direction of travel
};

// Where two sides, lengthened as need be, meet nearest to the corner.
Vec2 sharp(const Corner& k) {
  std::optional<Vec2> x;
  for (Vec2 m : meet(carrierOf(k.a.curve), carrierOf(k.b.curve))) {
    if (!x || dist(m, k.at) < dist(*x, k.at)) x = m;
  }
  if (!x) bad("these sides don't meet");
  return *x;
}

template <class Make>
CornerFillet replaceCorner(const Polyline& pl, size_t a, size_t b, const char* tooLarge, Make&& make) {
  const size_t n = segmentCount(pl);
  if (a >= n || b >= n) bad("the polyline has no such side");
  if (a == b) bad("pick two different sides of the polyline");
  // `a` comes first, with as little as possible between them.
  auto gap = [&](size_t from, size_t to) { return pl.closed ? (to + n - from) % n : (to > from ? to - from : n); };
  const bool swapped = gap(b, a) < gap(a, b);
  if (swapped) std::swap(a, b);
  const size_t between = gap(a, b) - 1;
  if (between > 1) bad("pick two sides of the polyline that are next to each other");
  const auto sa = segmentOf(pl, a), sb = segmentOf(pl, b);
  if (!sa || !sb) bad("that side of the polyline has no length");
  // Of both, the ends away from the corner stay.
  const Vec2 from = pointAt(sa->curve, segParam(*sa, 0)), to = pointAt(sb->curve, segParam(*sb, 1));
  const auto [p, q, bulge] = make(Corner{*sa, *sb, pointAt(sa->curve, segParam(*sa, 1)), between, swapped});
  // The sides keep their directions, so what is left of each must run the way it did.
  const Curve ca = geom2d::between(sa->curve, sa->reversed, from, p);
  const Curve cb = geom2d::between(sb->curve, sb->reversed, q, to);
  auto shrunk = [&](const Curve& now, const Segment& was) {
    if (const auto* l = std::get_if<Line>(&now)) {
      const auto& w = std::get<Line>(was.curve);
      return dot(l->b - l->a, w.b - w.a) > 0 && dist(l->a, l->b) > 1e-9 * dist(w.a, w.b);
    }
    const double before = length(was.curve), after = length(now);
    return after > 1e-9 * before && (between == 1 ? after < 2 * before : after < before * (1 + 1e-9));
  };
  if (!shrunk(ca, *sa) || !shrunk(cb, *sb)) bad(tooLarge);
  if (bulge != 0) {
    // Smooth at both ends: else the arc is on another corner of the two carriers.
    const auto arc = segments(Polyline{{{p, bulge}, {q, 0}}, false});
    if (arc.empty() || dot(directionAt(Segment{ca, sa->reversed}, 1), directionAt(arc[0], 0)) < 0 ||
        dot(directionAt(arc[0], 1), directionAt(Segment{cb, sb->reversed}, 0)) < 0) {
      bad(tooLarge);
    }
  }
  auto bulgeFor = [](const Curve& c, const Segment& was) {
    const auto* arc = std::get_if<Arc>(&c);
    return arc ? bulgeOf(*arc, was.reversed) : 0.0;
  };
  CornerFillet out{pl, {}, a, b, 0};
  auto& v = out.polyline.vertices;
  const size_t size = v.size();
  std::vector<Vertex> fresh{{p, bulge}};
  if (!(p == q)) fresh.push_back({q, 0});
  fresh.back().bulge = bulgeFor(cb, *sb);
  v[a].bulge = bulgeFor(ca, *sa);
  // The new ones go where the first old one was; going round the seam, that can be the start.
  std::vector<Vertex> list;
  for (size_t i = 0; i < size; ++i) {
    const size_t past = (i + size - (a + 1) % size) % size;
    if (past == 0) {
      list.insert(list.end(), fresh.begin(), fresh.end());
      out.bNow = list.size() - 1;
    }
    out.vertexNow.push_back(past > between ? std::optional(list.size()) : std::nullopt);
    if (past > between) list.push_back(v[i]);
  }
  v = std::move(list);
  return out;
}

}  // namespace

CornerFillet filletCorner(const Polyline& pl, size_t a, size_t b, double r) {
  return replaceCorner(pl, a, b, "the radius is too large for this corner", [&](const Corner& k) -> Between {
    if (r == 0) {
      if (k.between == 0) bad("this corner is sharp already: set a radius first");
      const Vec2 x = sharp(k);
      return {x, x, 0};
    }
    const auto f = fillet(k.a.curve, pointAt(k.a.curve, segParam(k.a, 0.5)), k.b.curve,
                          pointAt(k.b.curve, segParam(k.b, 0.5)), r);
    const Vec2 s = start(*f.arc), e = end(*f.arc);
    // The arc leaves side a in the direction that a runs in.
    auto on = [&](const Segment& side, Vec2 v) { return dist(footOn(carrierOf(side.curve), v), v); };
    const bool forwards = on(k.a, s) + on(k.b, e) <= on(k.a, e) + on(k.b, s);
    return {forwards ? s : e, forwards ? e : s, bulgeOf(*f.arc, !forwards)};
  });
}

CornerFillet chamferCorner(const Polyline& pl, size_t a, size_t b, double da, double db) {
  checkChamfer(da, db);
  return replaceCorner(pl, a, b, kChamferTooLarge, [&](const Corner& k) -> Between {
    if (!std::holds_alternative<Line>(k.a.curve) || !std::holds_alternative<Line>(k.b.curve)) {
      bad("chamfer works between straight sides");
    }
    if (da == 0 && db == 0 && k.between == 0) bad("this corner is sharp already: set a distance first");
    const Vec2 x = sharp(k);
    return {x - directionAt(k.a, 1) * (k.swapped ? db : da), x + directionAt(k.b, 0) * (k.swapped ? da : db), 0};
  });
}

namespace {

// `corner(polyline, side before, side after)` on all sharp corners where it fits.
template <class F>
AllCorners eachCorner(const Polyline& pl, F&& corner) {
  const size_t size = pl.vertices.size(), sides = segmentCount(pl);
  if (size > 10000) bad("this polyline has too many corners to change at once");
  AllCorners out{pl, {}, {}};
  for (size_t i = 0; i < size; ++i) {
    out.vertexNow.push_back(i);
    out.sideNow.push_back(i);
  }
  // From the last corner back, so that going on finds the ones before where they were.
  for (size_t b = sides; b-- > (pl.closed ? 0 : 1);) {
    const size_t before = b == 0 ? sides - 1 : b - 1;
    if (before == b) break;
    const auto a1 = out.sideNow[before], b1 = out.sideNow[b];
    if (!a1 || !b1) continue;
    const auto sa = segmentOf(out.polyline, *a1), sb = segmentOf(out.polyline, *b1);
    if (!sa || !sb) continue;
    const Vec2 u = directionAt(*sa, 1), v = directionAt(*sb, 0);
    if (dot(u, v) > 0 && std::abs(cross(u, v)) < 1e-6 * norm(u) * norm(v)) continue;  // smooth
    CornerFillet f;
    try {
      f = corner(out.polyline, *a1, *b1);
    } catch (const Error&) {
      ++out.left;
      continue;
    }
    for (auto& now : out.vertexNow) now = now ? f.vertexNow[*now] : now;
    for (auto& now : out.sideNow) now = !now ? now : *now == f.b ? std::optional(f.bNow) : f.vertexNow[*now];
    out.polyline = std::move(f.polyline);
    ++out.rounded;
  }
  return out;
}

}  // namespace

AllCorners filletCorners(const Polyline& pl, double r) {
  if (!std::isfinite(r) || !(r > 0)) bad("the fillet radius must be > 0");
  return eachCorner(pl, [r](const Polyline& p, size_t a, size_t b) { return filletCorner(p, a, b, r); });
}

AllCorners chamferCorners(const Polyline& pl, double da, double db) {
  checkChamfer(da, db);
  if (da == 0 && db == 0) bad("set a distance first");
  return eachCorner(pl, [=](const Polyline& p, size_t a, size_t b) { return chamferCorner(p, a, b, da, db); });
}

// ------------------------------------------------------------------ break

std::vector<Curve> breakAt(const Curve& c, Vec2 first, Vec2 second) {
  const Range r = range(c);
  const double eps = paramTol(c);
  double a = closest(c, first).t, b = closest(c, second).t;
  if (closed(c)) {
    const double per = period(c);
    double gone = std::fmod(b - a, per);
    if (gone < 0) gone += per;
    if (gone <= eps || gone >= per - eps) bad("a closed curve needs two points to break it between");
    // Round shapes lose what is counter-clockwise from the first point; a spline the shorter way.
    if (std::holds_alternative<Spline>(c) && gone > per / 2) {
      std::swap(a, b);
      gone = per - gone;
    }
    return wayRound(c, a + gone, a + per);
  }
  if (a > b) std::swap(a, b);
  std::vector<Curve> out;
  if (a > r.t0 + eps) out.push_back(subcurve(c, r.t0, a));
  if (b < r.t1 - eps) out.push_back(subcurve(c, b, r.t1));
  if (out.empty()) bad("nothing would be left of it: erase it instead");
  if (out.size() == 1 && b - a <= eps) bad("that is its end: there is nothing to break there");
  return out;
}

std::vector<Polyline> breakAt(const Polyline& pl, Vec2 first, Vec2 second) {
  const size_t n = segmentCount(pl);
  if (n == 0) bad("break: the polyline has no sides");
  const double total = static_cast<double>(n), eps = 1e-9;
  double a = closestParam(pl, first), b = closestParam(pl, second);
  if (a > b) std::swap(a, b);
  const bool one = b - a <= eps || (pl.closed && total - (b - a) <= eps);
  if (pl.closed) {
    if (one) return {subpolyline(pl, a, a + total)};  // it opens there
    // The shorter way round goes.
    const auto length = [](const Polyline& part) {
      double sum = 0;
      for (const Segment& s : segments(part)) sum += geom2d::length(s.curve);
      return sum;
    };
    const double inside = length(subpolyline(pl, a, b)), outside = length(subpolyline(pl, b, a + total));
    return {inside <= outside ? subpolyline(pl, b, a + total) : subpolyline(pl, a, b)};
  }
  std::vector<Polyline> out;
  if (a > eps) out.push_back(subpolyline(pl, 0, a));
  if (b < total - eps) out.push_back(subpolyline(pl, b, total));
  if (out.empty()) bad("nothing would be left of it: erase it instead");
  if (out.size() == 1 && one) bad("that is its end: there is nothing to break there");
  return out;
}

// ------------------------------------------------------------------ join

namespace {

// The angles from the start of the first of these sweeps round to the end of the last, leaving out the
// largest gap between them (of equal ones the last, going round from the first sweep). nullopt: they
// close the circle.
std::optional<std::pair<double, double>> around(std::vector<std::pair<double, double>> sweeps) {  // start, sweep
  const double zero = sweeps.at(0).first;
  for (auto& [s, _] : sweeps) {
    s = normAngle(s - zero);
    if (s > kTwoPi - 1e-9) s = 0;
  }
  for (size_t i = 0, n = sweeps.size(); i < n; ++i) {  // past the start again
    if (const double over = sweeps[i].first + sweeps[i].second - kTwoPi; over > 0) sweeps.emplace_back(0, over);
  }
  std::sort(sweeps.begin(), sweeps.end());
  double reach = 0, gap = 1e-9, from = 0, to = 0;
  bool open = false;
  for (const auto& [s, w] : sweeps) {
    if (s - reach > gap) open = true, gap = s - reach, from = s, to = reach + kTwoPi;
    reach = std::max(reach, s + w);
  }
  if (kTwoPi - reach > gap - 1e-9 && kTwoPi - reach > 1e-9) open = true, from = 0, to = reach;
  if (!open) return std::nullopt;
  return std::pair{zero + from, to - from};
}

}  // namespace

std::optional<Curve> joinInLine(const std::vector<Curve>& curves) {
  if (curves.size() < 2) return std::nullopt;
  Box2 box;
  for (const Curve& c : curves) box.add(bounds(c));
  const double tol = 1e-6 + box.diagonal() * 1e-9;
  if (const auto* l = std::get_if<Line>(&curves[0])) {
    const Vec2 u = unit(l->b - l->a);
    double lo = 0, hi = dist(l->a, l->b);
    Vec2 a = l->a, b = l->b;
    for (const Curve& c : curves) {
      const auto* k = std::get_if<Line>(&c);
      if (!k) return std::nullopt;
      for (Vec2 p : {k->a, k->b}) {
        if (std::abs(cross(u, p - l->a)) > tol) return std::nullopt;
        const double s = dot(u, p - l->a);
        if (s < lo) lo = s, a = p;
        if (s > hi) hi = s, b = p;
      }
    }
    return Line{a, b};
  }
  std::vector<std::pair<double, double>> sweeps;
  if (const auto* first = std::get_if<Arc>(&curves[0])) {
    for (const Curve& c : curves) {
      const auto* k = std::get_if<Arc>(&c);
      if (!k || dist(k->c, first->c) > tol || std::abs(k->r - first->r) > tol) return std::nullopt;
      sweeps.emplace_back(k->start, sweep(k->start, k->end));
    }
    const auto all = around(std::move(sweeps));
    if (!all) return Circle{first->c, first->r};
    return Arc{first->c, first->r, normAngle(all->first), normAngle(all->first + all->second)};
  }
  if (const auto* first = std::get_if<Ellipse>(&curves[0])) {
    for (const Curve& c : curves) {
      const auto* k = std::get_if<Ellipse>(&c);
      if (!k || closed(c) || dist(k->c, first->c) > tol) return std::nullopt;
      const bool turned = dot(k->major, first->major) < 0;  // the same one, measured from its other end
      if (dist(turned ? -k->major : k->major, first->major) > tol) return std::nullopt;
      if (std::abs(k->ratio - first->ratio) * norm(first->major) > tol) return std::nullopt;
      sweeps.emplace_back(k->t0 + (turned ? kPi : 0), k->t1 - k->t0);
    }
    Ellipse out = *first;
    const auto all = around(std::move(sweeps));
    out.t0 = all ? normAngle(all->first) : 0;
    out.t1 = out.t0 + (all ? all->second : kTwoPi);
    return out;
  }
  return std::nullopt;
}

std::vector<Chain> joinTouching(const std::vector<Polyline>& pieces) {
  struct End {
    Vec2 p;
    size_t piece;
    bool last;
  };
  Box2 box;
  std::vector<End> ends;
  for (size_t i = 0; i < pieces.size(); ++i) {
    const auto& v = pieces[i].vertices;
    for (const auto& q : v) box.add(q.p);
    if (pieces[i].closed || v.size() < 2 || v.size() > 1'000'000) continue;
    ends.push_back({v.front().p, i, false});
    ends.push_back({v.back().p, i, true});
  }
  const double tol = 1e-6 + std::max({std::abs(box.min.x), std::abs(box.min.y), std::abs(box.max.x), std::abs(box.max.y)}) * 1e-12;
  std::stable_sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.p.x < b.p.x; });
  std::vector<bool> used(pieces.size());
  // An end that is free, at p; of several the one of the piece that was given first.
  const auto at = [&](Vec2 p) -> const End* {
    const End* best = nullptr;
    auto it = std::lower_bound(ends.begin(), ends.end(), p.x - tol, [](const End& e, double x) { return e.p.x < x; });
    for (; it != ends.end() && it->p.x <= p.x + tol; ++it) {
      if (!used[it->piece] && dist(it->p, p) <= tol && (!best || it->piece < best->piece)) best = &*it;
    }
    return best;
  };
  std::vector<Chain> out;
  for (size_t first = 0; first < pieces.size(); ++first) {
    if (used[first] || pieces[first].closed || pieces[first].vertices.size() < 2) continue;
    used[first] = true;
    std::deque<ChainLink> links{{first, false}};
    const auto tail = [&] { const auto& v = pieces[links.back().piece].vertices; return links.back().reversed ? v.front().p : v.back().p; };
    const auto head = [&] { const auto& v = pieces[links.front().piece].vertices; return links.front().reversed ? v.back().p : v.front().p; };
    while (dist(head(), tail()) > tol || links.size() == 1) {
      const End* e = at(tail());
      if (!e) break;
      used[e->piece] = true;
      links.push_back({e->piece, e->last});
    }
    while (dist(head(), tail()) > tol) {
      const End* e = at(head());
      if (!e) break;
      used[e->piece] = true;
      links.push_front({e->piece, !e->last});
    }
    if (links.size() < 2) continue;
    Chain chain;
    auto& v = chain.polyline.vertices;
    for (ChainLink link : links) {
      const auto& from = pieces[link.piece].vertices;
      const size_t n = from.size();
      if (!v.empty()) v.pop_back();  // its first point is there already
      link.at = v.size();
      for (size_t i = 0; i < n; ++i) {
        if (!link.reversed) {
          v.push_back({from[i].p, i + 1 < n ? from[i].bulge : 0});
        } else {
          v.push_back({from[n - 1 - i].p, i + 1 < n ? -from[n - 2 - i].bulge : 0});
        }
      }
      chain.links.push_back(link);
    }
    if (dist(v.front().p, v.back().p) <= tol) {
      // There and back again along one line isn't a shape.
      if (v.size() == 3 && v[0].bulge == 0 && v[1].bulge == 0) {
        for (size_t i = 1; i < chain.links.size(); ++i) used[chain.links[i].piece] = false;
        continue;
      }
      v.pop_back();
      chain.polyline.closed = true;
    }
    out.push_back(std::move(chain));
  }
  return out;
}

}  // namespace aiocad::geom2d
