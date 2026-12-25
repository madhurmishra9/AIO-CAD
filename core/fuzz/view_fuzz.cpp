// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the lines of views (ADR-022) on random parts (part_tree.h). Places along the part's sharp
// edges are looked at with rays against the exact surfaces, which the views don't use: where the
// rays leave no doubt, an edge in sight must be drawn as such, and one that is covered must not.
// Needs OCCT, so it isn't in the model-only build.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Geom2d_Curve.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Lin.hxx>

#include "document/document.h"
#include "document/sheets.h"
#include "error.h"
#include "part/build.h"
#include "part/features.h"
#include "part/view.h"
#include "part_tree.h"

using namespace aiocad;
using namespace aiocad::part;
using geom2d::Vec2;
using sheet::PartLine;

namespace {

// AIOCAD_VIEW_FUZZ_COUNT=1: report and go on, to see how many places disagree.
const bool kCount = std::getenv("AIOCAD_VIEW_FUZZ_COUNT") != nullptr;

void wrong(const char* what, const std::string& where, Vec2 at, double size) {
  std::fprintf(stderr, "view_fuzz: %s: %s at %.6g, %.6g (size %.6g)\n", what, where.c_str(), at.x, at.y, size);
  if (!kCount) __builtin_trap();
}

class Rays {
 public:
  Rays(const std::vector<ViewBody>& bodies, const doc::Axes& a)
      : x_(a.x[0], a.x[1], a.x[2]), y_(a.y[0], a.y[1], a.y[2]), z_(a.z[0], a.z[1], a.z[2]) {
    TopoDS_Compound all;
    BRep_Builder b;
    b.MakeCompound(all);
    Bnd_Box box;
    for (const ViewBody& v : bodies) {
      b.Add(all, v.solid->shape());
      BRepBndLib::Add(v.solid->shape(), box, false);
    }
    size = std::sqrt(box.SquareExtent());
    hits_.Load(all, 1e-7);
  }
  Vec2 flat(const gp_XYZ& p) const { return {p.Dot(x_), p.Dot(y_)}; }
  double depth(const gp_XYZ& p) const { return p.Dot(z_); }

  enum Sight { Seen, Covered, Doubtful };
  // Is a place on an edge in sight from anywhere round it?
  Sight look(const gp_XYZ& p) {
    bool seen = true, covered = true;
    for (const double part : {2e-5, 2e-4, 1e-3, 3e-3}) {
      const double d = part * size;
      bool open = false;
      for (int k = 0; k < 16 && (seen || covered); ++k) {
        const double a = (k + 0.37) * geom2d::kPi / 8;
        const double before = first(p + x_ * (d * std::cos(a)) + y_ * (d * std::sin(a))) - depth(p);
        open = open || before < 0.02 * d;
        covered = covered && before > 4e-3 * size;
      }
      seen = seen && open;
    }
    return seen ? Seen : covered ? Covered : Doubtful;
  }
  double size = 1;

