// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/geometry.h"

#include <cmath>
#include <string_view>
#include <type_traits>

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

std::string curveTypeOf(const geom2d::Curve& c) {
  static const char* names[] = {"line", "circle", "arc", "ellipse", "spline"};
  return names[c.index()];
}

GeometryProps propsOf(const geom2d::Curve& c) {
  using namespace geom2d;
  constexpr double kRadToDeg = 180.0 / kPi;
  auto deg = [&](double a) { return normAngle(a) * kRadToDeg; };
  return std::visit(
      [&](const auto& k) -> GeometryProps {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, Line>) {
          return {{"start", pointOf(k.a)}, {"end", pointOf(k.b)}};
        } else if constexpr (std::is_same_v<T, Circle>) {
          return {{"centre", pointOf(k.c)}, {"radius", k.r}};
        } else if constexpr (std::is_same_v<T, Arc>) {
          return {{"centre", pointOf(k.c)}, {"radius", k.r}, {"start_angle", deg(k.start)}, {"end_angle", deg(k.end)}};
        } else if constexpr (std::is_same_v<T, Ellipse>) {
          const double sw = sweep(k.t0, k.t1);
          const double t0 = sw >= kTwoPi ? 0.0 : deg(k.t0);
          return {{"centre", pointOf(k.c)},
                  {"major", pointOf(k.major)},
                  {"ratio", k.ratio},
                  {"start_param", t0},
                  {"end_param", t0 + sw * kRadToDeg}};
        } else {
          Points poles;
          for (size_t i = 0; i < k.poles.size(); ++i) {
            poles.push_back({k.poles[i].x, k.poles[i].y, k.weights.empty() ? 1.0 : k.weights[i]});
          }
          return {{"degree", int64_t{k.degree}}, {"poles", poles}, {"knots", k.knots}, {"fit", Points{}}};
        }
      },
      c);
}

GeometryProps propsOf(const geom2d::Polyline& pl) {
  Points v;
  for (const auto& x : pl.vertices) v.push_back({x.p.x, x.p.y, x.bulge});
  return {{"vertices", v}, {"closed", pl.closed}};
}

const std::vector<std::string>& commonDrawingProps() {
  static const std::vector<std::string> p{"layer", "colour", "linetype", "lineweight", "construction", "owner"};
  return p;
}

bool sketchable(std::string_view type) { return type == "point" || type == "dimension" || isCurveType(type); }

}  // namespace aiocad::doc
