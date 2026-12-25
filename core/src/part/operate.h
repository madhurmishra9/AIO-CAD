// SPDX-License-Identifier: GPL-3.0-or-later
// What the features of part/features.h share: naming what an operation made, checking its result,
// and keeping OCCT from changing what it is given. For the files that implement steps.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools_History.hxx>
#include <BRepTools_ReShape.hxx>
#include <BRep_CurveRepresentation.hxx>
#include <BRep_GCurve.hxx>
#include <BRep_ListOfCurveRepresentation.hxx>
#include <BRep_TEdge.hxx>
#include <BRep_TVertex.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopTools_MapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>

#include "error.h"
#include "geom/occt_progress.h"
#include "part/features.h"
#include "part/solid.h"

namespace aiocad::part::ops {

[[noreturn]] inline void bad(const std::string& m) { throw Error(ErrorKind::Geometry, m); }

std::string number(double v);  // "2.5"

inline Handle(geom::OcctProgress) watch(Progress* p) { return new geom::OcctProgress(p, 0, 0); }

// The solids of a result on their own: one solid, or a compound of several.
TopoDS_Shape tidy(const TopoDS_Shape& s);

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

// The shape with edges of their own for some of its faces. `own` then knows what became of what.
TopoDS_Shape ownEdges(const TopoDS_Shape& shape, const TopTools_IndexedMapOfShape& faces, BRepTools_ReShape& own);

// Merges faces that lie on one surface, and edges that lie on one curve.
Solid unify(const Solid& s, const std::string& step);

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
bool soundAfter(const Solid& s, const std::vector<const Solid*>& from);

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
Reach reachOf(const TopoDS_Shape& s, const gp_Pnt& o, const gp_Vec& dir);

TopoDS_Compound compoundOf(const std::vector<TopoDS_Face>& faces);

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

Profile outline(const ProfileOn& profile, const Frame& frame);  // throws if there is none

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

}  // namespace aiocad::part::ops
