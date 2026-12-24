// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/features.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_ListOfStatus.hxx>
#include <BRepCheck_Shell.hxx>
#include <BRepCheck_Solid.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools_History.hxx>
#include <BRepTools_ReShape.hxx>
#include <BRep_CurveRepresentation.hxx>
#include <BRep_GCurve.hxx>
#include <BRep_ListOfCurveRepresentation.hxx>
#include <BRep_TEdge.hxx>
#include <BRep_TVertex.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopTools_MapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include "document/geometry.h"
#include "error.h"
#include "geom/occt_progress.h"

namespace aiocad::part {

namespace {

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::Geometry, m); }

std::string number(double v) {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return buf;
}

Handle(geom::OcctProgress) watch(Progress* p) { return new geom::OcctProgress(p, 0, 0); }

// The solids of a result on their own: one solid, or a compound of several.
TopoDS_Shape tidy(const TopoDS_Shape& s) {
  const auto solids = subShapes(s, TopAbs_SOLID);
  if (solids.Extent() == 1) return solids(1);
  TopoDS_Compound c;
  BRep_Builder b;
  b.MakeCompound(c);
  for (int i = 1; i <= solids.Extent(); ++i) b.Add(c, solids(i));
  return c;
}

// The names on an operation's result: what became of each face, and what was made from what.
// `Op` has OCCT's Modified, Generated and IsDeleted.
template <class Op>
Solid carry(Op& op, const TopoDS_Shape& result, const std::vector<const Solid*>& in, const std::string& step) {
  const auto now = subShapes(result, TopAbs_FACE);
  NamedFaces out;
  TopTools_IndexedMapOfShape known;
  const auto add = [&](const TopoDS_Shape& f, const Names& names) {
    if (f.ShapeType() != TopAbs_FACE || !now.Contains(f)) return;
    out.push_back({f, names});
    known.Add(f);
  };
  for (const Solid* s : in) {
    for (int i = 1; i <= s->faces().Extent(); ++i) {
      const TopoDS_Shape& f = s->faces()(i);
      const TopTools_ListOfShape to = op.Modified(f);
      for (const TopoDS_Shape& t : to) add(t, s->namesOf(f));
      if (to.IsEmpty() && !op.IsDeleted(f)) add(f, s->namesOf(f));
    }
  }
  for (const Solid* s : in) {
    const auto made = [&](const TopTools_IndexedMapOfShape& from) {
      for (int i = 1; i <= from.Extent(); ++i) {
        const TopTools_ListOfShape by = op.Generated(from(i));
        for (const TopoDS_Shape& t : by) {
          if (t.ShapeType() == TopAbs_FACE && !known.Contains(t)) {
            add(t, {shorten(step + "<" + s->name(from(i)) + ">", kMaxFaceName)});
          }
        }
      }
    };
    made(s->faces());
    made(s->edges());
    made(subShapes(s->shape(), TopAbs_VERTEX));
  }
  return Solid(result, out, step);
}

struct Past {
  Handle(BRepTools_History) h;
  TopTools_ListOfShape Modified(const TopoDS_Shape& x) { return h->Modified(x); }
  TopTools_ListOfShape Generated(const TopoDS_Shape& x) { return h->Generated(x); }
  bool IsDeleted(const TopoDS_Shape& x) { return h->IsRemoved(x); }
};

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

// The shape with edges of their own for some of its faces. `own` then knows what became of what.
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

// Merges faces that lie on one surface, and edges that lie on one curve.
Solid unify(const Solid& s, const std::string& step) {
  BRepTools_ReShape own;
  ShapeUpgrade_UnifySameDomain u(toMerge(s, own), true, true, false);
  u.Build();
  Past past{own.History()};
  past.h->Merge(u.History());
  return carry(past, tidy(u.Shape()), {&s}, step);
}

