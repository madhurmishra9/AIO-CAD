// SPDX-License-Identifier: GPL-3.0-or-later
// Document entities as 2D kernel curves (ADR-017). Entity angles are degrees; kernel angles are
// radians.
#pragma once

#include <vector>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {

constexpr double kDegToRad = geom2d::kPi / 180.0;

inline geom2d::Vec2 vec(const Point& p) { return {p.x, p.y}; }
inline Point pointOf(geom2d::Vec2 v) { return {v.x, v.y}; }

// The curve of a line, circle, arc, ellipse or spline entity. Throws Error(InvalidArgument) for
// other types. Doesn't validate the curve.
geom2d::Curve toCurve(const Entity& e);
geom2d::Polyline toPolyline(const Entity& e);  // polyline entities

// The curves of any drawable entity (a polyline's segments; nothing for points, text and
// inserts), for picking, snapping and trimming.
std::vector<geom2d::Curve> curvesOf(const Entity& e);

// Is this a 2D drawing entity with its own geometry (line, circle, arc, ellipse, spline, polyline)?
bool isCurveType(std::string_view type);

}  // namespace aiocad::doc
