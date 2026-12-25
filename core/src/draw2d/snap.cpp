// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/snap.h"

#include <algorithm>
#include <cmath>

#include "document/geometry.h"
#include "error.h"

namespace aiocad::draw2d {

using geom2d::Curve;
using geom2d::Vec2;

namespace {

constexpr int kMaxDepth = 16;

const doc::Point* pointProp(const doc::Entity& e, const char* n) {
  auto it = e.props.find(n);
  return it == e.props.end() ? nullptr : std::get_if<doc::Point>(&it->second);
}
double numberProp(const doc::Entity& e, const char* n) {
  auto it = e.props.find(n);
  const double* v = it == e.props.end() ? nullptr : std::get_if<double>(&it->second);
  return v ? *v : 0.0;
}
doc::EntityId refProp(const doc::Entity& e, const char* n) {
  auto it = e.props.find(n);
  const doc::Ref* v = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  return v ? v->id : doc::kNoEntity;
}

void collect(const Scene& scene, const doc::Entity& e, const geom2d::Affine& m, int depth, SnapGeometry& out) {
  if (e.type == "point") {
    if (const auto* p = pointProp(e, "position")) out.points.push_back({m.apply(doc::vec(*p)), kSnapNode});
    return;
  }
  if (e.type == "leader" || e.type == "centre_mark") {
    const doc::Points& p = std::get<doc::Points>(e.props.at("points"));
    const size_t count = e.type == "leader" ? p.size() : 1;
    for (size_t i = 0; i < count; ++i) out.points.push_back({m.apply({p[i].x, p[i].y}), e.type == "leader" ? kSnapEndpoint : kSnapCentre});
    return;
  }
  if (e.type == "table") {
    const Vec2 at = doc::vec(*pointProp(e, "position"));
    double w = 0, h = 0;
    for (const double c : std::get<doc::Numbers>(e.props.at("columns"))) w += c;
    for (const double r : std::get<doc::Numbers>(e.props.at("rows"))) h += r;
    for (const Vec2 q : {at, at + Vec2{w, 0}, at - Vec2{0, h}, at + Vec2{w, -h}}) out.points.push_back({m.apply(q), kSnapEndpoint});
    return;
  }
  if (e.type == "text" || e.type == "field") {
    if (const auto* p = pointProp(e, "position")) out.points.push_back({m.apply(doc::vec(*p)), kSnapInsertion});
    return;
  }
  if (e.type == "insert") {
    if (const auto* p = pointProp(e, "position")) out.points.push_back({m.apply(doc::vec(*p)), kSnapInsertion});
    if (depth >= kMaxDepth) return;
    const doc::Entity* block = scene.find(refProp(e, "block"));
    if (!block) return;
    const auto* base = pointProp(*block, "base");
    const auto* pos = pointProp(e, "position");
    if (!base || !pos) return;
    const geom2d::Affine local = geom2d::Affine::translate(Vec2{} - doc::vec(*base))
                                     .then(geom2d::Affine::scale(numberProp(e, "scale_x"), numberProp(e, "scale_y")))
                                     .then(geom2d::Affine::rotate(numberProp(e, "rotation") * doc::kDegToRad))
                                     .then(geom2d::Affine::translate(doc::vec(*pos)))
                                     .then(m);
    for (EntityId id : scene.members(block->id)) {
      if (const doc::Entity* member = scene.find(id)) collect(scene, *member, local, depth + 1, out);
    }
    return;
  }
  if (!doc::isCurveType(e.type)) return;
  std::vector<Curve> curves;
  try {
    curves = doc::curvesOf(e);
  } catch (const Error&) {
    return;
  }
  const bool identity = m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.tx == 0 && m.ty == 0;
  for (auto& c : curves) {
    try {
      geom2d::validate(c);
      out.curves.push_back(identity ? std::move(c) : geom2d::transform(c, m));
    } catch (const Error&) {
    }
  }
  if (e.type == "polyline") {
    // Vertices (curves give segment ends too, but zero-length segments are skipped there).
    const auto pl = doc::toPolyline(e);
    for (const auto& v : pl.vertices) out.points.push_back({m.apply(v.p), kSnapEndpoint});
  }
}

// Ties (several kinds at one point) go to the more significant kind.
int rank(SnapKind k) {
  switch (k) {
    case kSnapInsertion: return 0;
    case kSnapNode: return 1;
    case kSnapEndpoint: return 2;
    case kSnapIntersection: return 3;
    case kSnapCentre: return 4;
    case kSnapQuadrant: return 5;
    case kSnapMidpoint: return 6;
    case kSnapPerpendicular: return 7;
    case kSnapTangent: return 8;
    default: return 9;
  }
}

struct Best {
  SnapResult r;
  double d = HUGE_VAL;
  void offer(SnapKind kind, Vec2 p, double dist, EntityId id, EntityId id2 = 0) {
    const double tie = r.kind == kSnapNone ? 0.0 : 1e-9 * std::max(1.0, d);
    if (r.kind == kSnapNone || dist < d - tie || (dist <= d + tie && rank(kind) < rank(r.kind))) {
      d = dist;
      r = {kind, p, id, id2};
    }
  }
};

}  // namespace

SnapGeometry snapGeometry(const Scene& scene, const doc::Entity& e) {
  SnapGeometry g;
  collect(scene, e, geom2d::Affine{}, 0, g);
  return g;
}

SnapResult snap(const std::vector<SnapCandidate>& near, const SnapQuery& q) {
  const Vec2 cur = q.cursor;
  const double ap = q.aperture;
  auto want = [&](SnapKind k) { return (q.kinds & k) != 0; };
  Best best, nearest;
  for (const auto& cand : near) {
    const SnapGeometry& g = *cand.geometry;
    for (const auto& pt : g.points) {
      if (!want(pt.kind)) continue;
      const double d = geom2d::dist(pt.p, cur);
      if (d <= ap) best.offer(pt.kind, pt.p, d, cand.id);
    }
    for (const Curve& c : g.curves) {
      const geom2d::Closest on = geom2d::closest(c, cur);
      const bool onCurve = on.distance <= ap;
      if (want(kSnapEndpoint) && !geom2d::closed(c)) {
        for (Vec2 p : {geom2d::start(c), geom2d::end(c)}) {
          const double d = geom2d::dist(p, cur);
          if (d <= ap) best.offer(kSnapEndpoint, p, d, cand.id);
        }
      }
      if (want(kSnapMidpoint) && !geom2d::closed(c) &&
          (std::holds_alternative<geom2d::Line>(c) || std::holds_alternative<geom2d::Arc>(c))) {
        const Vec2 p = geom2d::midpoint(c);
        const double d = geom2d::dist(p, cur);
        if (d <= ap) best.offer(kSnapMidpoint, p, d, cand.id);
      }
      std::optional<Vec2> centre;
      std::vector<Vec2> quads;
      if (const auto* ci = std::get_if<geom2d::Circle>(&c)) {
        centre = ci->c;
        for (int k = 0; k < 4; ++k) quads.push_back(ci->c + geom2d::polar(k * geom2d::kPi / 2, ci->r));
      } else if (const auto* a = std::get_if<geom2d::Arc>(&c)) {
        centre = a->c;
        const double sw = geom2d::sweep(a->start, a->end);
        for (int k = 0; k < 4; ++k) {
          const double ang = k * geom2d::kPi / 2;
          if (geom2d::sweep(a->start, ang) <= sw + 1e-12) quads.push_back(a->c + geom2d::polar(ang, a->r));
        }
      } else if (const auto* el = std::get_if<geom2d::Ellipse>(&c)) {
        centre = el->c;
        const auto r = geom2d::range(c);
        for (int k = 0; k < 4; ++k) {
          double t = k * geom2d::kPi / 2;
          while (t < r.t0 - 1e-12) t += geom2d::kTwoPi;
          if (t <= r.t1 + 1e-12) quads.push_back(geom2d::pointAt(c, t));
        }
      }
      if (centre && want(kSnapCentre)) {
        // At the centre itself, or anywhere on the curve (as AutoCAD: hover the circle).
        const double d = std::min(geom2d::dist(*centre, cur), onCurve ? on.distance + ap * 0.5 : HUGE_VAL);
        if (d <= ap * 1.5) best.offer(kSnapCentre, *centre, d, cand.id);
      }
      if (want(kSnapQuadrant)) {
        for (Vec2 p : quads) {
          const double d = geom2d::dist(p, cur);
          if (d <= ap) best.offer(kSnapQuadrant, p, d, cand.id);
        }
      }
      if (q.from && want(kSnapPerpendicular)) {
        for (Vec2 p : geom2d::perpendicularPoints(c, *q.from)) {
          const double d = geom2d::dist(p, cur);
          if (d <= ap) best.offer(kSnapPerpendicular, p, d, cand.id);
        }
      }
      if (q.from && want(kSnapTangent)) {
        for (Vec2 p : geom2d::tangentPoints(c, *q.from)) {
          const double d = geom2d::dist(p, cur);
          if (d <= ap) best.offer(kSnapTangent, p, d, cand.id);
        }
      }
      if (want(kSnapNearest) && onCurve) nearest.offer(kSnapNearest, on.point, on.distance, cand.id);
    }
  }
  if (want(kSnapIntersection)) {
    // Between curves of different entities (and of one polyline), near the cursor.
    for (size_t i = 0; i < near.size(); ++i) {
      for (size_t j = i; j < near.size(); ++j) {
        const auto& ci = near[i].geometry->curves;
        const auto& cj = near[j].geometry->curves;
        for (size_t a = 0; a < ci.size(); ++a) {
          if (geom2d::closest(ci[a], cur).distance > ap) continue;
          for (size_t b = (i == j ? a + 1 : 0); b < cj.size(); ++b) {
            if (geom2d::closest(cj[b], cur).distance > ap) continue;
            std::vector<geom2d::Hit> hits;
            try {
              hits = geom2d::intersect(ci[a], cj[b]);
            } catch (const Error&) {
              continue;
            }
            for (const auto& h : hits) {
              // Adjacent polyline segments meet at their shared vertex: that's an endpoint.
              if (i == j && (geom2d::dist(h.point, geom2d::start(ci[a])) < 1e-9 ||
                             geom2d::dist(h.point, geom2d::end(ci[a])) < 1e-9)) {
                continue;
              }
              const double d = geom2d::dist(h.point, cur);
              if (d <= ap) best.offer(kSnapIntersection, h.point, d, near[i].id, near[j].id);
            }
          }
        }
      }
    }
  }
  if (best.r.kind != kSnapNone) return best.r;
  if (nearest.r.kind != kSnapNone) return nearest.r;
  if (want(kSnapGrid) && q.grid > 0) {
    return {kSnapGrid, {std::round(cur.x / q.grid) * q.grid, std::round(cur.y / q.grid) * q.grid}, 0, 0};
  }
  return {kSnapNone, cur, 0, 0};
}

}  // namespace aiocad::draw2d