template <class Op>
Solid boolean(const Solid& a, const Solid& b, const std::string& step, Progress* progress) {
  TopTools_ListOfShape as, bs;
  // Each solid on its own: OCCT gets it wrong when one argument's solids touch each other.
  for (const auto& [to, from] : {std::pair{&as, &a}, std::pair{&bs, &b}}) {
    const auto solids = subShapes(from->shape(), TopAbs_SOLID);
    for (int i = 1; i <= solids.Extent(); ++i) to->Append(solids(i));
  }
  Op op;
  op.SetArguments(as);
  op.SetTools(bs);
  op.SetNonDestructive(true);  // the inputs are kept for the next rebuild
  const auto indicator = watch(progress);
  op.Build(indicator->Start());
  checkCancel(progress);
  if (!op.IsDone() || op.HasErrors()) bad("the solids can't be combined");
  return unify(carry(op, tidy(op.Shape()), {&a, &b}, step), step);
}

// sound() of a solid made from others that are: faces that come from them unchanged aren't looked at
// again, only how all of them close up.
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

// Runs one feature on the solids `from`: OCCT's exceptions become ours, and the result is checked.
template <class F>
Solid made(const char* failure, const std::vector<const Solid*>& from, F f) {
  try {
    Solid s = f();
    if (!soundAfter(s, from)) bad(failure);
    return s;
  } catch (const Standard_Failure&) {
    bad(failure);
  }
}

struct Reach {
  double from = HUGE_VAL, to = -HUGE_VAL;  // along the direction, from the frame's origin
  double across = 0;                       // the furthest corner from there
};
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

// Names the faces a prism or a revolution made from each curve and at its ends.
template <class Op>
Solid swept(Op& op, const Profile& p, const std::string& step, bool ends) {
  NamedFaces names;
  for (const auto& e : p.edges) {
    for (const TopAbs_Orientation o : {TopAbs_FORWARD, TopAbs_REVERSED}) {
      for (const TopoDS_Shape& f : op.Generated(e.edge.Oriented(o))) {
        if (f.ShapeType() == TopAbs_FACE) names.push_back({f, {step + "/" + e.curve}});
      }
    }
  }
  if (!ends) {
    // A whole turn of a line square to the axis is a flat face that OCCT doesn't report.
    const auto faces = subShapes(op.Shape(), TopAbs_FACE);
    for (int i = 1; i <= faces.Extent(); ++i) {
      if (std::any_of(names.begin(), names.end(), [&](const auto& n) { return n.first.IsSame(faces(i)); })) continue;
      for (const auto& e : p.edges) {
        const BRepAdaptor_Curve c(e.edge);
        const TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(c.Value((c.FirstParameter() + c.LastParameter()) / 2));
        if (BRepExtrema_DistShapeShape(v, faces(i)).Value() > 1e-6) continue;
        names.push_back({faces(i), {step + "/" + e.curve}});
        break;
      }
    }
  }
  if (ends) {
    for (const auto& f : p.faces) {
      names.push_back({op.FirstShape(f), {step + "/start"}});
      names.push_back({op.LastShape(f), {step + "/end"}});
    }
  }
  return Solid(tidy(op.Shape()), names, step);
}

Solid prism(const Profile& p, const gp_Vec& by, const std::string& step) {
  BRepPrimAPI_MakePrism op(compoundOf(p.faces), by);
  if (!op.IsDone()) bad("the outline can't be extruded");
  return swept(op, p, step, true);
}

Profile outline(const ProfileOn& profile, const Frame& frame) {
  Profile p = profile(frame);
  if (p.faces.empty()) bad("the sketch has no closed outline");
  return p;
}

// The surface of a face, as far as `reach` from the point.
TopoDS_Face extended(const TopoDS_Face& face, const gp_Pnt& from, double reach) {
  const BRepAdaptor_Surface a(face);
  if (a.GetType() == GeomAbs_Plane) {
    gp_Pln p = a.Plane();
    const gp_Vec n(p.Axis().Direction());
    p.SetLocation(from.Translated(n * -gp_Vec(p.Location(), from).Dot(n)));
    const double r = reach * 4;
    return BRepBuilderAPI_MakeFace(p, -r, r, -r, r);
  }
  if (a.GetType() == GeomAbs_Cylinder) {
    const gp_Cylinder c = a.Cylinder();
    const double at = gp_Vec(c.Location(), from).Dot(gp_Vec(c.Axis().Direction())), r = reach * 4;
    return BRepBuilderAPI_MakeFace(c, 0, geom2d::kTwoPi, at - r, at + r);
  }
  if (a.GetType() == GeomAbs_Sphere) return BRepBuilderAPI_MakeFace(a.Sphere());
  bad("it can only go up to a flat, cylindrical or spherical face");
}

