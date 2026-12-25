// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/sketch.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

#include <BOPAlgo_BuilderFace.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_BuilderAlgo.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom_BSplineCurve.hxx>
#include <TColStd_Array1OfInteger.hxx>
#include <TColStd_Array1OfReal.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>
#include <gp_Pln.hxx>

#include "document/geometry.h"
#include "document/schema.h"
#include "error.h"
#include "part/solid.h"

namespace aiocad::part {

using geom2d::Vec2;

namespace {

// Ends this close meet. Constraints are solved to about 1e-9, typed points are exact.
constexpr double kJoin = 1e-5;

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::Geometry, m); }

TopoDS_Edge edgeOf(const geom2d::Curve& curve, const Frame& f) {
  const gp_Dir n = f.axes.Direction(), x = f.axes.XDirection();
  if (const auto* l = std::get_if<geom2d::Line>(&curve)) {
    BRepBuilderAPI_MakeEdge line(f.at(l->a), f.at(l->b));
    if (line.IsDone()) return line.Edge();
  } else if (const auto* c = std::get_if<geom2d::Circle>(&curve)) {
    BRepBuilderAPI_MakeEdge k(gp_Circ(gp_Ax2(f.at(c->c), n, x), c->r));
    if (k.IsDone()) return k.Edge();
  } else if (const auto* a = std::get_if<geom2d::Arc>(&curve)) {
    BRepBuilderAPI_MakeEdge k(gp_Circ(gp_Ax2(f.at(a->c), n, x), a->r), a->start, a->start + geom2d::sweep(a->start, a->end));
    if (k.IsDone()) return k.Edge();
  } else if (const auto* el = std::get_if<geom2d::Ellipse>(&curve)) {
    const double major = geom2d::norm(el->major);
    const gp_Dir dir(gp_Vec(f.at({0, 0}), f.at(el->major)));
    const gp_Elips shape(gp_Ax2(f.at(el->c), n, dir), major, major * el->ratio);
    const double sweep = geom2d::sweep(el->t0, el->t1);
    BRepBuilderAPI_MakeEdge k = sweep >= geom2d::kTwoPi ? BRepBuilderAPI_MakeEdge(shape)
                                                        : BRepBuilderAPI_MakeEdge(shape, el->t0, el->t0 + sweep);
    if (k.IsDone()) return k.Edge();
  } else if (const auto* s = std::get_if<geom2d::Spline>(&curve)) {
    TColgp_Array1OfPnt poles(1, int(s->poles.size()));
    TColStd_Array1OfReal weights(1, int(s->poles.size()));
    for (size_t i = 0; i < s->poles.size(); ++i) {
      poles(int(i) + 1) = f.at(s->poles[i]);
      weights(int(i) + 1) = s->weights.empty() ? 1.0 : s->weights[i];
    }
    std::vector<std::pair<double, int>> knots;
    for (double k : s->knots) {
      if (!knots.empty() && k == knots.back().first) ++knots.back().second;
      else knots.push_back({k, 1});
    }
    TColStd_Array1OfReal at(1, int(knots.size()));
    TColStd_Array1OfInteger times(1, int(knots.size()));
    for (size_t i = 0; i < knots.size(); ++i) at(int(i) + 1) = knots[i].first, times(int(i) + 1) = knots[i].second;
    BRepBuilderAPI_MakeEdge k(new Geom_BSplineCurve(poles, weights, at, times, s->degree));
    if (k.IsDone()) return k.Edge();
  }
  bad("a curve of the sketch can't be used");
}

double areaOf(const TopoDS_Face& f) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(f, g);
  return g.Mass();
}

// Faces from edges in a plane; each edge is used in the directions it is given in.
std::vector<TopoDS_Face> facesFrom(const TopTools_ListOfShape& edges, const Frame& frame, double reach) {
  const TopoDS_Face plane = BRepBuilderAPI_MakeFace(gp_Pln(frame.axes), -reach, reach, -reach, reach);
  BOPAlgo_BuilderFace b;
  b.SetFace(plane);
  b.SetShapes(edges);
  b.Perform();
  std::vector<TopoDS_Face> out;
  if (b.HasErrors()) return out;
  for (const TopoDS_Shape& f : b.Areas()) out.push_back(TopoDS::Face(f));
  return out;
}

}  // namespace

