// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <TopoDS.hxx>

#include "error.h"
#include "part/features.h"

namespace aiocad::part {

using geom2d::Vec2;
using Shapes_ = std::vector<TopoDS_Shape>;

inline Frame level(double z) { return {gp_Ax3(gp_Pnt(0, 0, z), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0))}; }
inline SketchCurve line(const std::string& name, double ax, double ay, double bx, double by) {
  return {name, geom2d::Line{{ax, ay}, {bx, by}}};
}
inline SketchCurve circle(const std::string& name, double x, double y, double r) {
  return {name, geom2d::Circle{{x, y}, r}};
}
// Lines "1" to "4": front, right, back, left.
inline std::vector<SketchCurve> rect(double x0, double y0, double x1, double y1) {
  return {line("1", x0, y0, x1, y0), line("2", x1, y0, x1, y1), line("3", x1, y1, x0, y1), line("4", x0, y1, x0, y0)};
}
inline ProfileOn outlineOf(std::vector<SketchCurve> curves) {
  return [curves = std::move(curves)](const Frame& f) {
    const Areas a = areasOf(curves, f);
    return profileOf(a, pickAreas(a, {}));
  };
}
inline Solid raise(std::vector<SketchCurve> curves, double z, double height, EntityId step) {
  return extrude(outlineOf(std::move(curves)), level(z), {Extent::Length, height}, nullptr, step);
}

// The faces or edges that a point lies on.
inline Shapes_ through(const Solid& s, TopAbs_ShapeEnum kind, const std::vector<gp_Pnt>& points) {
  Shapes_ out;
  const auto& all = kind == TopAbs_FACE ? s.faces() : s.edges();
  for (const gp_Pnt& p : points) {
    const TopoDS_Shape v = BRepBuilderAPI_MakeVertex(p);
    for (int i = 1; i <= all.Extent(); ++i) {
      if (BRepExtrema_DistShapeShape(v, all(i)).Value() > 1e-5) continue;
      bool in = false;
      for (const auto& o : out) in = in || o.IsSame(all(i));
      if (!in) out.push_back(all(i));
    }
  }
  return out;
}
inline bool sameSet(const Shapes_& a, const Shapes_& b) {
  if (a.size() != b.size()) return false;
  for (const auto& x : a) {
    bool in = false;
    for (const auto& y : b) in = in || x.IsSame(y);
    if (!in) return false;
  }
  return true;
}
// The message something fails with; "" if it doesn't.
template <class F>
std::string failure(F f) {
  try {
    f();
  } catch (const Error& e) {
    return e.what();
  }
  return "";
}

}  // namespace aiocad::part
