// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/describe.h"

#include <algorithm>
#include <optional>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <BRep_Tool.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include "document/shapes.h"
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

gp_Pnt middleOf(const std::vector<TopoDS_Face>& faces) {
  GProp_GProps all;
  for (const auto& f : faces) {
    GProp_GProps one;
    BRepGProp::SurfaceProperties(f, one);
    all.Add(one);
  }
  return all.CentreOfMass();
}

// Out of the solid, at a point of a face.
gp_Vec outwards(const TopoDS_Face& face, const gp_Pnt& at) {
  const opencascade::handle<Geom_Surface> s = BRep_Tool::Surface(face);
  const GeomAPI_ProjectPointOnSurf onto(at, s);
  if (onto.NbPoints() == 0) return {};
  double u = 0, v = 0;
  onto.LowerDistanceParameters(u, v);
  GeomLProp_SLProps props(s, u, v, 1, 1e-9);
  if (!props.IsNormalDefined()) return {};
  gp_Vec n(props.Normal());
  return face.Orientation() == TopAbs_REVERSED ? n.Reversed() : n;
}

using HandleInfo = part::Handle;

// Where a pattern goes: a base axis, or that of an edge or a face (as part/build.cpp has it).
std::optional<gp_Ax1> directionOf(const PartState& state, const StepState& on, const std::string& axis, const doc::Shapes& along) {
  if (axis != "shape") return gp_Ax1(gp_Pnt(0, 0, 0), axis == "x" ? gp_Dir(1, 0, 0) : axis == "y" ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1));
  if (along.empty()) return {};
  const auto other = state.bodies.find(along[0].of);
  const Solid* solid = along[0].of == on.body ? on.before.get() : other == state.bodies.end() ? nullptr : other->second.get();
  if (!solid) return {};
  const auto found = solid->find(along[0]);
  if (found.shapes.empty() || found.unsure) return {};
  const ShapeInfo i = describe(found.shapes[0]);
  if (i.type == "other" || i.type == "sphere") return {};
  return gp_Ax1(i.point, i.direction);
}

// The faces that some steps made, or all.
std::vector<TopoDS_Face> facesOf(const Solid& solid, const doc::Refs& steps) {
  std::vector<TopoDS_Face> out;
  for (int i = 1; i <= solid.faces().Extent(); ++i) {
    const TopoDS_Shape& f = solid.faces()(i);
    const std::string& name = solid.namesOf(f).front();
    if (steps.empty() || std::any_of(steps.begin(), steps.end(), [&](EntityId id) { return name.starts_with(std::to_string(id) + "/"); })) {
      out.push_back(TopoDS::Face(f));
    }
  }
  return out;
}

HandleInfo ofPattern(const PartState& state, const StepState& on, const doc::Entity& step) {
  const auto text = [&](const char* p) { return std::get<std::string>(step.props.at(p)); };
  const bool circular = text("kind") == "circular";
  const auto axis = directionOf(state, on, text("axis"), std::get<doc::Shapes>(step.props.at("along")));
  const auto faces = facesOf(*on.before, std::get<doc::Refs>(step.props.at("steps")));
  if (!axis || faces.empty() || std::get<int64_t>(step.props.at("count")) < 2) return {};
  HandleInfo h;
  h.point = middleOf(faces), h.direction = axis->Direction();
  if (circular) {
    if (std::get<double>(step.props.at("angle")) >= 360 - 1e-9 || gp_Lin(*axis).Distance(h.point) < 1e-6) return {};
    h.axis = axis->Location();
  }
  h.kind = circular ? "angle" : "length", h.property = circular ? "angle" : "distance";
  if (std::get<bool>(step.props.at("reverse"))) h.direction.Reverse();
  return h;
}

HandleInfo alongEdge(const Solid& solid, const doc::Shapes& refs, const char* property) {
  for (const auto& ref : refs) {
    const auto found = solid.find(ref);
    if (found.shapes.empty()) continue;
    const BRepAdaptor_Curve c(TopoDS::Edge(found.shapes[0]));
    const gp_Pnt middle = c.Value((c.FirstParameter() + c.LastParameter()) / 2);
    gp_Vec out;
    for (const auto& f : solid.facesAt(found.shapes[0])) out += outwards(TopoDS::Face(f), middle);
    if (out.Magnitude() < 1e-6) continue;
    HandleInfo h;
    h.kind = "length", h.property = property, h.point = middle, h.direction = gp_Dir(out);
    return h;
  }
  return {};
}