Frame Frame::moved(double d) const {
  gp_Ax3 a = axes;
  a.SetLocation(gp_Pnt(axes.Location().XYZ() + axes.Direction().XYZ() * d));
  return {a};
}

Frame frameOf(const doc::Entity& s, const TopoDS_Face* face) {
  const auto number = [&](const char* p) { return std::get<double>(s.props.at(p)); };
  const std::string& plane = std::get<std::string>(s.props.at("plane"));
  gp_Dir n(0, 0, 1), x(1, 0, 0);
  gp_Pnt o(0, 0, 0);
  if (plane == "xz") {
    n = gp_Dir(0, -1, 0);
  } else if (plane == "yz") {
    n = gp_Dir(1, 0, 0), x = gp_Dir(0, 1, 0);
  } else if (plane == "face") {
    if (!face) bad("the face it is drawn on no longer exists");
    const BRepAdaptor_Surface a(*face);
    if (a.GetType() != GeomAbs_Plane) bad("a sketch needs a flat face");
    const gp_Pln p = a.Plane();
    n = p.Axis().Direction();
    if (!p.Direct()) n.Reverse();
    if (face->Orientation() == TopAbs_REVERSED) n.Reverse();
    // The point of the plane nearest the part's origin, so that the sketch doesn't move with the
    // face's outline. X is level, unless the face is.
    o = gp_Pnt(n.XYZ() * gp_Vec(p.Location().XYZ()).Dot(gp_Vec(n)));
    if (std::abs(n.Z()) < 1 - 1e-9) x = gp_Dir(gp_Vec(0, 0, 1).Crossed(gp_Vec(n)));
  }
  if (std::get<bool>(s.props.at("flip"))) n.Reverse(), x.Reverse();
  Frame f{gp_Ax3(o, n, x)};
  o = f.at({number("x"), number("y")});
  f.axes.SetLocation(gp_Pnt(o.XYZ() + n.XYZ() * number("offset")));
  return f;
}

std::vector<SketchCurve> curvesOf(const std::vector<doc::Entity>& entities) {
  std::vector<SketchCurve> out;
  for (const doc::Entity& e : entities) {
    if (!doc::isCurveType(e.type) || std::get<bool>(e.props.at("construction"))) continue;
    const std::string id = std::to_string(e.id);
    if (e.type != "polyline") {
      out.push_back({id, doc::toCurve(e)});
      continue;
    }
    const auto& v = std::get<doc::Points>(e.props.at("vertices"));
    const size_t n = v.size(), count = std::get<bool>(e.props.at("closed")) ? n : n - 1;
    for (size_t i = 0; i < count; ++i) {
      const auto &a = v[i], &b = v[(i + 1) % n];
      if (doc::samePlace(a, b)) continue;
      for (const auto& s : geom2d::segments({{{{a.x, a.y}, a.w}, {{b.x, b.y}, 0}}, false})) {
        out.push_back({id + ":s" + std::to_string(i), s.curve, s.reversed});
      }
    }
  }
  return out;
}

std::vector<NamedEdge> edgesOf(const std::vector<SketchCurve>& curves, const Frame& frame) {
  std::vector<NamedEdge> out;
  for (const auto& c : curves) out.push_back({edgeOf(c.curve, frame), c.name});
  return out;
}

