// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/hatching.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <utility>

#include "document/geometry.h"
#include "error.h"
#include "geom2d/region.h"

namespace aiocad::doc {

namespace {

using geom2d::Box2;
using geom2d::Curve;
using geom2d::Region;
using geom2d::Vec2;

constexpr size_t kMaxAnchors = 10000;  // as the schema allows

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

double fine(double size) { return std::max(size * 1e-4, 1e-6); }

struct Source {
  EntityId id;
  size_t index;  // of the entity's curves
};

struct Curves {
  std::vector<Curve> curves;
  std::vector<Source> from;
  void add(const Entity& e) {
    size_t i = 0;
    for (auto& c : curvesOf(e)) {
      curves.push_back(std::move(c));
      from.push_back({e.id, i++});
    }
  }
};

Curves curvesOfAnchors(const Anchors& as, const FindEntity& find) {
  Curves out;
  for (const Anchor& a : as) {
    if (const Entity* e = find(a.id)) out.add(*e);
  }
  return out;
}

Box2 boxOf(const std::vector<Curve>& curves) {
  Box2 b;
  for (const auto& c : curves) b.add(geom2d::bounds(c));
  return b;
}

Boundary boundaryFrom(const Region& r) {
  Boundary b;
  for (const auto& l : r.exact) {
    for (const auto& v : l.vertices) b.vertices.push_back({v.p.x, v.p.y, v.bulge});
    b.loops.push_back(double(l.vertices.size()));
  }
  return b;
}

std::vector<geom2d::Polyline> loopsOf(const Entity& hatch) {
  const Points& v = std::get<Points>(hatch.props.at("vertices"));
  std::vector<geom2d::Polyline> out;
  size_t at = 0;
  for (double n : std::get<Numbers>(hatch.props.at("loops"))) {
    geom2d::Polyline pl;
    pl.closed = true;
    for (size_t i = 0; i < size_t(n) && at < v.size(); ++i, ++at) pl.vertices.push_back({{v[at].x, v[at].y}, v[at].w});
    out.push_back(std::move(pl));
  }
  return out;
}

std::vector<Vec2> outlineOf(const geom2d::Polyline& pl, double tolerance) {
  std::vector<Vec2> out;
  for (const auto& s : geom2d::segments(pl)) {
    auto p = geom2d::tessellate(s.curve, tolerance);
    if (s.reversed) std::reverse(p.begin(), p.end());
    out.insert(out.end(), p.begin(), p.end() - 1);
  }
  return out;
}

Box2 boxOf(const std::vector<geom2d::Polyline>& loops) {
  Box2 b;
  for (const auto& l : loops) {
    for (const auto& s : geom2d::segments(l)) b.add(geom2d::bounds(s.curve));
  }
  return b;
}

// The nearest of the curves to p, if it is within `reach`.
struct Near {
  size_t curve;
  double t;
};
class Finder {
 public:
  explicit Finder(const std::vector<Curve>& curves) : curves_(curves) {
    for (const auto& c : curves) boxes_.push_back(geom2d::bounds(c));
  }
  std::optional<Near> at(Vec2 p, double reach) const {
    std::optional<Near> best;
    // Neighbouring places are mostly on the same curve.
    if (last_ < curves_.size()) look(last_, p, reach * 0.1, best);
    for (size_t i = 0; !best && i < curves_.size(); ++i) look(i, p, reach * 0.1, best);
    for (size_t i = 0; !best && i < curves_.size(); ++i) look(i, p, reach, best);
    if (best) last_ = best->curve;
    return best;
  }

