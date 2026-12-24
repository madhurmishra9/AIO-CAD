// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <string>
#include <tuple>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTopAdaptor_FClass2d.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <ElSLib.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <Poly_Triangulation.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>

#include "error.h"
#include "geom2d/edit.h"
#include "part/features.h"
#include "part/project.h"

namespace aiocad::part {

using geom2d::Vec2;
using sheet::PartLine;

namespace {

constexpr double kPi = geom2d::kPi;

struct P3 {
  double x = 0, y = 0, z = 0;  // of a view: right, up and towards the viewer
};
P3 mix(const P3& a, const P3& b, double t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; }
Vec2 flat(const P3& p) { return {p.x, p.y}; }

struct Seen {  // space as a view has it
  gp_XYZ x, y, z;
  explicit Seen(const doc::Axes& a) : x(a.x[0], a.x[1], a.x[2]), y(a.y[0], a.y[1], a.y[2]), z(a.z[0], a.z[1], a.z[2]) {}
  P3 operator()(const gp_XYZ& p) const { return {p.Dot(x), p.Dot(y), p.Dot(z)}; }
  Frame frame() const { return {gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(z), gp_Dir(x))}; }
};

// Cells over a rectangle, with the numbers of what lies in them.
class Grid {
 public:
  Grid(const geom2d::Box2& b, int n) : at_(b.min) {
    cell_ = std::max({b.max.x - b.min.x, b.max.y - b.min.y, 1e-9}) / n;
    nx_ = int((b.max.x - b.min.x) / cell_) + 1;
    ny_ = int((b.max.y - b.min.y) / cell_) + 1;
    cells_.resize(size_t(nx_) * size_t(ny_));
  }
  template <class F>
  void cells(double x0, double y0, double x1, double y1, F f) {
    for (int y = iy(y0); y <= iy(y1); ++y) {
      for (int x = ix(x0); x <= ix(x1); ++x) f(cells_[size_t(y) * size_t(nx_) + size_t(x)]);
    }
  }
  const std::vector<uint32_t>& at(double x, double y) const { return cells_[size_t(iy(y)) * size_t(nx_) + size_t(ix(x))]; }
  std::vector<std::vector<uint32_t>>& all() { return cells_; }

 private:
  int ix(double x) const { return int(std::clamp((x - at_.x) / cell_, 0.0, double(nx_ - 1))); }
  int iy(double y) const { return int(std::clamp((y - at_.y) / cell_, 0.0, double(ny_ - 1))); }
  Vec2 at_;
  double cell_ = 1;
  int nx_ = 1, ny_ = 1;
  std::vector<std::vector<uint32_t>> cells_;
};

// The outward normal of a face at a point of its surface; zero where it has none.
gp_XYZ normalAt(const BRepAdaptor_Surface& s, double u, double v, bool reversed) {
  gp_Pnt p;
  gp_Vec du, dv;
  s.D1(u, v, p, du, dv);
  const gp_Vec n = du ^ dv;
  const double m = n.Magnitude();
  if (m < 1e-14) return {0, 0, 0};
  return n.XYZ() * ((reversed ? -1 : 1) / m);
}

}  // namespace

// A solid ready to be looked at from anywhere.
struct Views::Model {
  struct EdgeOf {
    TopoDS_Edge edge;
    std::vector<gp_XYZ> points;
    bool smooth = false;
    std::vector<gp_XYZ> normals;  // of its faces along it, if smooth
    int index = 0;                // in Solid::edges()
    bool cut = false;             // of a cut face
    bool seam = false;            // only divides one surface into faces
  };
  struct Tri {
    gp_XYZ a, b, c;  // anticlockwise seen from outside
  };
  SolidPtr solid;
  TopoDS_Shape shape;  // a copy: OCCT keeps meshes inside shapes, and the original has its own
  double size = 0;
  std::vector<EdgeOf> edges;
  std::vector<Tri> tris;
  std::vector<std::pair<TopoDS_Face, int>> round;  // faces that aren't flat, by Solid::faces()
  std::vector<TopoDS_Face> cutFaces;
};

Views::Views() = default;
Views::~Views() = default;

namespace {

bool same(const std::vector<ViewBody>& a, const std::vector<ViewBody>& b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const ViewBody& x, const ViewBody& y) { return x.id == y.id && x.solid == y.solid; });
}

// Do two faces go over into each other along an edge? With `normals` along it.
bool smoothAt(const TopoDS_Edge& e, const TopoDS_Face& f, const TopoDS_Face& g, std::vector<gp_XYZ>* normals) {
  double t0, t1, s0, s1;
  const auto p = BRep_Tool::CurveOnSurface(e, f, t0, t1), q = BRep_Tool::CurveOnSurface(e, g, s0, s1);
  if (p.IsNull() || q.IsNull()) return false;
  const BRepAdaptor_Surface a(f, false), b(g, false);
  for (const double k : {0.07, 0.29, 0.5, 0.71, 0.93}) {
    const gp_Pnt2d u = p->Value(t0 + (t1 - t0) * k), v = q->Value(s0 + (s1 - s0) * k);
    const gp_XYZ n = normalAt(a, u.X(), u.Y(), f.Orientation() == TopAbs_REVERSED);
    const gp_XYZ m = normalAt(b, v.X(), v.Y(), g.Orientation() == TopAbs_REVERSED);
    if (n.Dot(m) < std::cos(1.0 * kPi / 180)) return false;
    normals->push_back(n);
  }
  return true;
}

// Are both faces pieces of one surface, as a hole that was cut along its length?
bool oneSurface(const TopoDS_Face& f, const TopoDS_Face& g, double tolerance) {
  TopLoc_Location lf, lg;
  if (BRep_Tool::Surface(f, lf) == BRep_Tool::Surface(g, lg) && lf == lg) return true;
  const BRepAdaptor_Surface a(f, false), b(g, false);
  if (a.GetType() != b.GetType()) return false;
  const double turn = 1e-6;
  const auto coaxial = [&](const gp_Ax1& p, const gp_Ax1& q) { return p.IsCoaxial(q, turn, tolerance) || p.IsCoaxial(q.Reversed(), turn, tolerance); };
  switch (a.GetType()) {
    case GeomAbs_Plane:
      return a.Plane().Axis().IsParallel(b.Plane().Axis(), turn) && a.Plane().Distance(b.Plane().Location()) < tolerance;
    case GeomAbs_Cylinder:
      return coaxial(a.Cylinder().Axis(), b.Cylinder().Axis()) && std::abs(a.Cylinder().Radius() - b.Cylinder().Radius()) < tolerance;
    case GeomAbs_Cone:
      return coaxial(a.Cone().Axis(), b.Cone().Axis()) && a.Cone().Apex().Distance(b.Cone().Apex()) < tolerance &&
             std::abs(std::abs(a.Cone().SemiAngle()) - std::abs(b.Cone().SemiAngle())) < turn;
    case GeomAbs_Sphere:
      return a.Sphere().Location().Distance(b.Sphere().Location()) < tolerance && std::abs(a.Sphere().Radius() - b.Sphere().Radius()) < tolerance;
    case GeomAbs_Torus:
      return coaxial(a.Torus().Axis(), b.Torus().Axis()) && a.Torus().Location().Distance(b.Torus().Location()) < tolerance &&
             std::abs(a.Torus().MajorRadius() - b.Torus().MajorRadius()) < tolerance &&
             std::abs(a.Torus().MinorRadius() - b.Torus().MinorRadius()) < tolerance;
    default:
      return false;
  }
}

}  // namespace

