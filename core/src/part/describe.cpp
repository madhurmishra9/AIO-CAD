// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/describe.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include "error.h"

namespace aiocad::part {

namespace {

ShapeInfo ofFace(const TopoDS_Face& face) {
  const BRepAdaptor_Surface s(face);
  const auto axis = [](std::string type, const gp_Ax1& a, double radius) {
    return ShapeInfo{std::move(type), a.Location(), a.Direction(), radius};
  };
  switch (s.GetType()) {
    case GeomAbs_Plane: {
      gp_Dir n = s.Plane().Axis().Direction();
      if (!s.Plane().Direct()) n.Reverse();
      if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
      return {"plane",
              s.Value((s.FirstUParameter() + s.LastUParameter()) / 2, (s.FirstVParameter() + s.LastVParameter()) / 2), n, 0};
    }
    case GeomAbs_Cylinder: return axis("cylinder", s.Cylinder().Axis(), s.Cylinder().Radius());
    case GeomAbs_Cone: return axis("cone", s.Cone().Axis(), 0);
    case GeomAbs_Sphere: return {"sphere", s.Sphere().Location(), {}, s.Sphere().Radius()};
    case GeomAbs_Torus: return axis("torus", s.Torus().Axis(), s.Torus().MinorRadius());
    default: return {};
  }
}

ShapeInfo ofEdge(const TopoDS_Edge& edge) {
  const BRepAdaptor_Curve c(edge);
  switch (c.GetType()) {
    case GeomAbs_Line:
      return {"line", c.Value((c.FirstParameter() + c.LastParameter()) / 2), c.Line().Direction(), 0};
    case GeomAbs_Circle: return {"circle", c.Circle().Location(), c.Circle().Axis().Direction(), c.Circle().Radius()};
    default: return {};
  }
}

}  // namespace

ShapeInfo describe(const PartState& state, const ShapeRef& ref) {
  if (ref.kind != "face" && ref.kind != "edge") throw Error(ErrorKind::InvalidArgument, "only faces and edges are described");
  const auto body = state.bodies.find(ref.of);
  if (body == state.bodies.end()) throw Error(ErrorKind::NotFound, "that body has no solid");
  const auto found = body->second->find(ref);
  if (found.shapes.empty() || found.unsure) throw Error(ErrorKind::NotFound, "that " + ref.kind + " no longer exists");
  return ref.kind == "face" ? ofFace(TopoDS::Face(found.shapes[0])) : ofEdge(TopoDS::Edge(found.shapes[0]));
}

}  // namespace aiocad::part
