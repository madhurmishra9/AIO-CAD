// SPDX-License-Identifier: GPL-3.0-or-later
// 2D geometry kernel for drafting (ADR-017): curves in the XY plane, in millimetres; angles and
// curve parameters in radians. Plain C++ (no OCCT), so the model, DXF and fuzz builds use it too;
// tests check it against OCCT's Geom2d.
#pragma once

#include <cmath>
#include <optional>
#include <variant>
#include <vector>

namespace aiocad::geom2d {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2 * kPi;

struct Vec2 {
  double x = 0, y = 0;
  constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
  constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
  constexpr Vec2 operator*(double s) const { return {x * s, y * s}; }
  constexpr Vec2 operator/(double s) const { return {x / s, y / s}; }
  constexpr Vec2 operator-() const { return {-x, -y}; }
  constexpr bool operator==(const Vec2&) const = default;
};

constexpr double dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
constexpr double cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline double norm(Vec2 a) { return std::hypot(a.x, a.y); }
inline double dist(Vec2 a, Vec2 b) { return norm(a - b); }
constexpr Vec2 perp(Vec2 a) { return {-a.y, a.x}; }  // rotated +90°
inline Vec2 unit(Vec2 a) {
  const double n = norm(a);
  return n > 0 ? a / n : Vec2{};
}
inline Vec2 polar(double angle, double r = 1) { return {r * std::cos(angle), r * std::sin(angle)}; }
inline double angleOf(Vec2 a) { return std::atan2(a.y, a.x); }
// Angle normalised into [0, 2π).
double normAngle(double a);
// CCW sweep from a0 to a1 in (0, 2π]: equal angles mean a full turn.
double sweep(double a0, double a1);

struct Box2 {
  Vec2 min{HUGE_VAL, HUGE_VAL};
  Vec2 max{-HUGE_VAL, -HUGE_VAL};
  bool empty() const { return min.x > max.x; }
  void add(Vec2 p);
  void add(const Box2& b);
  Box2 inflated(double d) const { return empty() ? *this : Box2{min - Vec2{d, d}, max + Vec2{d, d}}; }
  bool overlaps(const Box2& b) const;
  bool contains(Vec2 p) const;
  Vec2 centre() const { return (min + max) * 0.5; }
  double diagonal() const { return empty() ? 0 : dist(min, max); }
};

// ---------------------------------------------------------------- curves
// Parameters: Line [0, 1]; Circle [0, 2π] from +X; Arc [0, sweep] (angle - start);
// Ellipse [t0, t0 + sweep] (eccentric anomaly, DXF); Spline [knots[p], knots[n]].

struct Line {
  Vec2 a, b;
};
struct Circle {
  Vec2 c;
  double r = 0;
};
// CCW from start to end (DXF convention); start == end is not allowed (use Circle).
struct Arc {
  Vec2 c;
  double r = 0;
  double start = 0, end = 0;
};
// c + major·cos t + minor·sin t, minor = ratio·perp(major), 0 < ratio <= 1, CCW from t0 to t1
// (t0 == t1, or 0 and 2π: the full ellipse).
struct Ellipse {
  Vec2 c;
  Vec2 major{1, 0};
  double ratio = 1;
  double t0 = 0, t1 = kTwoPi;
  Vec2 minor() const { return perp(major) * ratio; }
};
// NURBS: weights empty = non-rational; knots.size() == poles.size() + degree + 1 (clamped or
// not; DXF writes both).
struct Spline {
  int degree = 3;
  std::vector<Vec2> poles;
  std::vector<double> weights;
  std::vector<double> knots;
};

using Curve = std::variant<Line, Circle, Arc, Ellipse, Spline>;

// Throws Error(InvalidArgument) for degenerate curves (zero length, zero radius, bad knots...).
void validate(const Curve& c);

struct Range {
  double t0 = 0, t1 = 1;
};
Range range(const Curve& c);
bool closed(const Curve& c);
Vec2 pointAt(const Curve& c, double t);
Vec2 derivativeAt(const Curve& c, double t);  // dC/dt
inline Vec2 start(const Curve& c) { return pointAt(c, range(c).t0); }
inline Vec2 end(const Curve& c) { return pointAt(c, range(c).t1); }
Vec2 midpoint(const Curve& c);  // by arc length for lines, arcs and circles; by parameter otherwise
Box2 bounds(const Curve& c);    // tight for lines, circles, arcs and ellipses; spline: control hull
double length(const Curve& c);

// Points along the curve, ends included, with chord error <= tolerance (and at most maxPoints).
std::vector<Vec2> tessellate(const Curve& c, double tolerance, size_t maxPoints = 200000);

struct Closest {
  double t = 0;
  Vec2 point;
  double distance = 0;
};
Closest closest(const Curve& c, Vec2 p);

struct Hit {
  Vec2 point;
  double t1 = 0, t2 = 0;  // parameters on the first and second curve
};
// Intersections of two curves within their ranges; analytic for lines, circles and arcs.
std::vector<Hit> intersect(const Curve& a, const Curve& b, double tolerance = 1e-9);

// Points on `c` where the tangent passes through `from` (tangent snaps); circles, arcs, ellipses.
std::vector<Vec2> tangentPoints(const Curve& c, Vec2 from);
// Foot points of perpendiculars from `from` onto `c` (perpendicular snaps), within range.
std::vector<Vec2> perpendicularPoints(const Curve& c, Vec2 from);

// ---------------------------------------------------------------- transforms
// x' = a·x + b·y + tx; y' = c·x + d·y + ty.
struct Affine {
  double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
  static Affine translate(Vec2 v) { return {1, 0, 0, 1, v.x, v.y}; }
  static Affine rotate(double angle, Vec2 about = {});
  static Affine scale(double sx, double sy, Vec2 about = {});
  static Affine mirror(Vec2 p, Vec2 q);  // about the line through p and q
  Vec2 apply(Vec2 p) const { return {a * p.x + b * p.y + tx, c * p.x + d * p.y + ty}; }
  Vec2 applyVector(Vec2 v) const { return {a * v.x + b * v.y, c * v.x + d * v.y}; }
  Affine then(const Affine& next) const;  // this, then next
  double det() const { return a * d - b * c; }
  // A similarity (rotation, uniform scale, translation, optionally mirrored): circles stay circles.
  bool similarity(double tol = 1e-12) const;
  double scaleFactor() const { return std::sqrt(std::abs(det())); }
};

// The transformed curve. Circles and arcs become ellipses under a non-similarity.
Curve transform(const Curve& c, const Affine& m);

// ---------------------------------------------------------------- polylines
struct Vertex {
  Vec2 p;
  double bulge = 0;  // tan(included angle / 4) of the segment to the next vertex; > 0 is CCW
};
struct Polyline {
  std::vector<Vertex> vertices;
  bool closed = false;
};

struct Segment {
  Curve curve;          // Line or Arc
  bool reversed = false;  // an Arc that runs clockwise from vertex i to i+1
};
// The segments of a polyline, in order (zero-length segments skipped).
std::vector<Segment> segments(const Polyline& pl);
// Bulge of an arc segment running from `from` to `to` around `arc` (CCW: positive).
double bulgeOf(const Arc& arc, bool reversed);
// A polyline transformed. Throws Error(InvalidArgument) if it has arcs and `m` isn't a similarity.
Polyline transform(const Polyline& pl, const Affine& m);

}  // namespace aiocad::geom2d
