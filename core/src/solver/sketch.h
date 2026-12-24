// SPDX-License-Identifier: GPL-3.0-or-later
// The 2D constraint solver (ADR-008): PlaneGCS behind an interface that knows nothing about
// documents or about PlaneGCS's types. A Sketch is points, curves on those points, and rules.
//
// How it solves (docs/plans/M4.md):
//  - coincident points, horizontal and vertical pairs and equal radii share unknowns;
//  - only what can move does: rules that already hold decide which values are still free, and the
//    rest stays exactly where it is;
//  - every result is checked against our own residuals and against flipped (mirror image)
//    solutions; a large change is repeated in small steps when needed.
//
// All functions are pure (no shared state) and safe on any thread.
#pragma once

#include <functional>
#include <initializer_list>
#include <memory>
#include <vector>

#include "geom2d/geom2d.h"

namespace aiocad::solver {

using geom2d::Vec2;

struct SketchPoint {
  Vec2 at;
  bool fixed = false;  // never moves (a locked layer)
};

enum class CurveKind { Line, Circle, Arc, Ellipse };

// Points are indices into Sketch::points; -1: none.
struct SketchCurve {
  CurveKind kind = CurveKind::Line;
  int a = -1, b = -1;  // Line: its ends. Arc: start and end, CCW. Ellipse: ends of an elliptical arc, or -1
  int centre = -1;     // Circle, Arc, Ellipse
  int focus = -1;      // Ellipse: a focus, on the major axis on the positive side
  double radius = 0;   // Circle, Arc; Ellipse: the minor radius
  bool fixed = false;  // the radius never changes
};

enum class Rule {
  Coincident,     // p0, p1 (two centres: concentric)
  PointOnCurve,   // p0 on c0 (lines are infinite, arcs full circles)
  Horizontal,     // p0, p1
  Vertical,       // p0, p1
  Parallel,       // c0, c1 (lines)
  Perpendicular,  // c0, c1 (lines)
  Tangent,        // c0, c1 (any two curves except two lines)
  Equal,          // c0, c1: two lines' lengths, two radii, or two ellipses' axes
  SymmetricLine,  // p0, p1 about the line c0
  SymmetricPoint, // p0, p1 about p2
  Midpoint,       // p0 is the middle of the line c0
  FixPoint,       // p0 stays where it is
  FixRadius,      // the radius of c0 stays as it is
  Distance,       // p0 to p1 = value
  DistanceX,      // |x1 - x0| = value, keeping its direction
  DistanceY,      // |y1 - y0| = value, keeping its direction
  DistanceLine,   // p0 to the line c0 = value, staying on its side
  Angle,          // between the directions of c0 and c1 = value radians (0 < value <= pi)
  Radius,         // c0 = value
};

// A few point or curve indices; the ones not given are -1.
template <int N>
struct Indices {
  int v[N];
  constexpr Indices(std::initializer_list<int> given = {}) {
    int i = 0;
    for (int x : given) {
      if (i < N) v[i++] = x;
    }
    while (i < N) v[i++] = -1;
  }
  constexpr int& operator[](size_t i) { return v[i]; }
  constexpr int operator[](size_t i) const { return v[i]; }
  constexpr const int* begin() const { return v; }
  constexpr const int* end() const { return v + N; }
};

struct SketchRule {
  Rule rule = Rule::Coincident;
  Indices<3> p;
  Indices<2> c;
  bool reversed[2] = {false, false};  // Angle: use the line's direction backwards
  double value = 0;                   // mm or radians
};

struct Sketch {
  std::vector<SketchPoint> points;
  std::vector<SketchCurve> curves;
  std::vector<SketchRule> rules;
};

// Where the user wants something to be. It is met as closely as the rules allow.
struct Targets {
  struct P {
    int point;
    Vec2 at;
  };
  struct R {
    int curve;
    double radius;
  };
  std::vector<P> points;
  std::vector<R> radii;
  bool empty() const { return points.empty() && radii.empty(); }
};

enum class Status {
  Solved,
  Conflict,   // no solution near here: `conflicts` names rules that contradict each other
  Flipped,    // the only solution found is a mirror image or collapses a shape
  Cancelled,
};

struct Solution {
  Status status = Status::Solved;
  std::vector<Vec2> points;    // one per sketch point
  std::vector<double> radii;   // one per curve (0 for lines)
  std::vector<int> conflicts;  // rule indices, ascending
};

using CancelFn = std::function<bool()>;

// How far a rule is from holding: mm for lengths and positions, radians for directions.
double residual(const Sketch& s, const SketchRule& r);
// Does every rule (and every arc's ends) hold, within what drawing accuracy needs?
bool holds(const Sketch& s, const SketchRule& r);
bool holds(const Sketch& s);
// Every index and value makes sense, and every rule suits its geometry. The functions here rely on it (`solve` and
// `analyse` check it themselves). Throws Error(InvalidArgument).
void validate(const Sketch& s);

// Moves the geometry so that every rule holds, starting from where it is and changing as little
// as needed. Unknown indices or invalid values throw Error(InvalidArgument).
Solution solve(const Sketch& s, const Targets& targets = {}, const CancelFn& cancelled = {});

struct Analysis {
  int dof = 0;                       // degrees of freedom left
  std::vector<char> freeX, freeY;    // per point: can it still move in x or y?
  std::vector<char> freeRadius;      // per curve
  struct Redundant {
    int rule;
    std::vector<int> impliedBy;      // rules that already make it hold
  };
  std::vector<Redundant> redundant;  // later rules are named rather than earlier ones
};
// What is still free, and which rules say nothing new. The rules must hold (see solve).
Analysis analyse(const Sketch& s, const CancelFn& cancelled = {});

// Dragging: prepared once, then solved per frame for new targets on the same points and radii.
class Drag {
 public:
  // `grips` names the points and radii that will be dragged (their values here don't matter).
  Drag(Sketch s, const Targets& grips, const CancelFn& cancelled = {});
  ~Drag();
  Drag(Drag&&) noexcept;
  Drag& operator=(Drag&&) noexcept;
  // The nearest configuration to `targets`. If none is found, the last good one is returned.
  const Solution& move(const Targets& targets);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace aiocad::solver
