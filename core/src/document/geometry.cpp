// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/geometry.h"

#include "error.h"

namespace aiocad::doc {

namespace {

double num(const Entity& e, const char* k) { return std::get<double>(e.props.at(k)); }
Point pt(const Entity& e, const char* k) { return std::get<Point>(e.props.at(k)); }

}  // namespace

bool isCurveType(std::string_view t) {
  return t == "line" || t == "circle" || t == "arc" || t == "ellipse" || t == "spline" || t == "polyline";
}

geom2d::Curve toCurve(const Entity& e) {
  using namespace geom2d;
  if (e.type == "line") return Line{vec(pt(e, "start")), vec(pt(e, "end"))};
  if (e.type == "circle") return Circle{vec(pt(e, "centre")), num(e, "radius")};
  if (e.type == "arc") {
    return Arc{vec(pt(e, "centre")), num(e, "radius"), normAngle(num(e, "start_angle") * kDegToRad),
               normAngle(num(e, "end_angle") * kDegToRad)};
  }
  if (e.type == "ellipse") {
    Ellipse el;
    el.c = vec(pt(e, "centre"));
    el.major = vec(pt(e, "major"));
    el.ratio = num(e, "ratio");
    el.t0 = num(e, "start_param") * kDegToRad;
    el.t1 = num(e, "end_param") * kDegToRad;
    // 0..360 (or any full turn) is the whole ellipse.
    if (std::abs(num(e, "end_param") - num(e, "start_param")) >= 360) {
      el.t0 = 0;
      el.t1 = kTwoPi;
    }
    return el;
  }
  if (e.type == "spline") {
    Spline s;
    s.degree = static_cast<int>(std::get<int64_t>(e.props.at("degree")));
    const Points& poles = std::get<Points>(e.props.at("poles"));
    bool rational = false;
    for (const auto& p : poles) {
      s.poles.push_back({p.x, p.y});
      rational = rational || p.w != 1;
    }
    if (rational) {
      for (const auto& p : poles) s.weights.push_back(p.w);
    }
    s.knots = std::get<Numbers>(e.props.at("knots"));
    return s;
  }
  throw Error(ErrorKind::InvalidArgument, "'" + e.type + "' has no single curve");
}

geom2d::Polyline toPolyline(const Entity& e) {
  geom2d::Polyline pl;
  for (const auto& v : std::get<Points>(e.props.at("vertices"))) pl.vertices.push_back({{v.x, v.y}, v.w});
  pl.closed = std::get<bool>(e.props.at("closed"));
  return pl;
}

std::vector<geom2d::Curve> curvesOf(const Entity& e) {
  std::vector<geom2d::Curve> out;
  if (e.type == "polyline") {
    for (auto& s : geom2d::segments(toPolyline(e))) out.push_back(std::move(s.curve));
  } else if (isCurveType(e.type)) {
    out.push_back(toCurve(e));
  }
  return out;
}

}  // namespace aiocad::doc