Views::ModelPtr Views::modelOf(const SolidPtr& solid, Progress* progress) {
  const auto it = std::find_if(models_.begin(), models_.end(), [&](const ModelPtr& m) { return m->solid == solid; });
  if (it != models_.end()) {
    std::rotate(models_.begin(), it, it + 1);
    return models_.front();
  }
  checkCancel(progress);
  auto m = std::make_shared<Model>();
  m->solid = solid;
  m->shape = BRepBuilderAPI_Copy(solid->shape(), false, false).Shape();
  const auto faces = subShapes(m->shape, TopAbs_FACE), edges = subShapes(m->shape, TopAbs_EDGE);
  if (faces.Extent() != solid->faces().Extent()) throw Error(ErrorKind::Internal, "a copy of a solid differs from it");
  geom2d::Box2 xy, z;
  for (TopExp_Explorer v(m->shape, TopAbs_VERTEX); v.More(); v.Next()) {
    const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(v.Current()));
    xy.add(Vec2{p.X(), p.Y()}), z.add(Vec2{p.Z(), 0});
  }
  {
    // Rough first, for the size of what has few corners (a ball).
    BRepMesh_IncrementalMesh(m->shape, 1.0, true, 0.5);
    for (int i = 1; i <= faces.Extent(); ++i) {
      TopLoc_Location l;
      const auto t = BRep_Tool::Triangulation(TopoDS::Face(faces(i)), l);
      for (int k = 1; !t.IsNull() && k <= t->NbNodes(); ++k) {
        const gp_Pnt p = t->Node(k).Transformed(l);
        xy.add(Vec2{p.X(), p.Y()}), z.add(Vec2{p.Z(), 0});
      }
    }
  }
  if (xy.empty()) return m;
  m->size = std::max(1e-3, std::hypot(xy.diagonal(), z.max.x - z.min.x));
  checkCancel(progress);
  BRepMesh_IncrementalMesh(m->shape, m->size * 1.5e-4, false, 0.15);
  checkCancel(progress);

  for (int i = 1; i <= faces.Extent(); ++i) {
    const TopoDS_Face f = TopoDS::Face(faces(i));
    const BRepAdaptor_Surface s(f, false);
    if (s.GetType() != GeomAbs_Plane) m->round.push_back({f, i});
    if (solid->namesOf(solid->faces()(i))[0] == kCutFace) m->cutFaces.push_back(f);
    TopLoc_Location l;
    const auto t = BRep_Tool::Triangulation(f, l);
    if (t.IsNull()) continue;
    const bool turned = f.Orientation() == TopAbs_REVERSED;
    std::vector<gp_XYZ> nodes(size_t(t->NbNodes()) + 1);
    for (int k = 1; k <= t->NbNodes(); ++k) nodes[size_t(k)] = t->Node(k).Transformed(l).XYZ();
    for (int k = 1; k <= t->NbTriangles(); ++k) {
      int a, b, c;
      t->Triangle(k).Get(a, b, c);
      if (turned) std::swap(b, c);
      m->tris.push_back({nodes[size_t(a)], nodes[size_t(b)], nodes[size_t(c)]});
    }
  }

  TopTools_IndexedDataMapOfShapeListOfShape at;
  TopExp::MapShapesAndUniqueAncestors(m->shape, TopAbs_EDGE, TopAbs_FACE, at);
  int index = 0;
  for (int i = 1; i <= edges.Extent(); ++i) {
    Model::EdgeOf e;
    e.edge = TopoDS::Edge(edges(i));
    if (BRep_Tool::Degenerated(e.edge)) continue;
    e.index = ++index;  // as Solid counts them
    const TopTools_ListOfShape& f = at.FindFromKey(e.edge);
    if (f.Extent() < 2) continue;  // where a round face closes
    const TopoDS_Face a = TopoDS::Face(f.First()), b = TopoDS::Face(f.Last());
    try {
      e.smooth = f.Extent() == 2 && smoothAt(e.edge, a, b, &e.normals);
      e.seam = e.smooth && oneSurface(a, b, m->size * 1e-6);
      const BRepAdaptor_Curve c(e.edge);
      GCPnts_TangentialDeflection d(c, 0.05, m->size * 2.5e-5);
      for (int k = 1; k <= d.NbPoints(); ++k) e.points.push_back(d.Value(k).XYZ());
    } catch (const Standard_Failure&) {
      continue;
    }
    for (const TopoDS_Face& cut : m->cutFaces) e.cut = e.cut || cut.IsSame(a) || cut.IsSame(b);
    if (e.points.size() > 1) m->edges.push_back(std::move(e));
  }
  if (index != solid->edges().Extent()) throw Error(ErrorKind::Internal, "a copy of a solid differs from it");
  models_.push_front(m);
  if (models_.size() > 32) models_.pop_back();
  return m;
}

std::vector<ViewBody> Views::shown(const std::vector<ViewBody>& bodies, const doc::Axes& axes, std::optional<double> cut,
                                   Progress* progress, std::string* message) {
  if (!cut) return bodies;
  std::vector<ViewBody> out;
  const doc::Numbers plane{axes.x[0], axes.x[1], axes.x[2], axes.y[0], axes.y[1], axes.y[2], *cut};
  for (const ViewBody& b : bodies) {
    auto it = std::find_if(halves_.begin(), halves_.end(), [&](const Halved& h) { return h.from == b.solid && h.plane == plane; });
    if (it == halves_.end()) {
      Halved h{b.solid, plane, SolidPtr()};
      const auto o = axes.at({0, 0}, *cut);
      const gp_Ax3 at(gp_Pnt(o[0], o[1], o[2]), gp_Dir(axes.z[0], axes.z[1], axes.z[2]), gp_Dir(axes.x[0], axes.x[1], axes.x[2]));
      try {
        if (auto left = behind(*b.solid, at, progress)) h.half = std::make_shared<const Solid>(std::move(*left));
      } catch (const Error& e) {
        if (e.kind() == ErrorKind::Cancelled) throw;
        h.half.reset();
      }
      halves_.push_front(std::move(h));
      if (halves_.size() > 32) halves_.pop_back();
      it = halves_.begin();
    }
    if (!it->half) {
      if (message) *message = "The part can't be cut there: try a place slightly beside it.";
    } else if (*it->half) {
      out.push_back({b.id, *it->half});
    }
  }
  return out;
}