 private:
  // How near the first thing on the line of sight through a place is.
  double first(const gp_XYZ& p) {
    const gp_XYZ from = p + z_ * (4 * size);
    hits_.Perform(gp_Lin(gp_Pnt(from), gp_Dir(z_ * -1.0)), -size, 9 * size);
    double t = std::numeric_limits<double>::infinity();
    for (int i = 1; hits_.IsDone() && i <= hits_.NbPnt(); ++i) t = std::min(t, hits_.WParameter(i));
    return depth(from) - t;
  }
  gp_XYZ x_, y_, z_;
  IntCurvesFace_ShapeIntersector hits_;
};

std::optional<gp_XYZ> normal(const TopoDS_Edge& e, const TopoDS_Face& f, double part) {
  double t0, t1;
  const auto c = BRep_Tool::CurveOnSurface(e, f, t0, t1);
  if (c.IsNull()) return std::nullopt;
  const gp_Pnt2d at = c->Value(t0 + (t1 - t0) * part);
  gp_Pnt p;
  gp_Vec u, v;
  BRepAdaptor_Surface(f, false).D1(at.X(), at.Y(), p, u, v);
  gp_XYZ n = (u ^ v).XYZ();
  if (n.Modulus() < 1e-12) return std::nullopt;
  return n.Normalized() * (f.Orientation() == TopAbs_REVERSED ? -1 : 1);
}

// Two faces meet there at an angle of more than about 5°.
bool sharp(const Solid& s, const TopoDS_Edge& e) {
  const auto faces = s.facesAt(e);
  if (faces.size() != 2 || faces[0].IsSame(faces[1])) return false;
  for (const double part : {0.1, 0.5, 0.9}) {
    const auto a = normal(e, TopoDS::Face(faces[0]), part), b = normal(e, TopoDS::Face(faces[1]), part);
    if (!a || !b || a->Dot(*b) > 0.996) return false;
  }
  return true;
}

double distance(const PartLine& l, const std::vector<Vec2>& stroke, Vec2 p) {
  if (l.points.empty()) return geom2d::closest(l.curve, p).distance;
  double best = std::numeric_limits<double>::infinity();
  for (size_t i = 0; i + 1 < stroke.size(); ++i) {
    const Vec2 d = stroke[i + 1] - stroke[i];
    const double t = std::clamp(geom2d::dot(p - stroke[i], d) / std::max(1e-300, geom2d::dot(d, d)), 0.0, 1.0);
    best = std::min(best, geom2d::dist(stroke[i] + d * t, p));
  }
  return best;
}

bool same(const sheet::PartView& a, const sheet::PartView& b) {
  if (a.lines.size() != b.lines.size() || a.sources != b.sources || a.meanings != b.meanings) return false;
  for (size_t i = 0; i < a.lines.size(); ++i) {
    if (a.lines[i].hidden != b.lines[i].hidden || a.lines[i].kind != b.lines[i].kind || a.lines[i].source != b.lines[i].source) return false;
  }
  return true;
}

void check(const std::vector<ViewBody>& given, const doc::Axes& axes, std::optional<double> cut) {
  Views views;
  const auto v = views.draw(given, axes, cut);
  if (!same(*v, *Views().draw(given, axes, cut))) wrong("another view from nothing", "", {}, 0);
  std::vector<ViewBody> bodies = given;
  if (cut) {
    if (!v->message.empty()) return;  // it says that it can't
    bodies.clear();
    const auto o = axes.at({0, 0}, *cut);
    const gp_Ax3 at(gp_Pnt(o[0], o[1], o[2]), gp_Dir(axes.z[0], axes.z[1], axes.z[2]), gp_Dir(axes.x[0], axes.x[1], axes.x[2]));
    for (const ViewBody& b : given) {
      if (auto left = behind(*b.solid, at)) bodies.push_back({b.id, std::make_shared<const Solid>(std::move(*left))});
    }
  }
  if (bodies.empty()) {
    if (!v->lines.empty()) wrong("lines of nothing", "", {}, 0);
    return;
  }
  Rays rays(bodies, axes);
  const double tol = 1e-4 * rays.size;
  std::vector<std::vector<Vec2>> strokes;
  for (const PartLine& l : v->lines) {
    strokes.push_back(l.stroke(tol / 10));
    for (const Vec2 p : strokes.back()) {
      if (!std::isfinite(p.x) || !std::isfinite(p.y)) wrong("a line to nowhere", "", p, rays.size);
    }
    if (l.source >= v->sources.size()) wrong("a line of nothing", "", {}, rays.size);
  }
  for (const ViewBody& b : bodies) {
    const auto& edges = b.solid->edges();
    for (int i = 1; i <= std::min(edges.Extent(), 60); ++i) {
      const TopoDS_Edge e = TopoDS::Edge(edges(i));
      if (!sharp(*b.solid, e)) continue;
      const auto ref = b.solid->refer(e, b.id);
      const BRepAdaptor_Curve c(e);
      constexpr int n = 9;
      std::vector<Vec2> at;
      std::vector<Rays::Sight> sight;
      for (int k = 0; k < n; ++k) {
        const gp_XYZ p = c.Value(c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * (k + 0.61) / n).XYZ();
        at.push_back(rays.flat(p));
        sight.push_back(rays.look(p));
      }
      // Seen end on it isn't drawn; and a ring from the side has its back behind its front.
      double length = 0;
      for (int k = 0; k + 1 < n; ++k) length += geom2d::dist(at[size_t(k)], at[size_t(k) + 1]);
      if (length < 1e-2 * rays.size) continue;
      const bool folded = c.GetType() != GeomAbs_Line;
      for (size_t k = 0; k < at.size(); ++k) {
        if (sight[k] == Rays::Doubtful) continue;
        bool drawn = false, shown = false, changing = false;
        for (size_t j = 0; j < v->lines.size(); ++j) {
          const PartLine& l = v->lines[j];
          const bool own = v->sources[l.source] == ref;
          const double away = distance(l, strokes[j], at[k]);
          // Close to where it goes behind something: that place is only as exact as the triangles.
          changing = changing || (own && l.hidden == (sight[k] == Rays::Covered) && away < 1.5e-3 * rays.size);
          if (away > tol) continue;
          drawn = true;
          shown = shown || (!l.hidden && (sight[k] == Rays::Seen || (own && !folded)));
        }
        if (!drawn) wrong("an edge isn't drawn", ref.name, at[k], rays.size);
        else if (sight[k] == Rays::Seen && !shown && !changing) wrong("an edge in sight is drawn hidden", ref.name, at[k], rays.size);
        else if (sight[k] == Rays::Covered && shown && !changing) wrong("a covered edge is drawn in sight", ref.name, at[k], rays.size);
      }
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader r{data, size};
  doc::Document d;
  Builder builder;
  PartPtr state = builder.build(d.snapshot());
  const auto change = [&](auto&& f) {
    try {
      d.begin("fuzz");
      f();
      d.commit();
    } catch (const Error&) {
      if (d.inTransaction()) d.abort();
      return;
    }
    state = builder.build(d.snapshot());
  };
  makeTree(r, d, builder, state, 8, change, [] {});
  std::vector<ViewBody> bodies;
  for (const auto& [id, solid] : state->bodies) bodies.push_back({id, solid});
  if (bodies.empty()) return -1;
  const uint8_t which = size ? data[size - 1] : 0;
  const char* const names[] = {"front", "top", "left", "back", "bottom", "right"};
  const doc::Axes straight = *doc::axesNamed(names[which % 6]);
  try {
    check(bodies, straight, {});
    check(bodies, *doc::axesNamed("iso"), {});
    check(bodies, straight, which / 6 * 1.0 - 20.3);
  } catch (const Standard_Failure&) {  // of the rays
    return -1;
  }
  return 0;
}
