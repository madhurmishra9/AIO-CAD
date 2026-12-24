// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/sample.h"

#include <string>
#include <vector>

#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <TopoDS_Shape.hxx>

#include "error.h"
#include "part/build.h"

namespace aiocad::part {

namespace {

using doc::Point;
using doc::Ref;

class Maker {
 public:
  explicit Maker(doc::Document& d) : d_(d) { body = d.create("body"); }

  EntityId sketch(const char* plane, double offset) {
    const EntityId id = d_.create("sketch");
    d_.set(id, "plane", std::string(plane));
    d_.set(id, "offset", offset);
    d_.set(id, "visible", false);
    return id;
  }
  void circle(EntityId on, double x, double y, double r) {
    const EntityId id = d_.create("circle");
    d_.set(id, "owner", Ref{on});
    d_.set(id, "centre", Point{x, y});
    d_.set(id, "radius", r);
  }
  void rect(EntityId on, double x0, double y0, double x1, double y1) {
    const EntityId id = d_.create("polyline");
    d_.set(id, "owner", Ref{on});
    d_.set(id, "vertices", doc::Points{{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}});
    d_.set(id, "closed", true);
  }
  EntityId feature(const char* type) {
    const EntityId id = d_.create(type);
    d_.set(id, "body", Ref{body});
    return id;
  }
  EntityId extrude(EntityId on, const char* result, double length, const char* extent = "length") {
    const EntityId id = feature("extrude");
    d_.set(id, "sketch", Ref{on});
    d_.set(id, "result", std::string(result));
    d_.set(id, "length", length);
    d_.set(id, "extent", std::string(extent));
    return id;
  }
  // The faces or edges at these points of what there is so far.
  doc::Shapes at(TopAbs_ShapeEnum kind, const std::vector<gp_Pnt>& points) {
    std::vector<doc::Entity> all;
    for (EntityId id = body; id < d_.nextId(); ++id) {
      if (const auto e = d_.getPending(id)) all.push_back(*e);
    }
    const PartPtr state = builder_.build(all);
    const SolidPtr solid = state->bodies.at(body);
    const auto& shapes = kind == TopAbs_FACE ? solid->faces() : solid->edges();
    doc::Shapes out;
    for (const gp_Pnt& p : points) {
      const TopoDS_Shape v = BRepBuilderAPI_MakeVertex(p);
      const TopoDS_Shape* found = nullptr;
      for (int i = 1; i <= shapes.Extent() && !found; ++i) {
        if (BRepExtrema_DistShapeShape(v, shapes(i)).Value() < 1e-5) found = &shapes(i);
      }
      if (!found) {
        std::string why = "sample part: nothing at " + std::to_string(p.X()) + ", " + std::to_string(p.Y()) + ", " +
                          std::to_string(p.Z());
        for (const auto& s : state->steps) {
          if (!s.message.empty()) why += "; " + s.type + ": " + s.message;
        }
        throw Error(ErrorKind::Internal, why);
      }
      out.push_back(solid->refer(*found, body));
    }
    return out;
  }

  EntityId body = 0;

 private:
  doc::Document& d_;
  Builder builder_;
};

}  // namespace

EntityId addFeatureSample(doc::Document& d) {
  const EntityId wall = d.create("variable", "wall");
  d.set(wall, "expression", std::string("2 mm"));
  Maker m(d);
  const EntityId base = m.sketch("xy", 0);
  m.rect(base, 0, 0, 120, 80);
  m.extrude(base, "new", 40);  // 1
  // What a feature works on is looked up before it is there.
  const auto upright = m.at(TopAbs_EDGE, {{0, 0, 20}, {120, 0, 20}, {120, 80, 20}, {0, 80, 20}});
  const EntityId corners = m.feature("fillet");  // 2
  d.set(corners, "edges", upright);
  d.set(corners, "radius", 6.0);
  const auto top = m.at(TopAbs_FACE, {{60, 40, 40}});
  const EntityId shell = m.feature("shell");  // 3
  d.set(shell, "faces", top);
  d.setExpression(shell, "thickness", "wall");

  const Point bosses[] = {{12, 12}, {60, 12}, {108, 12}, {12, 68}, {60, 68}, {108, 68}};
  for (const Point& p : bosses) {  // 4 to 9
    const EntityId s = m.sketch("xy", 1);
    m.circle(s, p.x, p.y, 4);
    m.extrude(s, "add", 11);
  }
  for (const Point& p : bosses) {  // 10 to 15: holes for screws
    const EntityId s = m.sketch("xy", 5);
    m.circle(s, p.x, p.y, 1.5);
    m.extrude(s, "cut", 10);
  }
  for (const double x : {23.0, 41.0, 77.0, 95.0}) {  // 16 to 19: ribs
    const EntityId s = m.sketch("xy", 1);
    m.rect(s, x, 20, x + 2, 60);
    m.extrude(s, "add", 5);
  }
  for (const double x : {27.0, 46.0, 62.0, 81.0}) {  // 20 to 23: vents
    const EntityId s = m.sketch("xy", 0);
    for (int i = 0; i < 4; ++i) m.rect(s, x + i * 3, 25, x + i * 3 + 1.5, 55);
    m.extrude(s, "cut", 1, "through");
  }
  const EntityId front = m.sketch("xz", 0);
  m.circle(front, 60, 25, 5);
  m.extrude(front, "cut", 20, "symmetric");  // 24
  const EntityId side = m.sketch("yz", 0);
  m.circle(side, 40, 25, 5);
  m.extrude(side, "cut", 20, "symmetric");  // 25
  for (int i = 0; i < 4; ++i) {  // 26 to 29
    const Point& p = bosses[i];
    const auto rim = m.at(TopAbs_EDGE, {{p.x, p.y + 4, 12}});
    const EntityId f = m.feature("fillet");
    d.set(f, "edges", rim);
    d.set(f, "radius", 0.8);
  }
  const double k = 6 - 6 / 1.4142135623730951;
  const auto below = m.at(TopAbs_EDGE, {{60, 0, 0}, {120, 40, 0}, {60, 80, 0}, {0, 40, 0},
                                        {k, k, 0}, {120 - k, k, 0}, {120 - k, 80 - k, 0}, {k, 80 - k, 0}});
  const EntityId foot = m.feature("chamfer");  // 30
  d.set(foot, "edges", below);
  d.set(foot, "distance", 0.8);
  return m.body;
}

EntityId addTriangleSample(doc::Document& d) {
  Maker m(d);
  const EntityId s = m.sketch("xz", 0);
  for (int i = 0; i < 6; ++i) {
    for (int k = 0; k < 9; ++k) m.circle(s, 20 + i * 11, k * 9, 4);
  }
  const EntityId r = m.feature("revolve");
  d.set(r, "sketch", Ref{s});
  d.set(r, "axis", std::string("y"));
  return m.body;
}

}  // namespace aiocad::part