namespace {

// A line in the view before it is cut into pieces.
struct Path {
  std::vector<P3> p;
  PartLine::Kind kind = PartLine::Edge;
  uint32_t source = 0;
  const TopoDS_Edge* edge = nullptr;   // its curve
  std::optional<geom2d::Curve> curve;  // or this
};

// Where the surface of a round face turns away from the viewer.
class Outliner {
 public:
  Outliner(const TopoDS_Face& face, const Seen& seen) : s_(face, true), ends_(face, 1e-7), in_(face, border(s_)), seen_(seen) {}

  std::vector<Path> run() {
    switch (s_.GetType()) {
      case GeomAbs_Plane: return {};
      case GeomAbs_Cylinder:
        rulings();
        break;
      case GeomAbs_Cone:
        rulings();
        break;
      case GeomAbs_Sphere: great(); break;
      default: anySurface();
    }
    return std::move(out_);
  }

 private:
  // How far the surface faces the viewer at a point: its normal's share of the direction.
  double facing(double u, double v) const { return normalAt(s_, u, v, false).Dot(seen_.z); }
  P3 at(double u, double v) const { return seen_(s_.Value(u, v).XYZ()); }
  bool inside(double u, double v) const { return ends_.Perform(gp_Pnt2d(u, v)) != TopAbs_OUT; }
  // Well inside: not along the border, where an edge is drawn anyway. But where a round face closes
  // isn't one.
  bool within(double u, double v) const {
    const double d = 4 * border(s_);
    if (s_.IsUClosed()) u = std::clamp(u, s_.FirstUParameter() + d, s_.LastUParameter() - d);
    if (s_.IsVClosed()) v = std::clamp(v, s_.FirstVParameter() + d, s_.LastVParameter() - d);
    return in_.Perform(gp_Pnt2d(u, v)) == TopAbs_IN;
  }
  static double border(const BRepAdaptor_Surface& s) {
    const double r = std::min(s.LastUParameter() - s.FirstUParameter(), s.LastVParameter() - s.FirstVParameter());
    return std::isfinite(r) ? std::max(1e-7, 1e-5 * r) : 1e-7;
  }

  // Cylinders and cones: straight lines along v at one or two angles.
  void rulings() {
    const double u0 = s_.FirstUParameter(), u1 = s_.LastUParameter(), v0 = s_.FirstVParameter(), v1 = s_.LastVParameter();
    const double vm = (v0 + v1) / 2;
    // The normal's share is a·cos u + b·sin u + c along the whole line; take it from three angles.
    double v = vm;
    if (s_.GetType() == GeomAbs_Cone && std::abs(s_.Cone().RefRadius() + v * std::sin(s_.Cone().SemiAngle())) < 1e-9) v = v1;
    const double f0 = facing(0, v), f1 = facing(kPi / 2, v), f2 = facing(kPi, v);
    const double c = (f0 + f2) / 2, a = f0 - c, b = f1 - c, r = std::hypot(a, b);
    if (r < 1e-7 || std::abs(c) >= r * (1 - 1e-12)) return;  // seen along its axis, or all of it faces one way
    const double mid = std::atan2(b, a), off = std::acos(std::clamp(-c / r, -1.0, 1.0));
    for (const double base : {mid + off, mid - off}) {
      for (double u = base + 2 * kPi * std::ceil((u0 - 1e-9 - base) / (2 * kPi)); u <= u1 + 1e-9; u += 2 * kPi) {
        ruling(std::clamp(u, u0, u1), v0, v1);
      }
    }
  }
  void ruling(double u, double v0, double v1) {
    // Where the face covers the line: look along it closely, then exactly where that changes.
    constexpr int n = 64;
    double from = v0, last = v0;
    bool in = false;
    for (int i = 0; i <= n; ++i) {
      const double v = v0 + (v1 - v0) * i / n;
      const bool now = inside(u, v);
      if (now != in) {
        double a = i == 0 ? v0 : change(u, last, u, v, in).second;
        if (now) from = a;
        else straight(u, from, a);
      }
      in = now, last = v;
    }
    if (in) straight(u, from, v1);
  }
  void straight(double u, double v0, double v1) {
    int well = 0;
    for (const double t : {0.15, 0.32, 0.5, 0.68, 0.85}) well += within(u, v0 + (v1 - v0) * t);
    if (well < 3) return;
    const P3 a = at(u, v0), b = at(u, v1);
    if (std::hypot(a.x - b.x, a.y - b.y) < 1e-7) return;
    Path p;
    p.p = {a, b};
    p.curve = geom2d::Line{flat(a), flat(b)};
    out_.push_back(std::move(p));
  }
  // A ball's is the circle square to the direction, as far as the face goes.
  void great() {
    const gp_Sphere ball = s_.Sphere();
    const double r = ball.Radius();
    const P3 c = seen_(ball.Location().XYZ());
    const auto place = [&](double a) { return gp_Pnt(ball.Location().XYZ() + (seen_.x * std::cos(a) + seen_.y * std::sin(a)) * r); };
    const auto in = [&](double a, bool well) {
      double u, v;
      ElSLib::Parameters(ball, place(a), u, v);
      while (u < s_.FirstUParameter() - 1e-9) u += 2 * kPi;
      while (u > s_.LastUParameter() + 1e-9 && u - 2 * kPi >= s_.FirstUParameter() - 1e-9) u -= 2 * kPi;
      return well ? within(u, v) : inside(u, v);
    };
    constexpr int n = 360;
    constexpr double off = 0.0123, step = 2 * kPi / n;  // not from a special place
    int from = -1;
    for (int i = 0; i < n && from < 0; ++i) {
      if (!in(off + i * step, false)) from = i;
    }
    const auto add = [&](double a0, double a1) {
      int well = 0;
      for (const double t : {0.15, 0.32, 0.5, 0.68, 0.85}) well += in(a0 + (a1 - a0) * t, true);
      if (well < 3) return;
      Path p;
      for (int k = 0, m = std::max(1, int(std::ceil((a1 - a0) / step))); k <= m; ++k) p.p.push_back(seen_(place(a0 + (a1 - a0) * k / m).XYZ()));
      if (a1 - a0 > 2 * kPi - 1e-9) p.curve = geom2d::Circle{flat(c), r};
      else p.curve = geom2d::Arc{flat(c), r, geom2d::normAngle(a0), geom2d::normAngle(a1)};
      out_.push_back(std::move(p));
    };
    if (from < 0) return add(0, 2 * kPi);
    const auto edge = [&](double a, double b, bool was) {
      for (int k = 0; k < 45; ++k) (in((a + b) / 2, false) == was ? a : b) = (a + b) / 2;
      return was ? a : b;
    };
    double start = 0;
    bool now = false;
    for (int i = from + 1; i <= from + n; ++i) {
      const double a = off + i * step;
      const bool next = in(a, false);
      if (next == now) continue;
      const double x = edge(a - step, a, now);
      if (now) add(start, x);
      start = x, now = next;
    }
  }
  // Where a line in the parameters leaves or enters the face.
  std::pair<double, double> change(double u0, double v0, double u1, double v1, bool in0) const {
    for (int k = 0; k < 45; ++k) {
      const double u = (u0 + u1) / 2, v = (v0 + v1) / 2;
      if (inside(u, v) == in0) u0 = u, v0 = v;
      else u1 = u, v1 = v;
    }
    return in0 ? std::pair{u0, v0} : std::pair{u1, v1};
  }