Solid upTo(const ProfileOn& profile, const Frame& frame, const gp_Vec& dir, const TopoDS_Face& target,
           const std::string& step, Progress* progress) {
  const Profile p = outline(profile, frame);
  const gp_Pnt o = frame.axes.Location();
  const BRepAdaptor_Surface a(target);
  if (a.GetType() == GeomAbs_Plane && a.Plane().Axis().Direction().IsParallel(gp_Dir(dir), 1e-9)) {
    const double d = gp_Vec(o, a.Plane().Location()).Dot(dir);
    if (d < 1e-7) bad("the face it goes up to isn't in front of the sketch");
    return prism(p, dir * d, step);
  }
  const Reach own = reachOf(compoundOf(p.faces), o, dir), there = reachOf(target, o, dir);
  const double reach = own.across + there.across + 1;
  const Solid whole = prism(p, dir * (2 * reach), step);
  const TopoDS_Face stop = extended(target, o, reach);
  TopTools_ListOfShape objects, tools;
  objects.Append(whole.shape());
  tools.Append(stop);
  BRepAlgoAPI_Splitter op;
  op.SetArguments(objects);
  op.SetTools(tools);
  op.SetNonDestructive(true);
  const auto indicator = watch(progress);
  op.Build(indicator->Start());
  checkCancel(progress);
  if (!op.IsDone() || op.HasErrors()) bad("it can't be cut off at the face it goes up to");
  // The pieces between the sketch and the face. The far end belongs to none of them.
  const Solid cap(stop, {{stop, {step + "/end"}}});
  NamedFaces sides;
  for (int i = 1; i <= whole.faces().Extent(); ++i) {
    const auto& f = whole.faces()(i);
    sides.push_back({f, {whole.name(f) == step + "/end" ? step + "/beyond" : whole.name(f)}});
  }
  const Solid named(whole.shape(), sides);
  const Solid all = carry(op, tidy(op.Shape()), {&named, &cap}, step);
  TopoDS_Compound keep;
  BRep_Builder b;
  b.MakeCompound(keep);
  const auto solids = subShapes(all.shape(), TopAbs_SOLID);
  size_t kept = 0;
  for (int i = 1; i <= solids.Extent(); ++i) {
    bool starts = false, beyond = false;
    const auto faces = subShapes(solids(i), TopAbs_FACE);
    for (int k = 1; k <= faces.Extent(); ++k) {
      starts = starts || all.name(faces(k)) == step + "/start";
      beyond = beyond || all.name(faces(k)) == step + "/beyond";
    }
    if (starts && beyond) bad("the face it goes up to doesn't cover the whole outline");
    if (starts) b.Add(keep, solids(i)), ++kept;
  }
  if (kept == 0) bad("the face it goes up to isn't in front of the sketch");
  NamedFaces names;
  for (int i = 1; i <= all.faces().Extent(); ++i) names.push_back({all.faces()(i), all.namesOf(all.faces()(i))});
  return Solid(tidy(keep), names, step);
}

