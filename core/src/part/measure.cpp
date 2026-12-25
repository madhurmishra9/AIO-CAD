// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/measure.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Lin.hxx>
#include <gp_XYZ.hxx>
#include <nlohmann/json.hpp>

#include "error.h"
#include "part/describe.h"

namespace aiocad::part {

namespace {

// As a share of the result. Without it, OCCT is a few parts in 10,000 off on free-form surfaces.
constexpr double kExact = 1e-6;

struct Item {
  std::string kind;
  TopoDS_Shape shape;
  ShapeInfo info;  // of faces and edges
  FileMeshPtr mesh;  // instead of the shape
  bool straight() const { return info.type == "line"; }
  bool flat() const { return info.type == "plane"; }
  bool centred() const { return info.type == "circle" || info.type == "sphere"; }
  bool round() const { return centred() || info.type == "cylinder" || info.type == "cone" || info.type == "torus"; }
};

Item itemOf(const PartState& state, const ShapeRef& ref) {
  if (const auto f = state.files.find(ref.of); f != state.files.end() && ref.kind == "body") {
    if (!f->second->shown) throw Error(ErrorKind::NotFound, f->second->message);
    return {ref.kind, {}, {}, f->second};
  }
  const SolidPtr body = solidOf(state, ref);
  if (!body) throw Error(ErrorKind::NotFound, "that body has no solid");
  if (ref.kind == "body") return {ref.kind, body->shape(), {}, {}};
  Item out{ref.kind, {}, describe(state, ref), {}};
  const auto found = body->find(ref);
  if (found.shapes.size() == 1) {
    out.shape = found.shapes[0];
  } else {  // cut into pieces
    TopoDS_Compound all;
    BRep_Builder make;
    make.MakeCompound(all);
    for (const auto& s : found.shapes) make.Add(all, s);
    out.shape = all;
  }
  return out;
}

double degrees(double rad) { return rad * 180 / std::numbers::pi; }

std::optional<double> angleOf(const Item& a, const Item& b) {
  if (!(a.straight() || a.flat()) || !(b.straight() || b.flat())) return {};
  const double raw = degrees(a.info.direction.Angle(b.info.direction));
  if (a.flat() && b.flat()) {
    // Both lead out of the solid: a corner of 90 is 90 inside, and faces that turn away or the same
    // way are parallel.
    return raw < 1e-7 ? 0 : 180 - raw;
  }
  const double sharp = std::min(raw, 180 - raw);
  return a.flat() || b.flat() ? 90 - sharp : sharp;
}

std::optional<double> axesOf(const Item& a, const Item& b) {
  if (!a.round() || !b.round()) return {};
  if (a.centred() && b.centred()) return a.info.point.Distance(b.info.point);
  if (a.info.type == "sphere") return gp_Lin(b.info.point, b.info.direction).Distance(a.info.point);
  if (b.info.type == "sphere") return gp_Lin(a.info.point, a.info.direction).Distance(b.info.point);
  if (!a.info.direction.IsParallel(b.info.direction, 1e-9)) return {};
  return gp_Lin(a.info.point, a.info.direction).Distance(b.info.point);
}

}  // namespace

double volumeOf(const Solid& solid) {
  GProp_GProps p;
  try {
    BRepGProp::VolumeProperties(solid.shape(), p, kExact);
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }
  return p.Mass();
}

Measurement measure(const PartState& state, const std::vector<ShapeRef>& shapes, const std::map<EntityId, double>& densities) {
  if (shapes.empty()) throw Error(ErrorKind::InvalidArgument, "nothing to measure");
  Measurement m;
  try {
    std::vector<Item> items;
    for (const auto& r : shapes) items.push_back(itemOf(state, r));
    const auto all = [&](const char* kind) {
      return std::all_of(items.begin(), items.end(), [&](const Item& i) { return i.kind == kind; });
    };
    const auto sum = [&](auto properties) {
      double total = 0;
      for (const Item& i : items) {
        if (i.mesh) continue;
        GProp_GProps props;
        properties(i.shape, props);
        total += props.Mass();
      }
      return total;
    };
    const auto areaOf = [](const TopoDS_Shape& s, GProp_GProps& p) { BRepGProp::SurfaceProperties(s, p, kExact); };
    if (all("edge")) {
      m.length = sum([](const TopoDS_Shape& s, GProp_GProps& p) { BRepGProp::LinearProperties(s, p); });
    } else if (all("face")) {
      m.area = sum(areaOf);
    } else if (all("body")) {
      m.volume = 0;
      m.area = sum(areaOf);
      gp_XYZ middle, heavy;
      double mass = 0;
      size_t known = 0;
      for (size_t i = 0; i < items.size(); ++i) {
        double volume = 0;
        gp_XYZ at;
        if (items[i].mesh) {
          const auto& c = items[i].mesh->centre;
          volume = items[i].mesh->volume, at = {c[0], c[1], c[2]};
        } else {
          GProp_GProps p;
          BRepGProp::VolumeProperties(items[i].shape, p, kExact);
          volume = p.Mass(), at = p.CentreOfMass().XYZ();
        }
        *m.volume += volume, middle += at * volume;
        if (const auto d = densities.find(shapes[i].of); d != densities.end() && d->second > 0) {
          const double kg = volume * d->second * 1e-9;
          ++known, mass += kg, heavy += at * kg;
        }
      }
      if (known == items.size()) m.mass = mass;
      const double all = known ? mass : *m.volume;
      const gp_XYZ& of = known ? heavy : middle;
      if ((known == 0 || known == items.size()) && all > 0) m.centre = {of.X() / all, of.Y() / all, of.Z() / all};
      Bnd_Box box;
      for (const Item& i : items) {
        if (!i.mesh) {
          BRepBndLib::AddOptimal(i.shape, box, Standard_False, Standard_False);
          continue;
        }
        const geom::Mesh& shown = i.mesh->shown->mesh;
        box.Update(shown.boundsMin[0], shown.boundsMin[1], shown.boundsMin[2], shown.boundsMax[0], shown.boundsMax[1], shown.boundsMax[2]);
        *m.area += i.mesh->area;
        if (!i.mesh->closed) m.volume.reset(), m.mass.reset(), m.centre.reset();
      }
      if (!box.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        box.SetGap(0);
        box.Get(x0, y0, z0, x1, y1, z1);
        m.size = {x1 - x0, y1 - y0, z1 - z0};
      }
    }
    if (items.size() == 1 && items[0].info.radius > 0) m.radius = items[0].info.radius;
    const bool meshes = std::any_of(items.begin(), items.end(), [](const Item& i) { return i.mesh != nullptr; });
    if (items.size() == 2 && !meshes) {
      const BRepExtrema_DistShapeShape d(items[0].shape, items[1].shape);
      if (d.IsDone() && d.NbSolution() > 0) {
        m.distance = d.Value();
        const gp_Pnt a = d.PointOnShape1(1), b = d.PointOnShape2(1);
        m.from = {a.X(), a.Y(), a.Z()}, m.to = {b.X(), b.Y(), b.Z()};
      }
      m.angle = angleOf(items[0], items[1]);
      m.axes = axesOf(items[0], items[1]);
    }
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }
  return m;
}

std::string toJson(const Measurement& m) {
  nlohmann::ordered_json j = nlohmann::ordered_json::object();
  const auto put = [&](const char* name, const std::optional<double>& v) {
    if (v && std::isfinite(*v)) j[name] = *v;
  };
  put("length", m.length), put("area", m.area), put("volume", m.volume), put("radius", m.radius);
  if (m.size) j["size"] = *m.size;
  put("mass", m.mass);
  if (m.centre) j["centre"] = *m.centre;
  put("distance", m.distance);
  if (m.distance) j["from"] = m.from, j["to"] = m.to;
  put("angle", m.angle), put("axes", m.axes);
  return j.dump();
}

}  // namespace aiocad::part