  // Any other surface: follow facing() = 0 through a net of its parameters.
  void anySurface() {
    const double u0 = s_.FirstUParameter(), u1 = s_.LastUParameter(), v0 = s_.FirstVParameter(), v1 = s_.LastVParameter();
    if (!(u1 > u0) || !(v1 > v0) || !std::isfinite(u1 - u0) || !std::isfinite(v1 - v0)) return;
    const auto count = [&](int knots) { return std::clamp(8 * knots, 32, 160); };
    const bool spline = s_.GetType() == GeomAbs_BSplineSurface;
    const int nu = count(spline ? s_.NbUKnots() : 4), nv = count(spline ? s_.NbVKnots() : 4);
    // A little off a regular net, so that zeros in special places don't fall on its points.
    const auto U = [&](int i) { return i == 0 ? u0 : i == nu ? u1 : u0 + (u1 - u0) * (i + 0.137) / nu; };
    const auto V = [&](int j) { return j == 0 ? v0 : j == nv ? v1 : v0 + (v1 - v0) * (j + 0.173) / nv; };
    std::vector<double> g(size_t(nu + 1) * size_t(nv + 1));
    double most = 0;
    for (int j = 0; j <= nv; ++j) {
      for (int i = 0; i <= nu; ++i) {
        const double x = facing(U(i), V(j));
        most = std::max(most, std::abs(x));
        g[size_t(j) * size_t(nu + 1) + size_t(i)] = std::abs(x) < 1e-9 ? 1e-9 : x;
      }
    }
    if (most < 1e-6) return;  // seen along itself everywhere
    const auto G = [&](int i, int j) { return g[size_t(j) * size_t(nu + 1) + size_t(i)]; };
    // Each side of a cell with a change of sign has one crossing; cells join two of them.
    std::map<std::pair<int, int>, std::vector<std::pair<int, int>>> next;  // side -> sides
    const auto across = [&](int i, int j) { return std::pair{2 * (j * (nu + 1) + i), 0}; };      // (i, j) to (i + 1, j)
    const auto up = [&](int i, int j) { return std::pair{2 * (j * (nu + 1) + i) + 1, 0}; };     // (i, j) to (i, j + 1)
    std::map<std::pair<int, int>, gp_Pnt2d> where;
    const auto crossing = [&](std::pair<int, int> side, int i, int j, int k, int l) {
      if (!where.count(side)) where[side] = zero({U(i), V(j)}, {U(k), V(l)}, G(i, j));
      return side;
    };
    for (int j = 0; j < nv; ++j) {
      for (int i = 0; i < nu; ++i) {
        std::vector<std::pair<int, int>> at;
        if ((G(i, j) > 0) != (G(i + 1, j) > 0)) at.push_back(crossing(across(i, j), i, j, i + 1, j));
        if ((G(i + 1, j) > 0) != (G(i + 1, j + 1) > 0)) at.push_back(crossing(up(i + 1, j), i + 1, j, i + 1, j + 1));
        if ((G(i, j + 1) > 0) != (G(i + 1, j + 1) > 0)) at.push_back(crossing(across(i, j + 1), i, j + 1, i + 1, j + 1));
        if ((G(i, j) > 0) != (G(i, j + 1) > 0)) at.push_back(crossing(up(i, j), i, j, i, j + 1));
        for (size_t k = 0; k + 1 < at.size(); k += 2) {
          next[at[k]].push_back(at[k + 1]);
          next[at[k + 1]].push_back(at[k]);
        }
      }
    }
    // From the ends of open lines first, then round the closed ones.
    for (const size_t ends : {size_t(1), size_t(2)}) {
      for (auto& [side, to] : next) {
        if (to.size() != ends) continue;
        std::vector<gp_Pnt2d> line{where[side]};
        auto at = side;
        while (!next[at].empty()) {
          const auto go = next[at].back();
          next[at].pop_back();
          auto& back = next[go];
          back.erase(std::find(back.begin(), back.end(), at));
          line.push_back(where[go]);
          at = go;
        }
        follow(line);
      }
    }
  }
  gp_Pnt2d zero(gp_Pnt2d a, gp_Pnt2d b, double ga) const {
    for (int k = 0; k < 45; ++k) {
      const gp_Pnt2d m((a.X() + b.X()) / 2, (a.Y() + b.Y()) / 2);
      if ((facing(m.X(), m.Y()) > 0) == (ga > 0)) a = m;
      else b = m;
    }
    return a;
  }
  // From crossing to crossing in finer steps, where the face covers it.
  void follow(const std::vector<gp_Pnt2d>& line) {
    const double w = s_.LastUParameter() - s_.FirstUParameter(), h = s_.LastVParameter() - s_.FirstVParameter();
    Path run;
    gp_Pnt2d last;
    bool in = false, first = true;
    size_t well = 0;
    const auto end = [&] {
      if (run.p.size() > 1 && 2 * well >= run.p.size() - 1) out_.push_back(std::move(run));
      run = {}, well = 0;
    };
    for (size_t i = 0; i + 1 < line.size(); ++i) {
      const gp_Pnt2d &a = line[i], &b = line[i + 1];
      constexpr int n = 6;
      for (int k = first ? 0 : 1; k <= n; ++k) {
        gp_Pnt2d m(a.X() + (b.X() - a.X()) * k / n, a.Y() + (b.Y() - a.Y()) * k / n);
        if (k > 0 && k < n) {
          // Back onto the line, square to the chord.
          const double g = facing(m.X(), m.Y()), dx = -(b.Y() - a.Y()) / h * w, dy = (b.X() - a.X()) / w * h;
          for (const double t : {0.03, -0.03, 0.12, -0.12, 0.4, -0.4}) {
            const gp_Pnt2d o(m.X() + dx * t, m.Y() + dy * t);
            if ((facing(o.X(), o.Y()) > 0) == (g > 0)) continue;
            m = zero(m, o, g);
            break;
          }
        }
        const bool now = inside(m.X(), m.Y());
        if (!first && now != in) {
          const auto [u, v] = change(last.X(), last.Y(), m.X(), m.Y(), in);
          run.p.push_back(at(u, v));
          if (in) end();
        }
        if (now) run.p.push_back(at(m.X(), m.Y())), well += within(m.X(), m.Y());
        last = m, in = now, first = false;
      }
    }
    end();
  }