// The curves, ranges and tolerances of a solid's edges, to put back.
class Kept {
 public:
  explicit Kept(const Solid& s) {
    const auto edges = subShapes(s.shape(), TopAbs_EDGE), vertices = subShapes(s.shape(), TopAbs_VERTEX);
    for (int i = 1; i <= edges.Extent(); ++i) {
      E e{Handle(BRep_TEdge)::DownCast(edges(i).TShape())};
      for (const auto& c : e.edge->Curves()) e.curves.push_back(c), e.copies.push_back(c->Copy());
      e.tolerance = e.edge->Tolerance();
      e.flags = flags(*e.edge);
      edges_.push_back(std::move(e));
    }
    for (int i = 1; i <= vertices.Extent(); ++i) {
      const auto v = Handle(BRep_TVertex)::DownCast(vertices(i).TShape());
      vertices_.push_back({v, v->Pnt(), v->Tolerance()});
    }
  }
  // Whether anything had changed. Curves that were added do no harm and stay.
  bool restore() {
    bool changed = false;
    for (E& e : edges_) {
      const auto& now = e.edge->Curves();
      bool same = e.edge->Tolerance() == e.tolerance && flags(*e.edge) == e.flags;
      for (size_t i = 0; same && i < e.curves.size(); ++i) {
        same = std::find(now.begin(), now.end(), e.curves[i]) != now.end() && alike(e.curves[i], e.copies[i]);
      }
      if (same) continue;
      changed = true;
      e.edge->ChangeCurves().Clear();
      for (const auto& c : e.copies) e.edge->ChangeCurves().Append(c);
      e.edge->Tolerance(e.tolerance);
      e.edge->SameParameter(e.flags[0]), e.edge->SameRange(e.flags[1]), e.edge->Degenerated(e.flags[2]);
    }
    for (const V& v : vertices_) {
      if (v.vertex->Pnt().IsEqual(v.at, 0) && v.vertex->Tolerance() == v.tolerance) continue;
      changed = true;
      v.vertex->Pnt(v.at), v.vertex->Tolerance(v.tolerance);
    }
    return changed;
  }

 private:
  using Curve = Handle(BRep_CurveRepresentation);
  struct E {
    Handle(BRep_TEdge) edge;
    std::vector<Curve> curves, copies;  // they are changed in place too
    double tolerance = 0;
    std::array<bool, 3> flags{};
  };
  struct V {
    Handle(BRep_TVertex) vertex;
    gp_Pnt at;
    double tolerance;
  };
  static std::array<bool, 3> flags(const BRep_TEdge& e) { return {e.SameParameter(), e.SameRange(), e.Degenerated()}; }
  static bool alike(const Curve& a, const Curve& b) {
    const auto p = Handle(BRep_GCurve)::DownCast(a), q = Handle(BRep_GCurve)::DownCast(b);
    if (!p.IsNull() && (p->First() != q->First() || p->Last() != q->Last())) return false;
    if (a->IsCurve3D() && a->Curve3D() != b->Curve3D()) return false;
    if (a->IsCurveOnSurface() && a->PCurve() != b->PCurve()) return false;
    if (a->IsCurveOnClosedSurface() && a->PCurve2() != b->PCurve2()) return false;
    return !a->IsRegularity() || a->Continuity() == b->Continuity();
  }
  std::vector<E> edges_;
  std::vector<V> vertices_;
};

// `f` on a body and some of its faces or edges. OCCT's roundings and shells may change the edges of
// the body they are given, also when they fail, and the body is still needed. If so its edges are put
// back, and `f` gets a body with edges of its own.
template <class F>
Solid unharmed(const Solid& body, const std::vector<TopoDS_Shape>& picked, const std::string& step, F f) {
  Kept kept(body);
  try {
    Solid s = f(body, picked);
    if (!kept.restore()) return s;
  } catch (...) {
    kept.restore();
    throw;
  }
  Past past;
  BRepTools_ReShape own;
  const TopoDS_Shape copy = ownEdges(body.shape(), body.faces(), own);
  past.h = own.History();
  const Solid mine = carry(past, copy, {&body}, step);
  std::vector<TopoDS_Shape> there;
  for (const auto& p : picked) there.push_back(own.Apply(p));
  Solid s = f(mine, there);
  if (!sound(s.shape())) bad("failed");  // all of it: faces of the copy may have changed
  return s;
}

