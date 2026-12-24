// SPDX-License-Identifier: GPL-3.0-or-later
// Holes, sweeps and lofts.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Check.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_TransitionMode.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pln.hxx>

#include "part/operate.h"

namespace aiocad::part {

using namespace ops;
using geom2d::Vec2;

Solid holes(const std::vector<HoleAt>& at, const Frame& frame, const HoleForm& h, const Solid* body, EntityId id) {
  const std::string step = std::to_string(id);
  return made("the holes can't be made", {}, [&] {
    if (at.empty()) bad("the sketch has no points or circles to drill at");
    if (h.through && !body) bad("there is no body to go through");
    const gp_Dir down = h.reverse ? frame.axes.Direction() : frame.axes.Direction().Reversed();
    double depth = h.depth;
    if (h.through) {
      const Reach r = reachOf(body->shape(), frame.axes.Location(), gp_Vec(down));
      if (r.to < 1e-6) bad("the body is on the other side of the sketch");
      depth = r.to + std::max(1.0, 0.01 * r.to);
    }
    const double r = h.diameter / 2, headR = h.headDiameter / 2;
    // Half of the hole's cross-section: distance from its axis, and depth.
    struct Corner {
      double r, z;
      const char* after;  // the face from here to the next corner
    };
    std::vector<Corner> outline{{0, 0, ":top"}};
    if (h.head == HoleForm::Counterbore) {
      if (h.headDepth >= depth) bad("its head is deeper than the body");
      outline.push_back({headR, 0, ":head"}), outline.push_back({headR, h.headDepth, ":seat"});
      outline.push_back({r, h.headDepth, ""});
    } else if (h.head == HoleForm::Countersink) {
      const double z = (headR - r) / std::tan(h.headAngle * geom2d::kPi / 360);
      if (z >= depth) bad("its head is deeper than the body");
      outline.push_back({headR, 0, ":head"}), outline.push_back({r, z, ""});
    } else {
      outline.push_back({r, 0, ""});
    }
    outline.push_back({r, depth, ":tip"});
    const bool flat = h.through || h.tip >= 180 - 1e-6;
    outline.push_back({0, flat ? depth : depth + r / std::tan(h.tip * geom2d::kPi / 360), nullptr});

    TopoDS_Compound all;
    BRep_Builder b;
    b.MakeCompound(all);
    NamedFaces names;
    const gp_Dir out = frame.axes.XDirection();
    for (const HoleAt& p : at) {
      const gp_Pnt top = frame.at(p.at);
      const auto place = [&](const Corner& c) { return top.Translated(gp_Vec(out) * c.r + gp_Vec(down) * c.z); };
      Profile profile;
      BRepBuilderAPI_MakeWire wire;
      for (size_t i = 0; i < outline.size(); ++i) {
        const gp_Pnt from = place(outline[i]), to = place(outline[(i + 1) % outline.size()]);
        const TopoDS_Edge e = BRepBuilderAPI_MakeEdge(from, to);
        wire.Add(e);
        if (outline[i].after) profile.edges.push_back({wire.Edge(), p.name + outline[i].after});
      }
      profile.faces.push_back(BRepBuilderAPI_MakeFace(wire.Wire(), true));
      BRepPrimAPI_MakeRevol op(compoundOf(profile.faces), gp_Ax1(top, down));
      if (!op.IsDone()) bad("the holes can't be made");
      const Solid one = swept(op, profile, step, false);
      const auto solids = subShapes(one.shape(), TopAbs_SOLID);
      for (int i = 1; i <= solids.Extent(); ++i) b.Add(all, solids(i));
      for (int i = 1; i <= one.faces().Extent(); ++i) names.push_back({one.faces()(i), one.namesOf(one.faces()(i))});
    }
    return Solid(tidy(all), names, step);
  });
}

namespace {

// The wire of a path sketch, and the curve that each of its edges is.
struct Path {
  TopoDS_Wire wire;
  std::vector<NamedEdge> edges;  // one after the other
  bool closed = false;
};

// Its start is the end nearer to `start`.
Path pathOf(const std::vector<SketchCurve>& curves, const Frame& frame, const gp_Pnt& start) {
  if (curves.empty()) bad("there is nothing in the sketch of its path");
  if (curves.size() > 200) bad("its path has too many pieces: at most 200");
  const std::vector<NamedEdge> all = edgesOf(curves, frame);
  // From a free end, or from the first curve if there is none.
  constexpr double kJoin = 1e-5;
  struct End {
    gp_Pnt at[2];
  };
  std::vector<End> ends;
  for (const auto& e : all) {
    const BRepAdaptor_Curve c(e.edge);
    ends.push_back({{c.Value(c.FirstParameter()), c.Value(c.LastParameter())}});
  }
  const auto others = [&](size_t i, int k) {
    std::vector<std::pair<size_t, int>> out;
    for (size_t j = 0; j < all.size(); ++j) {
      for (int m : {0, 1}) {
        if ((j != i || m != k) && ends[j].at[m].Distance(ends[i].at[k]) < kJoin) out.push_back({j, m});
      }
    }
    return out;
  };
  size_t at = 0, open = 0;
  int from = 0;
  for (size_t i = 0; i < all.size(); ++i) {
    for (int k : {0, 1}) {
      const size_t n = others(i, k).size();
      if (n > 1) bad("its path branches: it must run on from curve to curve");
      if (n == 0 && (open++ == 0 || ends[i].at[k].Distance(start) < ends[at].at[from].Distance(start))) at = i, from = k;
    }
  }
  if (open > 2) bad("its path is in several pieces");
  Path out;
  out.closed = open == 0;
  std::set<size_t> used;
  BRepBuilderAPI_MakeWire wire;
  for (;;) {
    if (!used.insert(at).second) break;
    TopoDS_Edge e = all[at].edge;
    if (from == 1) e.Reverse();
    wire.Add(e);
    if (!wire.IsDone()) bad("the curves of its path don't meet");
    out.edges.push_back({wire.Edge(), all[at].curve});
    const auto next = others(at, 1 - from);
    if (next.empty()) break;
    at = next[0].first, from = next[0].second;
  }
  if (used.size() != all.size()) bad("its path is in several pieces");
  out.wire = wire.Wire();
  return out;
}

// Where a point's nearest place on an edge is, and how far.
double distanceTo(const TopoDS_Shape& s, const gp_Pnt& p) {
  return BRepExtrema_DistShapeShape(BRepBuilderAPI_MakeVertex(p).Vertex(), s).Value();
}

// Does a solid run into itself? OCCT's sweeps and lofts don't mind.
bool crossesItself(const TopoDS_Shape& s, Progress* progress) {
  const auto indicator = watch(progress);
  BRepAlgoAPI_Check check(s, false, true, indicator->Start());
  checkCancel(progress);
  return !check.IsValid();
}

// Names a side after what lies on it at one end.
std::string besideOf(const TopoDS_Shape& face, const std::vector<NamedEdge>& edges) {
  for (const auto& e : edges) {
    const BRepAdaptor_Curve c(e.edge);
    const double a = c.FirstParameter(), b = c.LastParameter();
    if (distanceTo(face, c.Value(a + (b - a) * 0.37)) < 1e-5 && distanceTo(face, c.Value(a + (b - a) * 0.61)) < 1e-5) return e.curve;
  }
  return {};
}

}  // namespace

Solid sweep(const Profile& profile, const std::vector<SketchCurve>& curves, const Frame& frame, EntityId id, Progress* progress) {
  const std::string step = std::to_string(id);
  const std::string failure = "the outline can't be swept along that path";
  return made(failure.c_str(), {}, [&] {
    if (profile.faces.empty()) bad("the sketch has no closed outline");
    GProp_GProps middle;
    BRepGProp::SurfaceProperties(compoundOf(profile.faces), middle);
    const Path path = pathOf(curves, frame, middle.CentreOfMass());
    const auto along = [&](const TopoDS_Wire& section, bool outer) {
      BRepOffsetAPI_MakePipeShell op(path.wire);
      op.SetMode(frame.axes.Direction());  // the path is flat: the outline stays upright on its plane
      op.SetTransitionMode(BRepBuilderAPI_RightCorner);
      op.Add(section, false, false);
      if (!op.IsReady()) bad(failure);
      const auto indicator = watch(progress);
      op.Build(indicator->Start());
      checkCancel(progress);
      if (!op.IsDone() || !op.MakeSolid()) bad(failure);
      NamedFaces names;
      if (!path.closed) {
        const char *a = outer ? "/start" : "/in", *b = outer ? "/end" : "/out";
        names.push_back({op.FirstShape(), {step + a}}), names.push_back({op.LastShape(), {step + b}});
      }
      for (const auto& e : profile.edges) {
        for (const TopAbs_Orientation o : {TopAbs_FORWARD, TopAbs_REVERSED}) {
          std::vector<TopoDS_Shape> faces;
          for (const TopoDS_Shape& s : op.Generated(e.edge.Oriented(o))) {
            const auto in = subShapes(s, TopAbs_FACE);
            for (int i = 1; i <= in.Extent(); ++i) faces.push_back(in(i));
          }
          for (size_t i = 0; i < faces.size(); ++i) {
            const std::string by = faces.size() == path.edges.size() ? path.edges[i].curve : "n" + std::to_string(i);
            names.push_back({faces[i], {step + "/" + e.curve + (path.edges.size() > 1 ? "@" + by : "")}});
          }
        }
      }
      return Solid(tidy(op.Shape()), names, step);
    };
    std::optional<Solid> all;
    for (const TopoDS_Face& f : profile.faces) {
      const TopoDS_Wire outer = BRepTools::OuterWire(f);
      Solid one = along(outer, true);
      const auto wires = subShapes(f, TopAbs_WIRE);
      for (int i = 1; i <= wires.Extent(); ++i) {
        if (!wires(i).IsSame(outer)) one = boolean<BRepAlgoAPI_Cut>(one, along(TopoDS::Wire(wires(i)), false), step, progress);
      }
      all = all ? combine(*all, one, Result::Add, id, progress) : std::move(one);
    }
    if (crossesItself(all->shape(), progress)) bad("it would run into itself: the path turns too sharply for the outline, or crosses itself");
    return unify(*all, step);
  });
}

Solid loft(const std::vector<Profile>& sections, bool ruled, EntityId id, Progress* progress) {
  const std::string step = std::to_string(id);
  const std::string failure = "no solid can be made through these outlines";
  return made(failure.c_str(), {}, [&] {
    BRepOffsetAPI_ThruSections op(true, ruled, 1e-6);
    op.CheckCompatibility(true);
    for (size_t i = 0; i < sections.size(); ++i) {
      const Profile& p = sections[i];
      if (p.faces.size() != 1 || subShapes(p.faces[0], TopAbs_WIRE).Extent() != 1) {
        bad("outline " + std::to_string(i + 1) + " must be one closed outline without holes");
      }
      op.AddWire(BRepTools::OuterWire(p.faces[0]));
    }
    const auto indicator = watch(progress);
    op.Build(indicator->Start());
    checkCancel(progress);
    if (!op.IsDone()) bad(failure);
    NamedFaces names{{op.FirstShape(), {step + "/start"}}, {op.LastShape(), {step + "/end"}}};
    const auto faces = subShapes(op.Shape(), TopAbs_FACE);
    for (int i = 1; i <= faces.Extent(); ++i) {
      if (faces(i).IsSame(op.FirstShape()) || faces(i).IsSame(op.LastShape())) continue;
      std::string name;
      for (size_t k = 0; k < sections.size() && name.empty(); ++k) name = besideOf(faces(i), sections[k].edges);
      if (!name.empty()) names.push_back({faces(i), {step + "/" + name}});
    }
    const Solid s(tidy(op.Shape()), names, step + "/side");
    if (crossesItself(s.shape(), progress)) bad("it would run into itself");
    return unify(s, step);
  });
}

}  // namespace aiocad::part