  BRepAdaptor_Surface s_;
  BRepTopAdaptor_FClass2d ends_, in_;
  const Seen& seen_;
  std::vector<Path> out_;
};

// What lies before a point.
class Cover {
 public:
  struct Tri {
    P3 a, b, c;
    double high;
    double d;
  };
  Cover(std::vector<Tri> tris, const geom2d::Box2& box) : t_(std::move(tris)), g_(box, std::clamp(int(std::sqrt(double(t_.size()))), 32, 400)) {
    std::sort(t_.begin(), t_.end(), [](const Tri& a, const Tri& b) { return a.high > b.high; });  // nearest first
    for (uint32_t i = 0; i < t_.size(); ++i) {
      const Tri& q = t_[i];
      g_.cells(std::min({q.a.x, q.b.x, q.c.x}), std::min({q.a.y, q.b.y, q.c.y}), std::max({q.a.x, q.b.x, q.c.x}),
               std::max({q.a.y, q.b.y, q.c.y}), [&](std::vector<uint32_t>& c) { c.push_back(i); });
    }
  }
  bool above(double x, double y, double z) const {
    for (const uint32_t i : g_.at(x, y)) {
      const Tri& q = t_[i];
      if (q.high <= z) return false;  // and so are all the rest
      const double u = ((x - q.a.x) * (q.c.y - q.a.y) - (q.c.x - q.a.x) * (y - q.a.y)) / q.d;
      const double v = ((q.b.x - q.a.x) * (y - q.a.y) - (x - q.a.x) * (q.b.y - q.a.y)) / q.d;
      if (u < 0 || v < 0 || u + v > 1) continue;
      if (q.a.z + u * (q.b.z - q.a.z) + v * (q.c.z - q.a.z) > z) return true;
    }
    return false;
  }
  // Is a point of a line in sight from any side of it? `beside`: how far from it to look; `slack`:
  // how far the triangles may be off.
  bool sees(const P3& p, double beside, double slack) const {
    for (int k = 0; k < 12; ++k) {
      const double a = 0.1 + k * kPi / 6;
      if (!above(p.x + beside * std::cos(a), p.y + beside * std::sin(a), p.z + slack + 3 * beside)) return true;
    }
    return false;
  }

 private:
  std::vector<Tri> t_;
  Grid g_;
};

struct Piece {
  uint32_t path;
  double from, to;  // the point's number, and how far on to the next
  bool hidden;
  double depth;  // half way
};

P3 along(const std::vector<P3>& p, double t) {
  const size_t k = std::min(size_t(t), p.size() - 2);
  return mix(p[k], p[k + 1], t - double(k));
}
double lengthOf(const std::vector<P3>& p, double from, double to) {
  double sum = 0;
  P3 last = along(p, from);
  for (double k = std::floor(from) + 1; k < to; ++k) {
    const P3& q = p[size_t(k)];
    sum += std::hypot(q.x - last.x, q.y - last.y);
    last = q;
  }
  const P3 q = along(p, to);
  return sum + std::hypot(q.x - last.x, q.y - last.y);
}
std::vector<Vec2> pointsOf(const std::vector<P3>& p, double from, double to) {
  std::vector<Vec2> out{flat(along(p, from))};
  for (double k = std::floor(from) + 1; k < to; ++k) out.push_back(flat(p[size_t(k)]));
  out.push_back(flat(along(p, to)));
  return out;
}

// The part of an exact curve that runs along these points. nullopt if it can't be told.
std::optional<geom2d::Curve> partOf(const geom2d::Curve& c, const std::vector<Vec2>& p, bool all, double eps) {
  try {
    if (const auto* l = std::get_if<geom2d::Line>(&c)) {
      // What is round but seen from its side runs to and fro: the reach of it.
      const Vec2 u = geom2d::unit(l->b - l->a);
      double lo = HUGE_VAL, hi = -HUGE_VAL;
      for (const Vec2 q : p) lo = std::min(lo, geom2d::dot(q - l->a, u)), hi = std::max(hi, geom2d::dot(q - l->a, u));
      if (all) lo = std::min(lo, 0.0), hi = std::max(hi, geom2d::dist(l->a, l->b));
      if (hi - lo < 1e-9) return std::nullopt;
      return geom2d::Line{l->a + u * lo, l->a + u * hi};
    }
    if (all) return c;
    const auto t = [&](Vec2 q) { return geom2d::closest(c, q).t; };
    const double t0 = t(p.front()), t1 = t(p.back());
    std::optional<geom2d::Curve> out;
    if (geom2d::closed(c)) {
      const auto r = geom2d::range(c);
      const double period = r.t1 - r.t0;
      const auto on = [&](double x) { return x < 0 ? x + period : x; };
      // Half way there tells which way round it runs.
      const double whole = on(t1 - t0), middle = on(t(p[p.size() / 2]) - t0);
      out = middle <= whole ? geom2d::subcurve(c, t0, t0 + whole) : geom2d::subcurve(c, t1, t1 + period - whole);
    } else {
      if (std::abs(t1 - t0) < 1e-12) return std::nullopt;
      out = geom2d::subcurve(c, std::min(t0, t1), std::max(t0, t1));
    }
    for (const Vec2 q : {p.front(), p[p.size() / 3], p[p.size() / 2], p.back()}) {
      if (geom2d::closest(*out, q).distance > 4 * eps) return std::nullopt;
    }
    double length = 0;
    for (size_t i = 0; i + 1 < p.size(); ++i) length += geom2d::dist(p[i], p[i + 1]);
    if (std::abs(geom2d::length(*out) - length) > 0.02 * length + 8 * eps) return std::nullopt;
    return out;
  } catch (const Error&) {
    return std::nullopt;
  }
}

std::vector<std::vector<Vec2>> loopsOf(const TopoDS_Face& face, const Seen& seen, double eps) {
  std::vector<std::vector<Vec2>> out;
  for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next()) {
    std::vector<Vec2> loop;
    for (BRepTools_WireExplorer e(TopoDS::Wire(w.Current()), face); e.More(); e.Next()) {
      if (BRep_Tool::Degenerated(e.Current())) continue;
      const BRepAdaptor_Curve c(e.Current());
      GCPnts_TangentialDeflection d(c, 0.05, eps);
      std::vector<Vec2> p;
      for (int k = 1; k <= d.NbPoints(); ++k) p.push_back(flat(seen(d.Value(k).XYZ())));
      if (e.Current().Orientation() == TopAbs_REVERSED) std::reverse(p.begin(), p.end());
      loop.insert(loop.end(), p.begin(), p.end() - (p.empty() ? 0 : 1));
    }
    if (loop.size() > 2) out.push_back(std::move(loop));
  }
  return out;
}

}  // namespace