// Faces whose inward offset by `t` would vanish: convex roundings no larger than that.
TopTools_ListOfShape vanishing(const Solid& s, double t) {
  TopTools_ListOfShape out;
  for (int i = 1; i <= s.faces().Extent(); ++i) {
    const TopoDS_Face& f = TopoDS::Face(s.faces()(i));
    const BRepAdaptor_Surface a(f);
    double r = HUGE_VAL;
    gp_Pnt centre;
    gp_Pnt p;
    gp_Vec u, v;
    a.D1((a.FirstUParameter() + a.LastUParameter()) / 2, (a.FirstVParameter() + a.LastVParameter()) / 2, p, u, v);
    if (a.GetType() == GeomAbs_Cylinder) {
      const gp_Ax1 axis = a.Cylinder().Axis();
      r = a.Cylinder().Radius();
      centre = axis.Location().Translated(gp_Vec(axis.Direction()) * gp_Vec(axis.Location(), p).Dot(gp_Vec(axis.Direction())));
    } else if (a.GetType() == GeomAbs_Torus) {
      const gp_Torus k = a.Torus();
      r = k.MinorRadius();
      gp_Vec out2(k.Location(), p);
      const gp_Vec n(k.Axis().Direction());
      out2 -= n * out2.Dot(n);
      if (out2.Magnitude() < 1e-9) continue;
      centre = k.Location().Translated(out2.Normalized() * k.MajorRadius());
    } else if (a.GetType() == GeomAbs_Sphere) {
      r = a.Sphere().Radius();
      centre = a.Sphere().Location();
    } else {
      continue;
    }
    if (r > t + 1e-6) continue;
    if (a.GetType() == GeomAbs_Cylinder && a.LastUParameter() - a.FirstUParameter() > geom2d::kTwoPi - 1e-6) continue;
    gp_Vec n = u.Crossed(v);
    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
    if (n.Dot(gp_Vec(centre, p)) > 0) out.Append(f);
  }
  return out;
}

// OCCT's shell, with sharp corners inside if it can, else with rounded ones (still `t` thick).
// Without an error it may return a broken solid, or one that it didn't hollow out.
Solid thicken(const Solid& s, const std::vector<TopoDS_Shape>& open, double t, const std::string& step,
              const std::string& failure, Progress* progress) {
  if (subShapes(s.shape(), TopAbs_SOLID).Extent() != 1) bad("only a body in one piece can be hollowed out");
  TopTools_ListOfShape faces;
  for (const auto& f : open) faces.Append(f);
  const double before = s.volume();
  for (const GeomAbs_JoinType join : {GeomAbs_Intersection, GeomAbs_Arc}) {
    try {
      BRepOffsetAPI_MakeThickSolid op;
      const auto indicator = watch(progress);
      op.MakeThickSolidByJoin(s.shape(), faces, -t, 1e-4, BRepOffset_Skin, false, false, join, false, indicator->Start());
      checkCancel(progress);
      if (!op.IsDone()) continue;
      Solid out = carry(op, tidy(op.Shape()), {&s}, step);
      if (soundAfter(out, {&s}) && out.volume() < before * (1 - 1e-9)) return out;
    } catch (const Standard_Failure&) {
    }
  }
  bad(failure);
}

template <class Op>
Solid edgeFeature(const Solid& body, const std::vector<TopoDS_Shape>& edges, double size, EntityId step, Progress* progress,
                  const char* what) {
  const auto once = [&](const Solid& body, const std::vector<TopoDS_Shape>& on) {
    Op op(body.shape());
    for (const auto& e : on) {
      if (op.Contour(TopoDS::Edge(e)) == 0) op.Add(size, TopoDS::Edge(e));  // else a tangent neighbour brought it in
    }
    op.Build();
    checkCancel(progress);
    if (!op.IsDone()) bad("failed");
    Solid s = carry(op, tidy(op.Shape()), {&body}, std::to_string(step));
    if (!soundAfter(s, {&body})) bad("failed");
    return s;
  };
  const auto run = [&](const std::vector<TopoDS_Shape>& on) { return unharmed(body, on, std::to_string(step), once); };
  const auto fails = [&](const std::vector<TopoDS_Shape>& on) {
    try {
      run(on);
      return false;
    } catch (const Standard_Failure&) {
      return true;
    } catch (const Error& e) {
      if (e.kind() == ErrorKind::Cancelled) throw;
      return true;
    }
  };
  try {
    return run(edges);
  } catch (const Standard_Failure&) {
  } catch (const Error& e) {
    if (e.kind() == ErrorKind::Cancelled) throw;
  }
  std::vector<size_t> guilty;
  if (edges.size() > 1 && edges.size() <= 100) {
    for (size_t i = 0; i < edges.size(); ++i) {
      if (fails({edges[i]})) guilty.push_back(i);
    }
  }
  const std::string by = std::string(what) + " by " + number(size) + " mm";
  if (edges.size() == 1) throw EdgeError("the edge can't be " + by, {0});
  if (guilty.empty()) throw EdgeError("the edges can't be " + by + " together, only one by one", {});
  throw EdgeError(std::to_string(guilty.size()) + " of the " + std::to_string(edges.size()) + " edges can't be " + by, guilty);
}

}  // namespace