 private:
  void look(size_t i, Vec2 p, double reach, std::optional<Near>& best) const {
    if (!boxes_[i].inflated(reach).contains(p)) return;
    const auto c = geom2d::closest(curves_[i], p);
    if (c.distance <= reach) best = Near{i, c.t};
  }
  const std::vector<Curve>& curves_;
  std::vector<Box2> boxes_;
  mutable size_t last_ = SIZE_MAX;
};

bool closedShape(const Entity& e) {
  if (e.type == "circle") return true;
  if (e.type == "polyline" || e.type == "spline") return std::get<bool>(e.props.at("closed"));
  return e.type == "ellipse" && std::fabs(std::get<double>(e.props.at("end_param")) -
                                          std::get<double>(e.props.at("start_param"))) >= 360 - 1e-9;
}

// A closed object's outline, bulges kept where it has them.
Points closedLoop(const Entity& e, double tolerance) {
  if (e.type == "polyline" && !closedShape(e)) bad("the polyline isn't closed");
  if (!closedShape(e)) bad("only closed shapes can be hatched: pick inside the area instead");
  if (e.type == "polyline") return std::get<Points>(e.props.at("vertices"));
  if (e.type == "circle") {
    const Point c = std::get<Point>(e.props.at("centre"));
    const double r = std::get<double>(e.props.at("radius"));
    return {{c.x + r, c.y, 1}, {c.x - r, c.y, 1}};
  }
  const Curve c = toCurve(e);
  Points out;
  for (const auto& p : geom2d::tessellate(c, std::min(std::max(tolerance, 1e-6), fine(geom2d::bounds(c).diagonal())))) {
    out.push_back({p.x, p.y, 0});
  }
  if (out.size() > 1 && geom2d::dist({out.front().x, out.front().y}, {out.back().x, out.back().y}) <= 1e-9) {
    out.pop_back();
  }
  return out;
}

void attach(Boundary& b, const std::vector<const Entity*>& objects) {
  if (objects.size() > kMaxAnchors) return;
  for (const Entity* e : objects) {
    if (!anchorable(*e)) return b.anchors.clear();
    b.anchors.push_back({e->id, ""});
  }
}

// Is it one outline, with nothing but holes in it? Then it is the region around a place.
// Otherwise each loop is an object of its own.
bool oneRegion(const std::vector<std::vector<Vec2>>& outlines) {
  if (outlines.size() < 2) return true;
  for (size_t i = 1; i < outlines.size(); ++i) {
    for (const Vec2 p : outlines[i]) {
      if (!geom2d::insideLoop(outlines[0], p)) return false;
    }
    for (size_t j = 1; j < outlines.size(); ++j) {
      if (j != i && geom2d::insideLoop(outlines[j], outlines[i].front())) return false;
    }
  }
  return true;
}

}  // namespace

std::optional<Boundary> boundaryAt(const std::vector<Entity>& objects, Vec2 pick, double tolerance) {
  Curves all;
  for (const Entity& e : objects) all.add(e);
  auto found = geom2d::findRegion(all.curves, pick, tolerance);
  if (!found) return std::nullopt;
  std::set<EntityId> ids;
  for (size_t c : found->curves) ids.insert(all.from[c].id);
  std::vector<const Entity*> bounding;
  for (const Entity& e : objects) {
    if (ids.erase(e.id)) bounding.push_back(&e);
  }
  // Again with those alone, closer than a pixel at the zoom it was picked at.
  Box2 box;
  for (const auto& p : found->loops[0]) box.add(p);
  if (const double close = fine(box.diagonal()); close < tolerance) {
    Curves few;
    for (const Entity* e : bounding) few.add(*e);
    if (auto better = geom2d::findRegion(few.curves, pick, close); better && better->loops.size() == found->loops.size()) {
      found = std::move(better);
    }
  }
  Boundary b = boundaryFrom(*found);
  attach(b, bounding);
  return b;
}

Boundary boundaryOf(const std::vector<Entity>& objects, double tolerance) {
  Boundary b;
  std::vector<const Entity*> bounding;
  for (const Entity& e : objects) {
    const Points l = closedLoop(e, tolerance);
    if (l.size() < 2) bad("a shape is too small to hatch");
    b.vertices.insert(b.vertices.end(), l.begin(), l.end());
    b.loops.push_back(double(l.size()));
    bounding.push_back(&e);
  }
  attach(b, bounding);
  return b;
}

HatchState hatchState(const Entity& hatch, const FindEntity& find) {
  const Anchors& as = std::get<Anchors>(hatch.props.at("anchors"));
  if (as.empty()) return HatchState::Free;
  const Curves on = curvesOfAnchors(as, find);
  const auto loops = loopsOf(hatch);
  const double reach = 5 * fine(boxOf(loops).diagonal());
  const Finder finder(on.curves);
  for (const auto& l : loops) {
    for (const auto& s : geom2d::segments(l)) {
      for (const Vec2 p : {geom2d::start(s.curve), geom2d::midpoint(s.curve)}) {
        if (!finder.at(p, reach)) return HatchState::Open;
      }
    }
  }
  return HatchState::Follows;
}

std::optional<Boundary> followBoundary(const Entity& before, const FindEntity& was, const Entity& after,
                                       const FindEntity& now) {
  const Anchors& as = std::get<Anchors>(after.props.at("anchors"));
  const Curves next = curvesOfAnchors(as, now);
  if (next.curves.empty()) return std::nullopt;
  const auto loops = loopsOf(before);
  const double size = boxOf(loops).diagonal();
  const double nextSize = boxOf(next.curves).diagonal();
  if (!(size > 0) || !(nextSize > 0)) return std::nullopt;
  std::vector<std::vector<Vec2>> outlines;
  for (const auto& l : loops) outlines.push_back(outlineOf(l, fine(size)));

  std::optional<Boundary> out;
  if (!oneRegion(outlines)) {
    std::vector<Entity> objects;
    for (const Anchor& a : as) {
      const Entity* e = now(a.id);
      if (!e || !closedShape(*e)) return std::nullopt;
      objects.push_back(*e);
    }
    out = boundaryOf(objects, fine(nextSize));
  } else {
    // The longest pieces of the outline: which curve each is on, and on which side the hatch is.
    struct Sample {
      Vec2 at, inward;
      double weight;
    };
    const auto inOld = [&](Vec2 p) {
      for (size_t i = 0; i < outlines.size(); ++i) {
        if (geom2d::insideLoop(outlines[i], p) != (i == 0)) return false;
      }
      return true;
    };
    std::vector<Sample> samples;
    for (const auto& s : geom2d::segments(loops[0])) {
      const Vec2 p = geom2d::midpoint(s.curve);
      const Vec2 n = geom2d::perp(geom2d::unit(geom2d::end(s.curve) - geom2d::start(s.curve)));
      const double length = geom2d::length(s.curve);
      const double d = std::min(size * 1e-3, length * 0.1);
      const bool left = inOld(p + n * d);
      if (!left && !inOld(p - n * d)) continue;
      samples.push_back({p, left ? n : -n, length});
    }
    constexpr size_t kSamples = 12;
    std::stable_sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.weight > b.weight; });
    if (samples.size() > kSamples) samples.resize(kSamples);