namespace {

// What can be measured of a corner, edge or face in a view.
std::optional<sheet::Target> meaningOf(const TopoDS_Shape& s, const Seen& seen) {
  if (s.ShapeType() == TopAbs_VERTEX) {
    return sheet::Target{sheet::Target::Point, flat(seen(BRep_Tool::Pnt(TopoDS::Vertex(s)).XYZ())), {}, 0};
  }
  if (s.ShapeType() == TopAbs_EDGE) {
    const BRepAdaptor_Curve c(TopoDS::Edge(s));
    const Vec2 p = flat(seen(c.Value(c.FirstParameter()).XYZ())), q = flat(seen(c.Value(c.LastParameter()).XYZ()));
    if (c.GetType() == GeomAbs_Circle) {
      const gp_Circ k = c.Circle();
      const Vec2 m = flat(seen(k.Location().XYZ()));
      if (std::abs(k.Axis().Direction().XYZ().Dot(seen.z)) > 1 - 1e-9) return sheet::Target{sheet::Target::Circle, m, {}, k.Radius()};
      // From the side: across it, if that is a line.
      const gp_XYZ across = k.Axis().Direction().XYZ() ^ seen.z;
      if (std::abs(k.Axis().Direction().XYZ().Dot(seen.z)) < 1e-9) {
        const P3 u = seen(across.Normalized() * k.Radius());
        return sheet::Target{sheet::Target::Line, m - flat(u), m + flat(u), 0};
      }
      return sheet::Target{sheet::Target::Point, m, {}, 0};
    }
    if (c.GetType() == GeomAbs_Line) {
      if (geom2d::dist(p, q) < 1e-7) return sheet::Target{sheet::Target::Point, p, {}, 0};
      return sheet::Target{sheet::Target::Line, p, q, 0};
    }
    return std::nullopt;
  }
  const BRepAdaptor_Surface f(TopoDS::Face(s));
  const auto axis = [&](const gp_Ax1& a, double r) -> std::optional<sheet::Target> {
    // Along the face from end to end.
    const gp_XYZ o = a.Location().XYZ(), d = a.Direction().XYZ();
    double lo = HUGE_VAL, hi = -HUGE_VAL;
    for (TopExp_Explorer e(s, TopAbs_EDGE); e.More(); e.Next()) {
      if (BRep_Tool::Degenerated(TopoDS::Edge(e.Current()))) continue;
      const BRepAdaptor_Curve c(TopoDS::Edge(e.Current()));
      for (int i = 0; i <= 8; ++i) {
        const double t = (c.Value(c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * i / 8).XYZ() - o).Dot(d);
        lo = std::min(lo, t), hi = std::max(hi, t);
      }
    }
    if (lo > hi) return std::nullopt;
    const Vec2 p = flat(seen(o + d * lo)), q = flat(seen(o + d * hi));
    if (geom2d::dist(p, q) < 1e-7) return sheet::Target{sheet::Target::Circle, p, {}, r};
    return sheet::Target{sheet::Target::Line, p, q, r};
  };
  if (f.GetType() == GeomAbs_Cylinder) return axis(f.Cylinder().Axis(), f.Cylinder().Radius());
  if (f.GetType() == GeomAbs_Cone) return axis(f.Cone().Axis(), 0);
  if (f.GetType() == GeomAbs_Sphere) return sheet::Target{sheet::Target::Circle, flat(seen(f.Sphere().Location().XYZ())), {}, f.Sphere().Radius()};
  return std::nullopt;
}

}  // namespace