double volumeOf(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s, g);
  return g.Mass();
}

bool sound(const TopoDS_Shape& s) {
  return !s.IsNull() && subShapes(s, TopAbs_SOLID).Extent() > 0 && BRepCheck_Analyzer(s).IsValid() && volumeOf(s) > 1e-9;
}

Solid extrude(const ProfileOn& profile, const Frame& frame, const Extent& e, const Solid* body, EntityId id,
              Progress* progress) {
  return made("the outline can't be extruded", {}, [&] {
    const std::string step = std::to_string(id);
    const gp_Vec dir = gp_Vec(frame.axes.Direction()) * (e.reverse ? -1.0 : 1.0);
    if (e.kind == Extent::ToFace) return unify(upTo(profile, frame, dir, *e.target, step, progress), step);
    if (e.kind == Extent::Symmetric) {
      const Frame back = frame.moved((e.reverse ? 0.5 : -0.5) * e.length);
      return unify(prism(outline(profile, back), dir * e.length, step), step);
    }
    double length = e.length;
    if (e.kind == Extent::Through) {
      if (!body) bad("there is no body to go through");
      const Reach r = reachOf(body->shape(), frame.axes.Location(), dir);
      if (r.to < 1e-6) bad("the body is on the other side of the sketch");
      length = r.to + std::max(1.0, 0.01 * r.to);
    }
    return unify(prism(outline(profile, frame), dir * length, step), step);
  });
}

Solid revolve(const ProfileOn& profile, const Frame& frame, const gp_Ax1& axis, double angle, bool symmetric, bool reverse,
              EntityId id) {
  return made("the outline can't be turned about that line", {}, [&] {
    const std::string step = std::to_string(id);
    const gp_Ax1 about = reverse ? axis.Reversed() : axis;
    const double a = angle * geom2d::kPi / 180;
    const bool full = angle >= 360 - 1e-9;
    Frame from = frame;
    if (symmetric && !full) from.axes.Rotate(about, -a / 2);
    const Profile p = outline(profile, from);
    // All of it on one side of the axis.
    const gp_Vec side = gp_Vec(from.axes.Direction()).Crossed(gp_Vec(about.Direction()));
    double least = 0, most = 0;
    for (const auto& e : p.edges) {
      const BRepAdaptor_Curve c(e.edge);
      for (int i = 0; i <= 32; ++i) {
        const gp_Pnt q = c.Value(c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * i / 32);
        const double d = gp_Vec(about.Location(), q).Dot(side);
        least = std::min(least, d), most = std::max(most, d);
      }
    }
    if (least < -1e-6 && most > 1e-6) bad("the outline crosses the line it turns about");
    BRepPrimAPI_MakeRevol op = full ? BRepPrimAPI_MakeRevol(compoundOf(p.faces), about)
                                    : BRepPrimAPI_MakeRevol(compoundOf(p.faces), about, a);
    if (!op.IsDone()) bad("the outline can't be turned about that line");
    return unify(swept(op, p, step, !full), step);
  });
}

Solid combine(const Solid& body, const Solid& tool, Result result, EntityId id, Progress* progress) {
  return made(result == Result::Cut ? "nothing would be left of the body" : "the solids can't be combined", {&body, &tool}, [&] {
    const std::string step = std::to_string(id);
    if (result == Result::Add) return boolean<BRepAlgoAPI_Fuse>(body, tool, step, progress);
    Solid s = result == Result::Cut ? boolean<BRepAlgoAPI_Cut>(body, tool, step, progress)
                                    : boolean<BRepAlgoAPI_Common>(body, tool, step, progress);
    const bool empty = subShapes(s.shape(), TopAbs_SOLID).IsEmpty();
    if (result == Result::Keep && empty) bad("the solids don't overlap");
    if (result == Result::Cut && !empty) {
      const double before = body.volume();
      s.learnVolume(body);
      s.learnVolume(tool);
      if (std::abs(before - s.volume()) <= 1e-9 * before) bad("there is nothing to cut: it doesn't reach the body");
    }
    return s;
  });
}