Areas areasOf(const std::vector<SketchCurve>& curves, const Frame& frame) {
  Areas out;
  out.frame = frame;
  if (curves.empty()) return out;
  std::vector<TopoDS_Edge> whole;
  geom2d::Box2 box;
  for (const auto& c : curves) {
    whole.push_back(edgeOf(c.curve, frame));
    box.add(geom2d::bounds(c.curve));
  }
  const double reach = 10 + 2 * std::max({std::abs(box.min.x), std::abs(box.min.y), std::abs(box.max.x), std::abs(box.max.y)});

  // Split where they meet.
  struct Piece {
    TopoDS_Edge edge;
    size_t curve;
  };
  std::vector<Piece> pieces;
  if (whole.size() == 1) {
    pieces.push_back({whole[0], 0});
  } else {
    TopTools_ListOfShape all;
    for (const auto& e : whole) all.Append(e);
    BRepAlgoAPI_BuilderAlgo split;
    split.SetArguments(all);
    split.SetNonDestructive(true);
    split.SetFuzzyValue(kJoin);
    split.Build();
    if (split.HasErrors()) bad("the sketch's curves can't be worked out");
    for (size_t i = 0; i < whole.size(); ++i) {
      const TopTools_ListOfShape& to = split.Modified(whole[i]);
      if (to.IsEmpty() && !split.IsDeleted(whole[i])) pieces.push_back({whole[i], i});
      for (const TopoDS_Shape& s : to) pieces.push_back({TopoDS::Edge(s), i});
    }
  }
  // Curves drawn over each other share pieces: the first one counts.
  std::map<int, size_t> curveOf;
  TopTools_IndexedMapOfShape edges;
  TopTools_ListOfShape both;
  for (const auto& p : pieces) {
    if (edges.Contains(p.edge)) continue;
    curveOf[edges.Add(p.edge)] = p.curve;
    both.Append(p.edge.Oriented(TopAbs_FORWARD));
    both.Append(p.edge.Oriented(TopAbs_REVERSED));
    out.edges.push_back({p.edge, curves[p.curve].name});
  }

  // Ends that meet nothing.
  std::map<int, std::pair<int, gp_Pnt>> ends;
  TopTools_IndexedMapOfShape vertices;
  for (int i = 1; i <= edges.Extent(); ++i) {
    TopoDS_Vertex a, b;
    TopExp::Vertices(TopoDS::Edge(edges(i)), a, b);
    for (const TopoDS_Vertex& v : {a, b}) {
      if (v.IsNull()) continue;
      auto& e = ends[vertices.Add(v)];
      ++e.first, e.second = BRep_Tool::Pnt(v);
    }
  }
  for (const auto& [_, e] : ends) {
    if (e.first != 1) continue;
    const gp_Vec d(frame.axes.Location(), e.second);
    out.openEnds.push_back({d.Dot(gp_Vec(frame.axes.XDirection())), d.Dot(gp_Vec(frame.axes.YDirection()))});
  }

  std::vector<TopoDS_Face> faces = facesFrom(both, frame, reach);
  std::vector<std::vector<int>> around(faces.size());  // the edges of each area
  std::map<int, std::vector<size_t>> beside;           // the areas at each edge
  for (size_t i = 0; i < faces.size(); ++i) {
    std::set<std::string> names;
    for (TopExp_Explorer ex(faces[i], TopAbs_EDGE); ex.More(); ex.Next()) {
      const int k = edges.FindIndex(ex.Current());
      if (k == 0) continue;
      around[i].push_back(k);
      beside[k].push_back(i);
      // The split piece runs as the whole curve does.
      const SketchCurve& c = curves[curveOf.at(k)];
      const bool left = (ex.Current().Orientation() == edges(k).Orientation()) != c.reversed;
      names.insert(c.name + (left ? "+" : "-"));
    }
    std::string name;
    for (const auto& n : names) name += (name.empty() ? "" : " ") + n;
    out.areas.push_back({faces[i], shorten(std::move(name), doc::kMaxShapeName), false});
  }

  // Even-odd: an area with a side on the outside is in, its neighbour is out, and so on.
  std::vector<int> depth(faces.size(), 0);
  std::vector<size_t> queue;
  for (size_t i = 0; i < faces.size(); ++i) {
    for (int k : around[i]) {
      if (beside[k].size() == 1 && depth[i] == 0) depth[i] = 1, queue.push_back(i);
    }
  }
  for (size_t q = 0; q < queue.size(); ++q) {
    for (int k : around[queue[q]]) {
      for (size_t j : beside[k]) {
        if (depth[j] == 0) depth[j] = depth[queue[q]] + 1, queue.push_back(j);
      }
    }
  }
  for (size_t i = 0; i < faces.size(); ++i) out.areas[i].outline = depth[i] % 2 == 1;
  return out;
}