sheet::PartViewPtr Views::draw(const std::vector<ViewBody>& bodies, const doc::Axes& axes, std::optional<double> cut,
                               Progress* progress) {
  const doc::Numbers key = doc::axesValue(axes);
  const auto known = std::find_if(views_.begin(), views_.end(), [&](const Drawn& d) { return d.axes == key && d.cut == cut && same(d.bodies, bodies); });
  if (known != views_.end()) {
    std::rotate(views_.begin(), known, known + 1);
    return views_.front().view;
  }
  auto out = std::make_shared<sheet::PartView>();
  const Seen seen(axes);
  std::vector<ModelPtr> models;
  std::vector<EntityId> of;
  double size = 0;
  try {
    for (const ViewBody& b : shown(bodies, axes, cut, progress, &out->message)) {
      models.push_back(modelOf(b.solid, progress));
      of.push_back(b.id);
      size = std::max(size, models.back()->size);
    }
  } catch (const Standard_Failure&) {
    out->message = "OCCT can't draw this part.";
    models.clear();
  }
  // The size counts: solids of a watch and of a bridge are drawn equally fine.
  const double eps = size * 1e-5, slack = size * 3e-4, wide = size * 2.5e-4;

  std::vector<Path> paths;
  std::vector<Cover::Tri> tris;
  geom2d::Box2 box;
  for (size_t b = 0; b < models.size(); ++b) {
    const Model& m = *models[b];
    for (const Model::EdgeOf& e : m.edges) {
      Path p;
      p.kind = e.cut ? PartLine::Cut : e.smooth ? PartLine::Smooth : PartLine::Edge;
      // Where a smooth edge is also where both of its faces turn away, it is the outline.
      if (e.smooth && !e.cut && std::all_of(e.normals.begin(), e.normals.end(), [&](const gp_XYZ& n) { return std::abs(n.Dot(seen.z)) < 1e-4; })) {
        p.kind = PartLine::Outline;
      }
      if (e.seam && p.kind == PartLine::Smooth) continue;
      for (const gp_XYZ& q : e.points) p.p.push_back(seen(q));
      p.edge = &e.edge;
      p.source = uint32_t(out->sources.size());
      if (lengthOf(p.p, 0, double(p.p.size() - 1)) < 1e-7) continue;  // seen end on
      out->sources.push_back(m.solid->refer(m.solid->edges()(e.index), of[b]));
      out->meanings.push_back(meaningOf(e.edge, seen));
      paths.push_back(std::move(p));
    }
    for (const auto& [face, index] : m.round) {
      checkCancel(progress);
      std::vector<Path> lines;
      try {
        lines = Outliner(face, seen).run();
      } catch (const Standard_Failure&) {
      }
      if (lines.empty()) continue;
      const auto source = uint32_t(out->sources.size());
      out->sources.push_back(m.solid->refer(m.solid->faces()(index), of[b]));
      out->meanings.push_back(meaningOf(face, seen));
      for (Path& p : lines) {
        p.kind = PartLine::Outline;
        p.source = source;
        paths.push_back(std::move(p));
      }
    }
    for (const Model::Tri& t : m.tris) {
      // Only what faces the viewer: a solid's front lies before its back.
      const P3 a = seen(t.a), b2 = seen(t.b), c = seen(t.c);
      const double d = (b2.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b2.y - a.y);
      if (d > 1e-14) tris.push_back({a, b2, c, std::max({a.z, b2.z, c.z}), d});
    }
    for (const TopoDS_Face& f : m.cutFaces) out->cuts.push_back({of[b], loopsOf(f, seen, 2.5 * eps)});
  }
  for (const Path& p : paths) {
    for (const P3& q : p.p) box.add(flat(q));
  }
  out->bounds = box;
  if (paths.empty()) {
    views_.push_front({bodies, key, cut, out});
    if (views_.size() > 32) views_.pop_back();
    return out;
  }
  const geom2d::Box2 around = box.inflated(size * 0.01);
  const Cover cover(std::move(tris), around);

  // Where the lines cross or touch. An outline ends on an edge itself, which can be 2.5 eps beside
  // the edge's points.
  const double tol = 3.5 * eps;
  struct Segment {
    uint32_t path, k;
  };
  std::vector<Segment> segments;
  std::vector<std::vector<double>> cuts(paths.size());
  Grid grid(around, 200);
  for (uint32_t i = 0; i < paths.size(); ++i) {
    for (uint32_t k = 0; k + 1 < paths[i].p.size(); ++k) {
      const P3 &a = paths[i].p[k], &b = paths[i].p[k + 1];
      grid.cells(std::min(a.x, b.x) - tol, std::min(a.y, b.y) - tol, std::max(a.x, b.x) + tol, std::max(a.y, b.y) + tol,
                 [&](std::vector<uint32_t>& c) { c.push_back(uint32_t(segments.size())); });
      segments.push_back({i, k});
    }
  }
  std::vector<uint32_t> looked(segments.size(), UINT32_MAX);
  for (uint32_t q = 0; q < segments.size(); ++q) {
    if (q % 1024 == 0) checkCancel(progress);
    const Segment sq = segments[q];
    const Vec2 a = flat(paths[sq.path].p[sq.k]), b = flat(paths[sq.path].p[sq.k + 1]), d = b - a;
    const double len = geom2d::norm(d);
    if (len < 1e-12) continue;
    const auto put = [&](double t) {
      if (t > -tol / len && t < 1 + tol / len) cuts[sq.path].push_back(sq.k + std::clamp(t, 0.0, 1.0));
    };
    grid.cells(std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y), [&](std::vector<uint32_t>& cell) {
      for (const uint32_t o : cell) {
        if (looked[o] == q || o == q) continue;
        looked[o] = q;
        const Segment so = segments[o];
        if (so.path == sq.path && (so.k + 1 == sq.k || sq.k + 1 == so.k)) continue;
        const Vec2 c = flat(paths[so.path].p[so.k]), e = flat(paths[so.path].p[so.k + 1]), f = e - c;
        const double other = geom2d::norm(f), x = geom2d::cross(d, f);
        if (other < 1e-12) continue;
        if (std::abs(x) > 1e-9 * len * other) {
          const double t = geom2d::cross(c - a, f) / x, u = geom2d::cross(c - a, d) / x;
          if (u > -tol / other && u < 1 + tol / other) put(t);
        }
        for (const Vec2 w : {c, e}) {
          const double t = geom2d::dot(w - a, d) / (len * len);
          if (geom2d::dist(a + d * t, w) < tol) put(t);
        }
      }
    });
  }

  std::vector<Piece> pieces;
  for (uint32_t i = 0; i < paths.size(); ++i) {
    if (i % 64 == 0) checkCancel(progress);
    const std::vector<P3>& p = paths[i].p;
    std::vector<double>& c = cuts[i];
    c.push_back(0), c.push_back(double(p.size() - 1));
    std::sort(c.begin(), c.end());
    double from = 0;
    for (size_t k = 1; k < c.size(); ++k) {
      const double len = lengthOf(p, from, c[k]);
      if (len < 2.5 * eps && (k + 1 < c.size() || (len < 1e-9 && from > 0))) continue;
      const double beside = std::min(wide, len / 6), to = c[k];
      const auto sees = [&](double t) { return cover.sees(along(p, t), beside, slack); };
      const auto put = [&](double t0, double t1, bool hidden) { pieces.push_back({i, t0, t1, hidden, along(p, (t0 + t1) / 2).z}); };
      if (models.size() > 1 && len > 40 * eps) {
        // Bodies may pass through each other: a line then comes in sight where no other crosses it.
        static constexpr double kLook[] = {0.03, 0.12, 0.25, 0.4, 0.6, 0.75, 0.88, 0.97};
        double start = from, last = from;
        bool was = false;
        for (const double f : kLook) {
          const double t = from + (to - from) * f;
          const bool now = sees(t);
          if (f != kLook[0] && now != was) {
            double a = last, b = t;
            for (int n = 0; n < 20; ++n) (sees((a + b) / 2) == was ? a : b) = (a + b) / 2;
            put(start, a, !was);
            start = a;
          }
          was = now, last = t;
        }
        put(start, to, !was);
      } else {
        int in = 0;
        for (const double f : {0.2, 0.5, 0.8}) in += sees(from + (to - from) * f);
        put(from, to, in < 2);
      }
      from = to;
    }
  }

  // Lines that cover each other count once: in sight before hidden, cut faces before edges, edges
  // before outlines, smooth edges last, and what is in front before what is behind.
  static constexpr int kOrder[] = {1, 3, 2, 0};
  std::vector<uint32_t> order(pieces.size());
  std::iota(order.begin(), order.end(), 0);
  const auto rank = [&](const Piece& p) { return std::tuple{p.hidden, kOrder[paths[p.path].kind], -std::round(p.depth / slack)}; };
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return rank(pieces[a]) < rank(pieces[b]); });
  std::vector<bool> kept(pieces.size(), false);
  std::vector<std::pair<Vec2, Vec2>> strokes;
  Grid taken(around, 200);
  const double close = 6 * eps;
  const auto covered = [&](Vec2 p) {
    for (const uint32_t i : taken.at(p.x, p.y)) {
      const auto& [a, b] = strokes[i];
      const Vec2 d = b - a;
      const double l = geom2d::dot(d, d), t = l > 0 ? std::clamp(geom2d::dot(p - a, d) / l, 0.0, 1.0) : 0;
      if (geom2d::dist(a + d * t, p) < close) return true;
    }
    return false;
  };
  for (const uint32_t i : order) {
    const Piece& p = pieces[i];
    const std::vector<P3>& line = paths[p.path].p;
    bool twice = true;
    for (const double f : {0.5, 0.0, 1.0, 0.25, 0.75, 0.1, 0.9}) {
      if (!(twice = covered(flat(along(line, p.from + (p.to - p.from) * f))))) break;
    }
    if (twice) continue;
    kept[i] = true;
    const std::vector<Vec2> q = pointsOf(line, p.from, p.to);
    for (size_t k = 0; k + 1 < q.size(); ++k) {
      taken.cells(std::min(q[k].x, q[k + 1].x) - close, std::min(q[k].y, q[k + 1].y) - close, std::max(q[k].x, q[k + 1].x) + close,
                  std::max(q[k].y, q[k + 1].y) + close, [&](std::vector<uint32_t>& c) { c.push_back(uint32_t(strokes.size())); });
      strokes.push_back({q[k], q[k + 1]});
    }
  }

  // Back together what belongs together, with its exact curve.
  const Frame frame = seen.frame();
  std::map<uint32_t, std::optional<geom2d::Curve>> exact;
  for (size_t i = 0; i < pieces.size();) {
    if (!kept[i]) {
      ++i;
      continue;
    }
    // What was left out between two pieces only because it is short, beside a crossing, is in it too.
    size_t k = i + 1;
    double gap = 0;
    for (size_t j = k; j < pieces.size() && pieces[j].path == pieces[i].path && gap < 4 * close; ++j) {
      if (kept[j] && pieces[j].hidden != pieces[i].hidden) break;
      if (kept[j]) k = j + 1, gap = 0;
      else gap += lengthOf(paths[pieces[j].path].p, pieces[j].from, pieces[j].to);
    }
    const Path& path = paths[pieces[i].path];
    const double from = pieces[i].from, to = pieces[k - 1].to;
    PartLine line;
    line.kind = path.kind;
    line.hidden = pieces[i].hidden;
    line.source = path.source;
    line.points = pointsOf(path.p, from, to);
    auto [c, fresh] = exact.try_emplace(pieces[i].path);
    if (fresh) c->second = path.edge ? projected(*path.edge, frame) : path.curve;
    const bool all = from == 0 && to == double(path.p.size() - 1);
    if (c->second) {
      if (auto part = partOf(*c->second, line.points, all, 2.5 * eps)) {
        line.curve = std::move(*part);
        line.points.clear();
      }
    }
    out->lines.push_back(std::move(line));
    i = k;
  }

  // Corners and centres in sight; of corners behind one another, the one in front.
  struct Corner {
    P3 at;
    size_t body;
    TopoDS_Shape vertex;
  };
  std::vector<Corner> corners;
  for (size_t b = 0; b < models.size(); ++b) {
    const Model& m = *models[b];
    const auto all = subShapes(m.solid->shape(), TopAbs_VERTEX);
    for (int i = 1; i <= all.Extent(); ++i) {
      if (m.solid->facesAt(all(i)).size() < 3) continue;  // where a round edge closes
      const P3 p = seen(BRep_Tool::Pnt(TopoDS::Vertex(all(i))).XYZ());
      if (cover.sees(p, wide / 4, slack)) corners.push_back({p, b, all(i)});
    }
  }
  std::stable_sort(corners.begin(), corners.end(), [](const Corner& a, const Corner& b) { return a.at.z > b.at.z; });
  Grid put(around, 64);
  for (const Corner& c : corners) {
    bool behind = false;
    for (const uint32_t i : put.at(c.at.x, c.at.y)) behind = behind || geom2d::dist(out->spots[i].at, flat(c.at)) < close;
    if (behind) continue;
    put.cells(c.at.x - close, c.at.y - close, c.at.x + close, c.at.y + close, [&](std::vector<uint32_t>& cell) { cell.push_back(uint32_t(out->spots.size())); });
    out->spots.push_back({flat(c.at), models[c.body]->solid->refer(c.vertex, of[c.body]), {}});
  }
  for (const PartLine& l : out->lines) {
    if (l.hidden || l.kind == PartLine::Outline || l.kind == PartLine::Smooth) continue;
    const Vec2* c = nullptr;
    if (const auto* k = std::get_if<geom2d::Circle>(&l.curve)) c = &k->c;
    if (const auto* k = std::get_if<geom2d::Arc>(&l.curve)) c = &k->c;
    if (c && l.points.empty()) out->spots.push_back({*c, out->sources[l.source], l.source});
  }
  ++drawn_;
  views_.push_front({bodies, key, cut, out});
  if (views_.size() > 32) views_.pop_back();
  return out;
}

std::optional<sheet::Target> Views::find(const std::vector<ViewBody>& bodies, const doc::Axes& axes,
                                         std::optional<double> cut, const doc::ShapeRef& ref) {
  const Seen seen(axes);
  try {
    for (const ViewBody& b : shown(bodies, axes, cut, nullptr, nullptr)) {
      if (b.id != ref.of) continue;
      const Solid::Found found = b.solid->find(ref);
      if (found.shapes.empty() || found.unsure) return std::nullopt;
      return meaningOf(found.shapes[0], seen);
    }
  } catch (const Standard_Failure&) {
  } catch (const Error&) {
  }
  return std::nullopt;
}

}  // namespace aiocad::part
