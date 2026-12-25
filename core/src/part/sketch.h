// SPDX-License-Identifier: GPL-3.0-or-later
// Sketches in space: where their plane is, and the areas their curves enclose.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax3.hxx>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::part {

// A sketch's plane: origin, X, Y and the normal (up, towards the viewer), right-handed.
struct Frame {
  gp_Ax3 axes;
  gp_Pnt at(geom2d::Vec2 p) const {
    return gp_Pnt(axes.Location().XYZ() + axes.XDirection().XYZ() * p.x + axes.YDirection().XYZ() * p.y);
  }
  Frame moved(double alongNormal) const;
};
// The plane of a sketch. `face`: the one it is drawn on, if it is. Throws Error if that isn't flat.
Frame frameOf(const doc::Entity& sketch, const TopoDS_Face* face);

// One curve of a sketch, or one segment of a polyline.
struct SketchCurve {
  std::string name;  // "12", "12:s2"
  geom2d::Curve curve;
  bool reversed = false;  // a polyline arc drawn against the curve's direction
};
// The curves among a sketch's entities. Construction geometry isn't there.
std::vector<SketchCurve> curvesOf(const std::vector<doc::Entity>& entities);

struct NamedEdge {
  TopoDS_Edge edge;
  std::string curve;  // the SketchCurve's name
};
// The curves in space, one edge each.
std::vector<NamedEdge> edgesOf(const std::vector<SketchCurve>& curves, const Frame& frame);

// The areas that curves enclose, as faces that look along the normal. Curves may cross, touch and
// overhang.
struct Areas {
  struct Area {
    TopoDS_Face face;
    std::string name;     // "12+ 15-": curves around it, and the side it is on (+: their left)
    bool outline = true;  // inside a closed outline but not in one of its holes (even-odd)
  };
  Frame frame;
  std::vector<Area> areas;
  std::vector<NamedEdge> edges;         // of the faces
  std::vector<geom2d::Vec2> openEnds;  // ends of curves that meet no other
};
Areas areasOf(const std::vector<SketchCurve>& curves, const Frame& frame);

// References to areas (kind "area"). Empty: all that are `outline`.
doc::ShapeRef referTo(const Areas& areas, size_t index, doc::EntityId sketch);
// Throws Error(NotFound) if one is gone or can't be told apart.
std::vector<size_t> pickAreas(const Areas& areas, const doc::Shapes& refs);

// What an extrusion starts from: the chosen areas, joined where they touch.
struct Profile {
  std::vector<TopoDS_Face> faces;
  std::vector<NamedEdge> edges;
};
Profile profileOf(const Areas& areas, const std::vector<size_t>& chosen);

}  // namespace aiocad::part