    const Curves prev = curvesOfAnchors(std::get<Anchors>(before.props.at("anchors")), was);
    const Finder onPrev(prev.curves), onNext(next.curves);
    // Where each sample is now, and which way is in.
    std::vector<Sample> moved;
    for (const Sample& s : samples) {
      const auto old = onPrev.at(s.at, 5 * fine(size));
      size_t to = next.curves.size();
      if (old) {
        const Source& src = prev.from[old->curve];
        size_t of = 0, ofPrev = 0;
        for (size_t i = 0; i < next.from.size(); ++i) {
          if (next.from[i].id != src.id) continue;
          ++of;
          if (next.from[i].index == src.index) to = i;
        }
        for (const Source& p : prev.from) ofPrev += p.id == src.id;
        if (of != ofPrev || (to < next.curves.size() && next.curves[to].index() != prev.curves[old->curve].index())) {
          to = next.curves.size();
        }
      }
      if (to == next.curves.size()) {  // it was cut up or replaced: what is there now?
        if (const auto here = onNext.at(s.at, 5 * fine(size))) moved.push_back(s);
        continue;
      }
      const Curve &from = prev.curves[old->curve], &c = next.curves[to];
      const auto here = geom2d::closest(c, s.at);
      if (here.distance <= fine(size)) {  // the part of the boundary it was on hasn't moved
        moved.push_back(s);
        continue;
      }
      const auto r0 = geom2d::range(from), r1 = geom2d::range(c);
      const double t = r1.t0 + (old->t - r0.t0) / (r0.t1 - r0.t0) * (r1.t1 - r1.t0);
      const bool left = geom2d::cross(geom2d::derivativeAt(from, old->t), s.inward) > 0;
      const Vec2 n = geom2d::perp(geom2d::unit(geom2d::derivativeAt(c, t)));
      moved.push_back({geom2d::pointAt(c, t), left ? n : -n, s.weight});
    }
    // The region with most of them. A boundary turned over as a whole has it on the other side.
    const double scale = std::min(size, nextSize);
    std::vector<std::pair<Region, double>> found;
    for (const double side : {1.0, -1.0}) {
      for (const double in : {5e-4, 2e-5}) {
        for (const Sample& s : moved) {
          const Vec2 pick = s.at + s.inward * (side * in * scale);
          const auto same = std::find_if(found.begin(), found.end(), [&](const auto& f) { return geom2d::inside(f.first, pick); });
          if (same != found.end()) {
            same->second += s.weight;
          } else if (auto r = geom2d::findRegion(next.curves, pick, scale * in * 0.2)) {
            found.emplace_back(std::move(*r), s.weight);
          }
        }
        if (!found.empty()) break;
      }
      if (!found.empty()) break;
    }
    if (found.empty()) return std::nullopt;
    const auto best = std::max_element(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    out = boundaryFrom(best->first);
  }
  out->anchors = as;
  return out;
}

}  // namespace aiocad::doc