HandleInfo find(const PartState& state, const doc::Entity& step) {
  const auto text = [&](const char* p) { return std::get<std::string>(step.props.at(p)); };
  const auto flag = [&](const char* p) { return std::get<bool>(step.props.at(p)); };
  const auto shapes = [&](const char* p) { return std::get<doc::Shapes>(step.props.at(p)); };
  HandleInfo h;
  if (step.type == "extrude" || step.type == "revolve") {
    const StepState* on = state.step(std::get<doc::Ref>(step.props.at("sketch")).id);
    if (!on || !on->sketch) return {};
    const SketchState& sketch = *on->sketch;
    std::vector<TopoDS_Face> faces;
    for (size_t i : pickAreas(sketch.areas, shapes("areas"))) faces.push_back(sketch.areas.areas[i].face);
    if (faces.empty()) return {};
    h.point = middleOf(faces);
    if (step.type == "extrude") {
      const std::string extent = text("extent");
      if (extent != "length" && extent != "symmetric") return {};
      h.kind = h.property = "length";
      h.direction = sketch.frame.axes.Direction();
      if (extent == "symmetric") h.scale = 0.5;
    } else {
      const auto axis = axisOf(sketch, text("axis"), std::get<doc::Ref>(step.props.at("axis_line")).id);
      if (!axis || gp_Lin(*axis).Distance(h.point) < 1e-6) return {};
      h.kind = h.property = "angle";
      h.axis = axis->Location(), h.direction = axis->Direction();
      if (flag("symmetric")) h.scale = 0.5;
    }
    if (flag("reverse")) h.direction.Reverse();
    return h;
  }
  const StepState* st = state.step(step.id);
  if (!st || !st->before) return {};
  if (step.type == "fillet") return alongEdge(*st->before, shapes("edges"), "radius");
  if (step.type == "chamfer") return alongEdge(*st->before, shapes("edges"), "distance");
  if (step.type == "pattern") return ofPattern(state, *st, step);
  if (step.type == "hole" && text("extent") == "depth") {
    const StepState* on = state.step(std::get<doc::Ref>(step.props.at("sketch")).id);
    if (!on || !on->sketch) return {};
    for (const auto& [id, e] : on->sketch->entities) {
      if ((e.type != "point" && e.type != "circle") || std::get<bool>(e.props.at("construction"))) continue;
      const auto p = std::get<doc::Point>(e.props.at(e.type == "point" ? "position" : "centre"));
      h.kind = "length", h.property = "depth", h.point = on->sketch->frame.at({p.x, p.y});
      h.direction = on->sketch->frame.axes.Direction();
      if (!flag("reverse")) h.direction.Reverse();
      return h;
    }
  }
  if (step.type == "shell") {
    for (const auto& ref : shapes("faces")) {
      const auto found = st->before->find(ref);
      if (found.shapes.empty()) continue;
      const TopoDS_Face face = TopoDS::Face(found.shapes[0]);
      const gp_Vec out = outwards(face, middleOf({face}));
      if (out.Magnitude() < 1e-6) continue;
      h.kind = "length", h.property = "thickness", h.point = middleOf({face}), h.direction = gp_Dir(out.Reversed());
      return h;
    }
  }
  return {};
}

}  // namespace

int holesLike(const Solid& solid, const ShapeRef& ref, EntityId hole, double diameter) {
  try {
    const auto found = solid.find(ref);
    if (found.shapes.empty()) return 0;
    const ShapeInfo own = describe(found.shapes[0]);
    if (own.type == "other" || own.type == "sphere") return 0;
    std::vector<gp_Lin> axes;
    for (int i = 1; i <= solid.faces().Extent(); ++i) {
      const TopoDS_Shape& f = solid.faces()(i);
      const Names& names = solid.namesOf(f);
      const bool made = std::any_of(names.begin(), names.end(), [&](const std::string& n) {
        const auto by = doc::stepsNamedIn(n);
        return std::find(by.begin(), by.end(), hole) != by.end();
      });
      if (!made) continue;
      const ShapeInfo info = describe(f);
      if (info.type != "cylinder" || std::abs(info.radius - diameter / 2) > 1e-6 * diameter) continue;
      if (!info.direction.IsParallel(own.direction, 1e-6)) continue;
      if (std::none_of(axes.begin(), axes.end(), [&](const gp_Lin& a) { return a.Distance(info.point) < 1e-5; })) axes.emplace_back(info.point, info.direction);
    }
    return int(axes.size());
  } catch (const Standard_Failure&) {
    return 0;
  }
}

part::Handle handleOf(const PartState& state, const doc::Entity& step) {
  try {
    return find(state, step);
  } catch (const Error&) {  // an area or a face that is gone
  } catch (const Standard_Failure&) {
  }
  return {};
}

ShapeInfo describe(const TopoDS_Shape& s) {
  return s.ShapeType() == TopAbs_FACE ? ofFace(TopoDS::Face(s)) : ofEdge(TopoDS::Edge(s));
}

ShapeInfo describe(const PartState& state, const ShapeRef& ref) {
  if (ref.kind != "face" && ref.kind != "edge") throw Error(ErrorKind::InvalidArgument, "only faces and edges are described");
  const SolidPtr body = solidOf(state, ref);
  if (!body) throw Error(ErrorKind::NotFound, "that body has no solid");
  const auto found = body->find(ref);
  if (found.shapes.empty() || found.unsure) throw Error(ErrorKind::NotFound, "that " + ref.kind + " no longer exists");
  return describe(found.shapes[0]);
}

}  // namespace aiocad::part
