// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/operate.h"

#include <cstdio>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_ListOfStatus.hxx>
#include <BRepCheck_Shell.hxx>
#include <BRepCheck_Solid.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopTools_MapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

namespace aiocad::part::ops {

std::string number(double v) {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return buf;
}

TopoDS_Shape tidy(const TopoDS_Shape& s) {
  const auto solids = subShapes(s, TopAbs_SOLID);
  if (solids.Extent() == 1) return solids(1);
  TopoDS_Compound c;
  BRep_Builder b;
  b.MakeCompound(c);
  for (int i = 1; i <= solids.Extent(); ++i) b.Add(c, solids(i));
  return c;
}

TopoDS_Shape ownEdges(const TopoDS_Shape& shape, const TopTools_IndexedMapOfShape& faces, BRepTools_ReShape& own) {
  TopTools_MapOfShape copied;
  for (int i = 1; i <= faces.Extent(); ++i) {
    for (TopExp_Explorer ex(faces(i), TopAbs_EDGE); ex.More(); ex.Next()) {
      const TopoDS_Shape e = ex.Current().Located(TopLoc_Location()).Oriented(TopAbs_FORWARD);
      if (!copied.Add(e)) continue;
      TopoDS_Shape copy = e.EmptyCopied();
      for (TopoDS_Iterator v(e); v.More(); v.Next()) BRep_Builder().Add(copy, v.Value());
      own.Replace(e, copy);
    }
  }
  return own.Apply(shape);
}

namespace {

// Whether two faces may lie on one surface, or two edges on one curve. Yes if in doubt.
bool mayBeOneFace(const TopoDS_Shape& f, const TopoDS_Shape& g) {
  const BRepAdaptor_Surface a(TopoDS::Face(f), false), b(TopoDS::Face(g), false);
  if (a.GetType() > GeomAbs_Torus || b.GetType() > GeomAbs_Torus) return true;  // it may be a plane, say, in disguise
  if (a.GetType() != b.GetType()) return false;
  return a.GetType() != GeomAbs_Plane || a.Plane().Axis().IsParallel(b.Plane().Axis(), 0.01);
}
bool mayBeOneEdge(const TopoDS_Shape& e, const TopoDS_Shape& f) {
  const BRepAdaptor_Curve a(TopoDS::Edge(e)), b(TopoDS::Edge(f));
  if (a.GetType() > GeomAbs_Circle || b.GetType() > GeomAbs_Circle) return true;
  if (a.GetType() != b.GetType()) return false;
  return a.GetType() != GeomAbs_Line || a.Line().Direction().IsParallel(b.Line().Direction(), 0.01);
}

// The solid to merge faces and edges of. OCCT's merger changes edges where they are, in its "safe
// mode" too: those of the faces it merges, and those of every face beside edges it merges. The solids
// that `s` was made from have the same edges, so such faces get edges of their own.
TopoDS_Shape toMerge(const Solid& s, BRepTools_ReShape& own) {
  TopTools_IndexedMapOfShape faces, inside;
  for (int i = 1; i <= s.edges().Extent(); ++i) {
    const auto at = s.facesAt(s.edges()(i));
    for (size_t j = 1; j < at.size(); ++j) {
      if (!mayBeOneFace(at[0], at[j])) continue;
      faces.Add(at[0]), faces.Add(at[j]);
      inside.Add(s.edges()(i));
    }
  }
  TopTools_IndexedDataMapOfShapeListOfShape around;
  TopExp::MapShapesAndUniqueAncestors(s.shape(), TopAbs_VERTEX, TopAbs_EDGE, around);
  for (int i = 1; i <= around.Extent(); ++i) {
    std::vector<TopoDS_Shape> stay;  // the edges there once the faces are merged
    for (const TopoDS_Shape& e : around(i)) {
      if (!inside.Contains(e) && !BRep_Tool::Degenerated(TopoDS::Edge(e))) stay.push_back(e);
    }
    if (stay.size() != 2 || !mayBeOneEdge(stay[0], stay[1])) continue;
    for (const auto& f : s.facesAt(around.FindKey(i))) faces.Add(f);
  }
  return faces.IsEmpty() ? s.shape() : ownEdges(s.shape(), faces, own);
}

}  // namespace

Solid unify(const Solid& s, const std::string& step) {
  BRepTools_ReShape own;
  ShapeUpgrade_UnifySameDomain u(toMerge(s, own), true, true, false);
  u.Build();
  Past past{own.History()};
  past.h->Merge(u.History());
  return carry(past, tidy(u.Shape()), {&s}, step);
}

bool soundAfter(const Solid& s, const std::vector<const Solid*>& from) {
  if (s.shape().IsNull()) return false;
  const auto solids = subShapes(s.shape(), TopAbs_SOLID), shells = subShapes(s.shape(), TopAbs_SHELL);
  if (solids.IsEmpty()) return false;
  int sides = 0;
  for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) ++sides;
  if (sides != s.faces().Extent()) return false;  // two solids with a wall between them that is no wall
  TopoDS_Compound fresh;
  BRep_Builder b;
  b.MakeCompound(fresh);
  for (int i = 1; i <= s.faces().Extent(); ++i) {
    const TopoDS_Shape& f = s.faces()(i);
    if (std::none_of(from.begin(), from.end(), [&](const Solid* x) { return x->faces().Contains(f); })) b.Add(fresh, f);
  }
  if (!BRepCheck_Analyzer(fresh).IsValid()) return false;
  // OCCT calls faces that meet only within a millimetre or two valid if their edge says so. Its good
  // results stay far below this, whatever their size.
  if (BRep_Tool::MaxTolerance(fresh, TopAbs_EDGE) > 0.1) return false;
  for (int i = 1; i <= shells.Extent(); ++i) {
    BRepCheck_Shell c(TopoDS::Shell(shells(i)));
    if (c.Closed() != BRepCheck_NoError || c.Orientation() != BRepCheck_NoError) return false;
  }
  for (int i = 1; i <= solids.Extent(); ++i) {
    const Handle(BRepCheck_Solid) c = new BRepCheck_Solid(TopoDS::Solid(solids(i)));
    for (const BRepCheck_Status st : c->Status()) {
      if (st != BRepCheck_NoError) return false;
    }
  }
  for (const Solid* x : from) s.learnVolume(*x);
  return s.volume() > 1e-9;
}

Reach reachOf(const TopoDS_Shape& s, const gp_Pnt& o, const gp_Vec& dir) {
  Bnd_Box box;
  BRepBndLib::AddOptimal(s, box, false, false);
  Reach r;
  if (box.IsVoid()) return r;
  double x[2], y[2], z[2];
  box.Get(x[0], y[0], z[0], x[1], y[1], z[1]);
  for (int i = 0; i < 8; ++i) {
    const gp_Vec v(o, gp_Pnt(x[i & 1], y[(i >> 1) & 1], z[i >> 2]));
    r.from = std::min(r.from, v.Dot(dir));
    r.to = std::max(r.to, v.Dot(dir));
    r.across = std::max(r.across, v.Magnitude());
  }
  return r;
}

TopoDS_Compound compoundOf(const std::vector<TopoDS_Face>& faces) {
  TopoDS_Compound c;
  BRep_Builder b;
  b.MakeCompound(c);
  for (const auto& f : faces) b.Add(c, f);
  return c;
}

Profile outline(const ProfileOn& profile, const Frame& frame) {
  Profile p = profile(frame);
  if (p.faces.empty()) bad("the sketch has no closed outline");
  return p;
}

}  // namespace aiocad::part::ops