std::optional<Solid> behind(const Solid& body, const gp_Ax3& plane, Progress* progress) {
  const Reach r = reachOf(body.shape(), plane.Location(), gp_Vec(plane.Direction()));
  const double tiny = 1e-7;
  if (r.to <= tiny) return body;
  if (r.from >= -tiny) return std::nullopt;
  return made("the part can't be cut there", {&body}, [&] {
    // A block in front of the plane, wide enough for all of it.
    const double side = 2 * r.across + 10, high = r.to + 5;
    const gp_Ax2 at(plane.Location().Translated(gp_Vec(plane.XDirection()) * (-side / 2) + gp_Vec(plane.YDirection()) * (-side / 2)),
                    plane.Direction(), plane.XDirection());
    BRepPrimAPI_MakeBox box(at, side, side, high);
    const Solid block(box.Solid(), {{box.BottomFace(), {kCutFace}}}, "0");
    TopTools_ListOfShape as, bs;
    const auto solids = subShapes(body.shape(), TopAbs_SOLID);
    for (int i = 1; i <= solids.Extent(); ++i) as.Append(solids(i));
    bs.Append(block.shape());
    BRepAlgoAPI_Cut op;
    op.SetArguments(as);
    op.SetTools(bs);
    op.SetNonDestructive(true);
    const auto indicator = watch(progress);
    op.Build(indicator->Start());
    checkCancel(progress);
    if (!op.IsDone() || op.HasErrors()) bad("the part can't be cut there");
    return carry(op, tidy(op.Shape()), {&body, &block}, "0");
  });
}

Solid fillet(const Solid& body, const std::vector<TopoDS_Shape>& edges, double radius, EntityId step, Progress* progress) {
  return edgeFeature<BRepFilletAPI_MakeFillet>(body, edges, radius, step, progress, "rounded");
}

Solid chamfer(const Solid& body, const std::vector<TopoDS_Shape>& edges, double distance, EntityId step, Progress* progress) {
  return edgeFeature<BRepFilletAPI_MakeChamfer>(body, edges, distance, step, progress, "chamfered");
}

Solid shell(const Solid& of, const std::vector<TopoDS_Shape>& sides, double t, EntityId id, Progress* progress) {
  const std::string failure = "walls of " + number(t) + " mm can't be made here";
  const std::string step = std::to_string(id);
  const auto once = [&](const Solid& body, const std::vector<TopoDS_Shape>& open) -> Solid {
    // OCCT can't offset a rounding to nothing. Hollow out the body without those, and keep what is
    // inside the body as it is.
    const TopTools_ListOfShape gone = vanishing(body, t);
    if (gone.IsEmpty()) return thicken(body, open, t, step, failure, progress);
    BRepAlgoAPI_Defeaturing d;
    d.SetShape(body.shape());
    d.AddFacesToRemove(gone);
    d.Build();
    checkCancel(progress);
    if (!d.IsDone() || d.HasErrors()) bad(failure);
    const Solid plain = carry(d, tidy(d.Shape()), {&body}, step);
    std::vector<TopoDS_Shape> faces;
    for (const auto& f : open) {
      const TopTools_ListOfShape to = d.Modified(f);
      if (to.IsEmpty() && !d.IsDeleted(f)) faces.push_back(f);
      for (const TopoDS_Shape& x : to) faces.push_back(x);
    }
    if (faces.empty()) bad(failure);
    const Solid thick = thicken(plain, faces, t, step, failure, progress);
    Solid s = boolean<BRepAlgoAPI_Common>(body, thick, step, progress);
    s.learnVolume(body);
    if (!(s.volume() < body.volume() * (1 - 1e-9))) bad(failure);
    return s;
  };
  return made(failure.c_str(), {&of}, [&] { return unharmed(of, sides, step, once); });
}

}  // namespace aiocad::part
