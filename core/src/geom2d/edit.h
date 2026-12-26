// SPDX-License-Identifier: GPL-3.0-or-later
// 2D edit algorithms (ADR-017): pieces of curves, trim, extend, offset and fillet. Pure functions
// on kernel curves; the document layer (document/edit.h) turns them into transactions.
//
// Picks: a point the user tapped near a curve. It selects which piece to remove (trim), which end
// to extend, which side to offset to and which parts to keep (fillet).
#pragma once

#include <optional>
#include <utility>
#include <vector>

#include "geom2d/geom2d.h"

namespace aiocad::geom2d {

// ---------------------------------------------------------------- pieces
// The part of `c` between parameters t0 < t1 (within its range; for closed curves t1 may pass the
// seam, up to t0 + period). Circle → Arc; full ellipse → elliptical arc; spline → spline (knot
// insertion; a closed spline's piece across its seam isn't one spline: throws).
Curve subcurve(const Curve& c, double t0, double t1);
// A spline split at u (strictly inside its range).
std::pair<Spline, Spline> split(const Spline& s, double u);

// Polyline parameter: segment index + fraction along it (0 .. segments().size()).
Vec2 pointAt(const Polyline& pl, double s);
double closestParam(const Polyline& pl, Vec2 p);
// The part of a polyline between s0 < s1 (closed: s1 may pass the seam, up to s0 + segment count).
Polyline subpolyline(const Polyline& pl, double s0, double s1);

// ---------------------------------------------------------------- trim
// What remains of `c` once the piece under `pick` is cut away. Cutting points are the
// intersections with `cutters`; the piece runs between the cutting points (or ends) around the
// pick. Empty: nothing remains (no cutter crosses the picked piece's whole curve).
std::vector<Curve> trim(const Curve& c, const std::vector<Curve>& cutters, Vec2 pick);
std::vector<Polyline> trim(const Polyline& pl, const std::vector<Curve>& cutters, Vec2 pick);

// ---------------------------------------------------------------- extend
// `c` with the end nearest `pick` lengthened to the first boundary it reaches (lines along their
// direction, arcs and elliptical arcs around their carrier). nullopt: no boundary in reach.
// Splines go straight on along the end's tangent. Throws Error(InvalidArgument) for closed curves.
std::optional<Curve> extend(const Curve& c, const std::vector<Curve>& boundaries, Vec2 pick);
// The same at one end of an open polyline (its first or last segment).
std::optional<Polyline> extend(const Polyline& pl, const std::vector<Curve>& boundaries, Vec2 pick);

// ---------------------------------------------------------------- offset
// +1 if `pick` is left of `c`'s direction of travel at the closest point, else -1.
int offsetSide(const Curve& c, Vec2 pick);
int offsetSide(const Polyline& pl, Vec2 pick);
// `c` offset by `distance` (> 0: to the left of its direction of travel; a circle's or arc's left
// is its inside). Lines, circles and arcs are exact; ellipses and splines become cubic splines
// within `tolerance`. Throws Error(InvalidArgument) if the offset collapses (radius <= 0).
Curve offset(const Curve& c, double distance, double tolerance = 1e-3);
// The polyline at `distance`; corners are sharp where the offset segments meet, else round. The
// parts of it that would come nearer to `pl` than the distance are left out, so it can come apart
// into several, in order along `pl`. A polyline that crosses itself is offset in one piece, loops
// and all. Arcs stay arcs. Throws Error(InvalidArgument) if nothing is left.
std::vector<Polyline> offset(const Polyline& pl, double distance);

// Global cubic interpolation through points (chord-length parameters, averaged knots).
Spline interpolate(const std::vector<Vec2>& points, int degree = 3);

// ---------------------------------------------------------------- fillet
struct Fillet {
  std::optional<Curve> a, b;  // the trimmed or extended curves; nullopt: unchanged (circles)
  std::optional<Arc> arc;     // nullopt for radius 0 (a sharp corner)
};
// A fillet of radius r >= 0 between two lines, arcs or circles. The picks choose the parts that
// stay. Throws Error(InvalidArgument) for parallel lines, other curve types and radii that don't fit.
Fillet fillet(const Curve& a, Vec2 pickA, const Curve& b, Vec2 pickB, double r);

// A polyline with the corner between its segments `a` and `b` (numbered by their first vertex)
// rounded with radius r, or sharp for r = 0. They are next to each other, or have one segment
// between them, which goes (so an existing fillet or chamfer can be changed).
struct CornerFillet {
  Polyline polyline;
  // Where each old vertex is now (nullopt: it went), and where the second side starts.
  std::vector<std::optional<size_t>> vertexNow;
  size_t a = 0, b = 0;  // the sides, in travel order, by their old numbers
  size_t bNow = 0;
};
CornerFillet filletCorner(const Polyline& pl, size_t a, size_t b, double r);

// All sharp corners rounded with radius r > 0, but for those where it doesn't fit. Sides that go
// over into each other smoothly aren't corners.
struct AllCorners {
  Polyline polyline;
  // Where each old vertex and each old side is now (nullopt: it went), sides by their first vertex.
  std::vector<std::optional<size_t>> vertexNow, sideNow;
  size_t rounded = 0, left = 0;
};
AllCorners filletCorners(const Polyline& pl, double r);

// ---------------------------------------------------------------- chamfer
struct Chamfer {
  Line a, b;                 // trimmed or lengthened
  std::optional<Line> edge;  // from a to b; nullopt if both distances are 0 (a sharp corner)
};
// Cuts the corner of two lines, `da` away from it on `a` and `db` on `b`. The picks choose the parts
// that stay. Throws Error(InvalidArgument) for parallel lines and distances that don't fit.
Chamfer chamfer(const Line& a, Vec2 pickA, const Line& b, Vec2 pickB, double da, double db);
// The same for the corner between two straight sides of a polyline, as filletCorner. `da` is on side `a`.
CornerFillet chamferCorner(const Polyline& pl, size_t a, size_t b, double da, double db);
// All sharp corners between straight sides where it fits: `da` before the corner, `db` after it.
AllCorners chamferCorners(const Polyline& pl, double da, double db);

// ---------------------------------------------------------------- break
// What is left without the piece between the places nearest to two points; at one place, the curve in
// two. Circles and ellipses lose what is counter-clockwise from the first, closed splines and
// polylines the shorter way round. A closed polyline opens at one place; other closed curves need two.
// Throws Error(InvalidArgument) if nothing would be left, or nothing would change.
std::vector<Curve> breakAt(const Curve& c, Vec2 first, Vec2 second);
std::vector<Polyline> breakAt(const Polyline& pl, Vec2 first, Vec2 second);

// ---------------------------------------------------------------- join
// Lines in line, arcs of one circle or arcs of one ellipse as one curve, gaps between them closed. Round
// the largest gap stays open; a circle or an ellipse if there is none. nullopt: they aren't such curves.
std::optional<Curve> joinInLine(const std::vector<Curve>& curves);

// Pieces joined end to end.
struct ChainLink {
  size_t piece = 0;
  bool reversed = false;
  size_t at = 0;  // the vertex its first point is, in the chain's direction
};
struct Chain {
  Polyline polyline;  // runs as its first piece does; closed if its ends meet
  std::vector<ChainLink> links;  // two or more, in order along it
};
// Open pieces that touch, joined into as few chains as there are. What touches nothing is in none.
std::vector<Chain> joinTouching(const std::vector<Polyline>& pieces);

}  // namespace aiocad::geom2d
