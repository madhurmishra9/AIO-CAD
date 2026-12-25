// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/features.h"

#include <algorithm>
#include <cmath>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include "document/geometry.h"
#include "error.h"
#include "part/operate.h"

namespace aiocad::part {

using namespace ops;

namespace {

Solid prism(const Profile& p, const gp_Vec& by, const std::string& step) {
  BRepPrimAPI_MakePrism op(compoundOf(p.faces), by);
  if (!op.IsDone()) bad("the outline can't be extruded");
  return swept(op, p, step, true);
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

Solid draft(const Solid& of, const std::vector<TopoDS_Shape>& sides, const gp_Ax3& neutral, double angle, bool reverse, EntityId id,
            Progress* progress) {
  const std::string failure = std::string(sides.size() == 1 ? "the face" : "the faces") + " can't be slanted by " + number(angle) + "°";
  const std::string step = std::to_string(id);
  const auto once = [&](const Solid& body, const std::vector<TopoDS_Shape>& on) -> Solid {
    BRepOffsetAPI_DraftAngle op(body.shape());
    const gp_Dir pull = reverse ? neutral.Direction().Reversed() : neutral.Direction();
    for (const auto& f : on) {
      const GeomAbs_SurfaceType t = BRepAdaptor_Surface(TopoDS::Face(f)).GetType();
      if (t != GeomAbs_Plane && t != GeomAbs_Cylinder && t != GeomAbs_Cone) bad("only flat, cylindrical and conical faces can be slanted");
      op.Add(TopoDS::Face(f), pull, angle * geom2d::kPi / 180, gp_Pln(neutral));
      if (!op.AddDone()) bad(failure);
    }
    op.Build();
    checkCancel(progress);
    if (!op.IsDone()) bad(failure);
    // OCCT calls slanted faces generated; here they are the same faces, changed.
    struct {
      BRepOffsetAPI_DraftAngle& op;
      TopTools_ListOfShape Modified(const TopoDS_Shape& x) {
        TopTools_ListOfShape out;
        if (const TopoDS_Shape y = op.ModifiedShape(x); !y.IsSame(x)) out.Append(y);
        return out;
      }
      TopTools_ListOfShape Generated(const TopoDS_Shape&) { return {}; }
      bool IsDeleted(const TopoDS_Shape&) { return false; }
    } changed{op};
    Solid s = carry(changed, tidy(op.Shape()), {&body}, step);
    if (!soundAfter(s, {&body})) bad(failure);
    return s;
  };
  return made(failure.c_str(), {&of}, [&] { return unify(unharmed(of, sides, step, once), step); });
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