namespace {
// Where it is in the sketch, which may move, and its size.
std::vector<double> areaHint(const Areas& areas, size_t i) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(areas.areas[i].face, g);
  const gp_Vec c(areas.frame.axes.Location(), g.CentreOfMass());
  return {0, c.Dot(gp_Vec(areas.frame.axes.XDirection())), c.Dot(gp_Vec(areas.frame.axes.YDirection())), 0, g.Mass(), 0, 0, 0};
}
}  // namespace

doc::ShapeRef referTo(const Areas& areas, size_t index, doc::EntityId sketch) {
  const Areas::Area& a = areas.areas.at(index);
  doc::ShapeRef r{"area", sketch, a.name, {}, {}};
  const auto same = std::count_if(areas.areas.begin(), areas.areas.end(), [&](const auto& b) { return b.name == a.name; });
  if (same > 1) r.hint = areaHint(areas, index);
  return r;
}

std::vector<size_t> pickAreas(const Areas& areas, const doc::Shapes& refs) {
  std::vector<size_t> out;
  if (refs.empty()) {
    for (size_t i = 0; i < areas.areas.size(); ++i) {
      if (areas.areas[i].outline) out.push_back(i);
    }
    return out;
  }
  for (const doc::ShapeRef& r : refs) {
    std::vector<size_t> same;
    for (size_t i = 0; i < areas.areas.size(); ++i) {
      if (areas.areas[i].name == r.name) same.push_back(i);
    }
    if (same.empty()) throw Error(ErrorKind::NotFound, "an area of the sketch no longer exists");
    if (same.size() > 1 && !r.hint.empty()) {
      double best = 1e300, second = 1e300;
      size_t pick = 0;
      for (size_t i : same) {
        const auto h = areaHint(areas, i);
        const double size = std::sqrt(std::abs(h[4]));
        const double d = std::hypot(h[1] - r.hint[1], h[2] - r.hint[2]) / std::max(size, 1e-9) +
                         std::abs(h[4] - r.hint[4]) / std::max(1e-12, h[4] + r.hint[4]);
        if (d < best) second = best, best = d, pick = i;
        else second = std::min(second, d);
      }
      if (!(second > 3 * best + 0.05)) throw Error(ErrorKind::NotFound, "it isn't clear which area of the sketch is meant");
      same = {pick};
    }
    out.insert(out.end(), same.begin(), same.end());
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

Profile profileOf(const Areas& areas, const std::vector<size_t>& chosen) {
  Profile out;
  std::map<int, std::vector<TopoDS_Shape>> use;
  TopTools_IndexedMapOfShape edges;
  bool touch = false;
  for (size_t i : chosen) {
    out.faces.push_back(areas.areas.at(i).face);
    for (TopExp_Explorer ex(areas.areas[i].face, TopAbs_EDGE); ex.More(); ex.Next()) {
      auto& u = use[edges.Add(ex.Current())];
      u.push_back(ex.Current());
      touch = touch || u.size() > 1;
    }
  }
  if (touch) {
    // Only the edges with one chosen area bound what they make together.
    TopTools_ListOfShape bounding;
    double reach = 10;
    for (const auto& [_, u] : use) {
      if (u.size() != 1) continue;
      bounding.Append(u[0]);
    }
    BRepAdaptor_Surface plane(out.faces[0]);
    for (const auto& f : out.faces) {
      const BRepAdaptor_Surface a(f);
      for (double x : {a.FirstUParameter(), a.LastUParameter(), a.FirstVParameter(), a.LastVParameter()}) {
        if (std::abs(x) < 1e12) reach = std::max(reach, 2 * std::abs(x));
      }
    }
    out.faces = facesFrom(bounding, {plane.Plane().Position()}, reach);
    if (out.faces.empty()) bad("the chosen areas can't be joined");
  }
  std::erase_if(out.faces, [](const TopoDS_Face& f) { return !(areaOf(f) > 1e-12); });
  TopTools_IndexedMapOfShape used;
  for (const auto& f : out.faces) TopExp::MapShapes(f, TopAbs_EDGE, used);
  for (const auto& e : areas.edges) {
    if (used.Contains(e.edge)) out.edges.push_back(e);
  }
  return out;
}

}  // namespace aiocad::part
