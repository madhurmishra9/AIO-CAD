// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/solid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include "document/schema.h"
#include "document/shapes.h"

namespace aiocad::part {

namespace {

std::string hash(const std::string& s) {
  uint64_t a = 14695981039346656037ull, b = 1099511628211ull * 31;  // FNV-1a, twice
  for (const char c : s) {
    a = (a ^ uint8_t(c)) * 1099511628211ull;
    b = (b ^ uint8_t(c)) * 1099511628211ull;
  }
  char buf[33];
  std::snprintf(buf, sizeof buf, "%016llx%016llx", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
  return buf;
}

std::string join(std::vector<std::string> names) {
  std::sort(names.begin(), names.end());
  std::string out;
  for (const auto& n : names) out += (out.empty() ? "" : "&") + n;
  return shorten(std::move(out), doc::kMaxShapeName);
}

// "A&B" at the outermost level.
std::vector<std::string> split(const std::string& name) {
  std::vector<std::string> out(1);
  int depth = 0;
  for (const char c : name) {
    if (c == '<') ++depth;
    if (c == '>') --depth;
    if (c == '&' && depth == 0) {
      out.emplace_back();
    } else {
      out.back() += c;
    }
  }
  return out;
}

std::vector<double> hintOf(const TopoDS_Shape& s) {
  if (s.ShapeType() == TopAbs_VERTEX) {
    const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(s));
    return {0, p.X(), p.Y(), p.Z(), 0, 0, 0, 1};
  }
  GProp_GProps g;
  gp_Vec dir;
  int type = 0;
  if (s.ShapeType() == TopAbs_FACE) {
    BRepGProp::SurfaceProperties(s, g);
    const BRepAdaptor_Surface a(TopoDS::Face(s));
    type = int(a.GetType());
    gp_Pnt p;
    gp_Vec u, v;
    a.D1((a.FirstUParameter() + a.LastUParameter()) / 2, (a.FirstVParameter() + a.LastVParameter()) / 2, p, u, v);
    dir = u.Crossed(v);
    if (s.Orientation() == TopAbs_REVERSED) dir.Reverse();
  } else {
    BRepGProp::LinearProperties(s, g);
    const BRepAdaptor_Curve a(TopoDS::Edge(s));
    type = int(a.GetType());
    gp_Pnt p;
    a.D1((a.FirstParameter() + a.LastParameter()) / 2, p, dir);
  }
  if (dir.Magnitude() > 1e-12) dir.Normalize();
  const gp_Pnt c = g.CentreOfMass();
  std::vector<double> out{double(type), c.X(), c.Y(), c.Z(), g.Mass(), dir.X(), dir.Y(), dir.Z()};
  for (double& x : out) {
    if (!std::isfinite(x)) x = 0;
  }
  return out;
}

// How unlike two shapes are: 0 is the same. `size`: of the solid, to compare distances with.
double difference(const std::vector<double>& a, const std::vector<double>& b, double size, bool edge) {
  if (a.size() != doc::kShapeHintSize || b.size() != doc::kShapeHintSize || a[0] != b[0]) return 1e9;
  const double d = std::hypot(a[1] - b[1], a[2] - b[2], a[3] - b[3]) / size;
  double along = a[5] * b[5] + a[6] * b[6] + a[7] * b[7];
  if (edge) along = std::abs(along);
  return d + (1 - along) + std::abs(a[4] - b[4]) / std::max(1e-12, a[4] + b[4]);
}

}  // namespace

std::string shorten(std::string name, size_t max) {
  if (name.size() <= max) return name;
  size_t digits = 0;
  while (digits < name.size() && digits < 20 && name[digits] >= '0' && name[digits] <= '9') ++digits;
  return name.substr(0, digits) + "#" + hash(name);
}

TopTools_IndexedMapOfShape subShapes(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind) {
  TopTools_IndexedMapOfShape m;
  if (!shape.IsNull()) TopExp::MapShapes(shape, kind, m);
  return m;
}

Solid::Solid(TopoDS_Shape shape, const NamedFaces& faces, const std::string& rest) : shape_(std::move(shape)) {
  faces_ = subShapes(shape_, TopAbs_FACE);
  TopTools_IndexedMapOfShape edges = subShapes(shape_, TopAbs_EDGE);
  for (int i = 1; i <= edges.Extent(); ++i) {
    if (!BRep_Tool::Degenerated(TopoDS::Edge(edges(i)))) edges_.Add(edges(i));
  }
  TopExp::MapShapesAndUniqueAncestors(shape_, TopAbs_EDGE, TopAbs_FACE, edgeFaces_);
  TopExp::MapShapesAndUniqueAncestors(shape_, TopAbs_VERTEX, TopAbs_FACE, vertexFaces_);
  for (const auto& [face, names] : faces) {
    if (!faces_.Contains(face)) continue;
    Names& mine = names_[face];
    for (const auto& n : names) {
      if (std::find(mine.begin(), mine.end(), n) == mine.end()) mine.push_back(n);
    }
  }
  for (int i = 1; i <= faces_.Extent(); ++i) {
    Names& mine = names_[faces_(i)];
    if (!mine.empty()) continue;
    mine.push_back(rest + "?");
    ++unnamed_;
  }
  edgesOf_.resize(size_t(faces_.Extent()) + 1);
  facesOf_.resize(size_t(edges_.Extent()) + 1);
  for (int i = 1; i <= faces_.Extent(); ++i) {
    for (const auto& n : names_[faces_(i)]) named_[n].push_back(i);
  }
  for (int i = 1; i <= edges_.Extent(); ++i) {
    for (const auto& f : facesAt(edges_(i))) {
      const int k = faces_.FindIndex(f);
      facesOf_[size_t(i)].push_back(k);
      edgesOf_[size_t(k)].push_back(i);
    }
    const std::string n = name(edges_(i));
    if (n.find('#') != std::string::npos || facesOf_[size_t(i)].size() > 2) cut_[n].push_back(i);
  }
  Bnd_Box box;
  BRepBndLib::Add(shape_, box);
  if (box.IsVoid()) return;
  size_ = std::max(1e-6, std::sqrt(box.SquareExtent()));
  const gp_Pnt a = box.CornerMin(), b = box.CornerMax();
  middle_ = gp_Pnt((a.X() + b.X()) / 2, (a.Y() + b.Y()) / 2, (a.Z() + b.Z()) / 2);
}

Solid::Solid(std::shared_ptr<const Solid> own, const gp_Trsf& at) : own_(std::move(own)) {
  shape_ = own_->shape_.Moved(TopLoc_Location(at));
  faces_ = subShapes(shape_, TopAbs_FACE);
  const TopTools_IndexedMapOfShape edges = subShapes(shape_, TopAbs_EDGE);
  for (int i = 1; i <= edges.Extent(); ++i) {
    if (!BRep_Tool::Degenerated(TopoDS::Edge(edges(i)))) edges_.Add(edges(i));
  }
  TopExp::MapShapesAndUniqueAncestors(shape_, TopAbs_EDGE, TopAbs_FACE, edgeFaces_);
  TopExp::MapShapesAndUniqueAncestors(shape_, TopAbs_VERTEX, TopAbs_FACE, vertexFaces_);
  for (int i = 1; i <= faces_.Extent(); ++i) names_[faces_(i)] = own_->namesOf(own_->faces_(i));
  unnamed_ = own_->unnamed_, size_ = own_->size_;
}

double Solid::volume() const {
  if (own_) return own_->volume();
  if (volumes_.empty()) origin_ = middle_;
  volumes_.resize(size_t(faces_.Extent()) + 1, std::nan(""));
  double sum = 0;
  for (int i = 1; i <= faces_.Extent(); ++i) {
    double& v = volumes_[size_t(i)];
    if (std::isnan(v)) {
      // As BRepGProp::VolumeProperties does, but that reckons each face from its own middle, and
      // then they wouldn't add up.
      const TopoDS_Face& f = TopoDS::Face(faces_(i));
      BRepGProp_Face on(f);
      BRepGProp_Domain within(f);
      BRepGProp_Vinert g;
      g.SetLocation(origin_);
      // The quick way can be off by a hundredth on curved faces with an odd outline.
      if (BRepAdaptor_Surface(f, false).GetType() == GeomAbs_Plane) g.Perform(on, within);
      else g.Perform(on, within, 1e-4);
      v = g.Mass();
    }
    sum += v;
  }
  return sum;
}

void Solid::learnVolume(const Solid& from) const {
  if (own_ || from.own_) return;
  if (!volumes_.empty() || from.volumes_.empty()) return;
  origin_ = from.origin_;
  volumes_.resize(size_t(faces_.Extent()) + 1, std::nan(""));
  for (int i = 1; i <= faces_.Extent(); ++i) {
    const int k = from.faces_.FindIndex(faces_(i));
    if (k == 0) continue;
    const bool turned = from.faces_(k).Orientation() != faces_(i).Orientation();
    volumes_[size_t(i)] = turned ? -from.volumes_[size_t(k)] : from.volumes_[size_t(k)];
  }
}

const Names& Solid::namesOf(const TopoDS_Shape& face) const {
  static const Names none{"?"};
  const auto it = names_.find(face);
  return it == names_.end() ? none : it->second;
}

std::vector<TopoDS_Shape> Solid::facesAt(const TopoDS_Shape& edge) const {
  std::vector<TopoDS_Shape> out;
  const auto& map = edge.ShapeType() == TopAbs_VERTEX ? vertexFaces_ : edgeFaces_;
  if (!map.Contains(edge)) return out;
  for (const TopoDS_Shape& f : map.FindFromKey(edge)) out.push_back(f);
  return out;
}

std::string Solid::name(const TopoDS_Shape& s) const {
  if (s.ShapeType() == TopAbs_FACE) return namesOf(s)[0];
  std::vector<std::string> names;
  for (const auto& f : facesAt(s)) names.push_back(namesOf(f)[0]);
  return join(std::move(names));
}

std::string Solid::around(const TopoDS_Shape& s) const {
  std::vector<std::string> names;
  const auto parts = subShapes(s, s.ShapeType() == TopAbs_FACE ? TopAbs_EDGE : TopAbs_VERTEX);
  for (int i = 1; i <= parts.Extent(); ++i) names.push_back(name(parts(i)));
  std::sort(names.begin(), names.end());
  std::string all;
  for (const auto& n : names) all += n + ";";
  return hash(all);
}

std::vector<TopoDS_Shape> Solid::candidates(const ShapeRef& ref) const {
  std::vector<TopoDS_Shape> out;
  const auto with = [&](const std::string& n) -> const std::vector<int>& {
    static const std::vector<int> none;
    const auto it = named_.find(n);
    return it == named_.end() ? none : it->second;
  };
  if (ref.kind == "face") {
    for (int i : with(ref.name)) out.push_back(faces_(i));
    return out;
  }
  if (ref.kind == "vertex") {
    for (int i = 1; i <= vertexFaces_.Extent(); ++i) {
      if (name(vertexFaces_.FindKey(i)) == ref.name) out.push_back(vertexFaces_.FindKey(i));
    }
    return out;
  }
  std::set<int> found;
  const std::vector<std::string> want = split(ref.name);
  if (want.size() <= 2) {
    const std::vector<int>& others = with(want.back());
    for (int f : with(want[0])) {
      for (int e : edgesOf_[size_t(f)]) {
        const auto& at = facesOf_[size_t(e)];
        if (at.size() != want.size()) continue;
        const int other = at.size() == 1 ? f : at[0] == f ? at[1] : at[0];
        if (std::find(others.begin(), others.end(), other) != others.end()) found.insert(e);
      }
    }
  }
  if (const auto it = cut_.find(ref.name); it != cut_.end()) found.insert(it->second.begin(), it->second.end());
  for (int e : found) out.push_back(edges_(e));
  return out;
}

std::pair<std::vector<ShapeRef>, std::vector<ShapeRef>> Solid::referAll(EntityId body) const {
  std::pair<std::vector<ShapeRef>, std::vector<ShapeRef>> out;
  for (int i = 1; i <= faces_.Extent(); ++i) out.first.push_back(refer(faces_(i), body));
  for (int i = 1; i <= edges_.Extent(); ++i) out.second.push_back(refer(edges_(i), body));
  return out;
}

ShapeRef Solid::refer(const TopoDS_Shape& s, EntityId body) const {
  if (own_) {
    if (s.ShapeType() == TopAbs_FACE) return own_->refer(own_->faces_(faces_.FindIndex(s)), body);
    if (s.ShapeType() == TopAbs_VERTEX) return own_->refer(own_->vertexFaces_.FindKey(vertexFaces_.FindIndex(s)), body);
    return own_->refer(own_->edges_(edges_.FindIndex(s)), body);
  }
  ShapeRef r{s.ShapeType() == TopAbs_FACE ? "face" : s.ShapeType() == TopAbs_VERTEX ? "vertex" : "edge", body, name(s), {}, {}};
  if (candidates(r).size() > 1) {
    r.around = around(s);
    r.hint = hintOf(s);
  }
  return r;
}

Solid::Found Solid::find(const ShapeRef& ref) const {
  if (own_) {
    Found out = own_->find(ref);
    for (TopoDS_Shape& s : out.shapes) {
      const int face = own_->faces_.FindIndex(s), edge = own_->edges_.FindIndex(s);
      s = face ? faces_(face) : edge ? edges_(edge) : vertexFaces_.FindKey(own_->vertexFaces_.FindIndex(s));
    }
    return out;
  }
  Found out{candidates(ref)};
  // One left, or all the pieces of what used to be one.
  if (out.shapes.size() <= 1 || ref.around.empty()) return out;
  std::vector<TopoDS_Shape> close;
  for (const auto& s : out.shapes) {
    if (around(s) == ref.around) close.push_back(s);
  }
  if (close.size() == 1) return {close};
  const auto& from = close.empty() ? out.shapes : close;
  double best = 1e9, second = 1e9;
  TopoDS_Shape pick;
  for (const auto& s : from) {
    const double d = difference(ref.hint, hintOf(s), size_, ref.kind == "edge");
    if (d < best) {
      second = best, best = d, pick = s;
    } else {
      second = std::min(second, d);
    }
  }
  // Where the part is as it was, it is the very one, however close another lies.
  const bool same = best < 1e-7 && second > 1e-5;
  if (same || (best < 1e8 && second > 3 * best + 0.05)) return {{pick}};
  return {out.shapes, true};
}

}  // namespace aiocad::part
