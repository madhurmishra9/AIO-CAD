// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/suggest.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

#include "document/geometry.h"
#include "error.h"

namespace aiocad::doc {

namespace {

using geom2d::Vec2;

size_t vertexCount(const Entity& e) { return std::get<Points>(e.props.at("vertices")).size(); }

// The parts of `e` that are points; without `inner`, only its ends.
std::vector<Part> pointParts(const Entity& e, bool inner) {
  std::vector<Part> out;
  if (e.type == "polyline") {
    for (size_t i = 0; i < vertexCount(e); ++i) out.push_back({PartKind::Vertex, i});
    return out;
  }
  for (PartKind k : {PartKind::Whole, PartKind::Start, PartKind::End, PartKind::Mid, PartKind::Centre}) {
    if (!inner && (k == PartKind::Mid || k == PartKind::Centre)) continue;
    if (anchorPoint(e, {k})) out.push_back({k});
  }
  return out;
}

// Existing constraints, so that they aren't offered again.
std::set<std::string> existing(const Document& d) {
  std::set<std::string> out;
  for (EntityId id : d.list("constraint")) {
    const auto e = d.get(id);
    if (!e) continue;
    const Anchors& as = std::get<Anchors>(e->props.at("anchors"));
    const std::string& kind = std::get<std::string>(e->props.at("kind"));
    out.insert(kind + " " + anchorsText(as));
    out.insert(kind + " " + anchorsText(Anchors(as.rbegin(), as.rend())));
  }
  return out;
}

}  // namespace

std::vector<Suggestion> suggestRules(const Document& d, const std::vector<EntityId>& ids) {
  std::vector<Entity> es;
  size_t lines = 0, round = 0, ellipses = 0, points = 0, splines = 0;
  for (EntityId id : ids) {
    auto e = d.getPending(id);
    if (!e || !anchorable(*e)) return {};
    lines += e->type == "line";
    round += e->type == "circle" || e->type == "arc";
    ellipses += e->type == "ellipse";
    points += e->type == "point";
    splines += e->type == "spline";
    es.push_back(std::move(*e));
  }
  const size_t n = es.size();
  if (n == 0) return {};
  const std::set<std::string> have = existing(d);
  std::vector<Suggestion> out;
  const auto offer = [&](const char* kind, std::vector<Anchors> each) {
    std::erase_if(each, [&](const Anchors& as) { return have.count(std::string(kind) + " " + anchorsText(as)) > 0; });
    if (!each.empty()) out.push_back({kind, std::move(each)});
  };
  const auto whole = [&](size_t i) { return Anchor{es[i].id, ""}; };
  // The first with each of the others.
  const auto chain = [&] {
    std::vector<Anchors> each;
    for (size_t i = 1; i < n; ++i) each.push_back({whole(0), whole(i)});
    return each;
  };
  const auto single = [&] {
    std::vector<Anchors> each;
    for (size_t i = 0; i < n; ++i) each.push_back({whole(i)});
    return each;
  };
  const auto isPoint = [&](size_t i) { return es[i].type == "point"; };
  const size_t p = n == 2 && isPoint(1) && !isPoint(0) ? 1 : 0;  // the point of a point and a curve

  if (n == 2) {
    std::optional<Anchors> nearest;
    double best = 0;
    for (const Part& a : pointParts(es[0], false)) {
      for (const Part& b : pointParts(es[1], false)) {
        const double dist = geom2d::norm(*anchorPoint(es[0], a) - *anchorPoint(es[1], b));
        if (nearest && dist >= best) continue;
        best = dist;
        nearest = Anchors{{es[0].id, partName(a)}, {es[1].id, partName(b)}};
      }
    }
    if (nearest) offer("coincident", {*nearest});
  }
  if (n == 2 && points == 1 && lines + round + ellipses == 1) offer("point_on_curve", {{whole(p), whole(1 - p)}});
  if (n == 2 && points == 1 && lines == 1) offer("midpoint", {{whole(p), whole(1 - p)}});
  if (lines == n && n >= 2) offer("parallel", chain());
  if (lines == 2 && n == 2) offer("perpendicular", chain());
  if (n == 2 && lines + round + ellipses == 2 && lines < 2) offer("tangent", chain());
  if (n >= 2 && round + ellipses == n) offer("concentric", chain());
  if (n >= 2 && (lines == n || round == n || ellipses == n)) offer("equal", chain());
  if (n == 3 && points == 2 && lines == 1) {
    Anchors as;
    for (size_t i = 0; i < 3; ++i) {
      if (isPoint(i)) as.push_back(whole(i));
    }
    for (size_t i = 0; i < 3; ++i) {
      if (!isPoint(i)) as.push_back(whole(i));
    }
    offer("symmetric", {as});
  }
  if (lines == n) {
    offer("horizontal", single());
    offer("vertical", single());
  } else if (n == 2 && points == 2) {
    offer("horizontal", chain());
    offer("vertical", chain());
  }
  if (splines == 0) offer("fixed", single());
  return out;
}

std::string nearestPart(const Document& d, EntityId id, Vec2 at, bool curve) {
  const auto e = d.getPending(id);
  if (!e) throw Error(ErrorKind::NotFound, "no entity #" + std::to_string(id));
  std::optional<Part> best;
  double distance = 0;
  const auto consider = [&](const Part& p, double dist) {
    if (!best || dist < distance) best = p, distance = dist;
  };
  if (e->type == "sketch") {
    if (!curve) {
      best = Part{PartKind::Origin};
    } else {
      best = Part{std::fabs(at.y) <= std::fabs(at.x) ? PartKind::XAxis : PartKind::YAxis};
    }
  } else if (anchorable(*e)) {
    if (!curve) {
      for (const Part& p : pointParts(*e, true)) consider(p, geom2d::norm(*anchorPoint(*e, p) - at));
    } else if (e->type == "polyline") {
      for (size_t i = 0; i < vertexCount(*e); ++i) {
        const Part p{PartKind::Segment, i};
        if (const auto c = anchorCurve(*e, p)) consider(p, geom2d::closest(*c, at).distance);
      }
    } else if (anchorCurve(*e, {})) {
      best = Part{};
    }
  }
  if (!best) {
    throw Error(ErrorKind::InvalidArgument, curve ? "pick a line, circle, arc or ellipse" : "that object has no point to use");
  }
  return partName(*best);
}

}  // namespace aiocad::doc
