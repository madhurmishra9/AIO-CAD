// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/drag.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "document/geometry.h"
#include "document/measure.h"

namespace aiocad::doc {

using geom2d::Vec2;

namespace {

const Anchors* anchorsOf(const Entity& e) {
  const auto it = e.props.find("anchors");
  return it == e.props.end() ? nullptr : &std::get<Anchors>(it->second);
}

}  // namespace

RuleDrag::RuleDrag(const Document& d, EntityId id, const std::string& grip, const solver::CancelFn& cancelled)
    : id_(id), radius_(grip == "radius") {
  const auto part = radius_ ? std::optional<Part>(Part{}) : parsePart(grip);
  if (!part) throw Error(ErrorKind::InvalidArgument, "'" + grip + "' isn't a grip");
  grip_ = *part;

  // One state of the document, however long this takes.
  std::vector<Entity> all;
  do {
    revision_ = d.revision();
    all = d.snapshot();
  } while (d.revision() != revision_);
  std::map<EntityId, const Entity*> byId;
  for (const Entity& e : all) {
    byId[e.id] = &e;
    if (const Anchors* as = anchorsOf(e)) {
      for (const Anchor& a : *as) holders_[a.id].insert(e.id);
    }
  }
  view_.holders = [this](EntityId i) {
    const auto it = holders_.find(i);
    return it == holders_.end() ? std::set<EntityId>{} : it->second;
  };
  view_.find = [&byId](EntityId i) -> const Entity* {
    const auto it = byId.find(i);
    return it == byId.end() ? nullptr : it->second;
  };
  const std::vector<EntityId> group = connectedRules(view_, id);
  if (!byId.count(id) || group.empty()) throw Error(ErrorKind::InvalidArgument, "nothing constrains #" + std::to_string(id));
  // From here on only the group matters.
  const auto keep = [&](EntityId i) {
    if (const Entity* e = view_.find(i)) entities_.emplace(i, *e);
  };
  for (EntityId r : group) {
    keep(r);
    for (const Anchor& a : *anchorsOf(*byId.at(r))) {
      if (entities_.count(a.id)) continue;
      const Entity& e = *byId.at(a.id);
      keep(a.id);
      if (const auto l = e.props.find("layer"); l != e.props.end()) keep(std::get<Ref>(l->second).id);
      for (EntityId h : view_.holders(a.id)) {
        const Entity& on = *byId.at(h);
        if (on.type != "dimension") continue;
        keep(h);
        for (const Anchor& b : *anchorsOf(on)) keep(b.id);  // its other end may be elsewhere
      }
    }
  }
  view_.find = [this](EntityId i) -> const Entity* {
    const auto it = entities_.find(i);
    return it == entities_.end() ? nullptr : &it->second;
  };

  sketch_ = std::make_unique<RuleSketch>(group, view_);
  sketch_->complete();
  if (sketch_->valueCount() > kMaxGroupValues) {
    throw Error(ErrorKind::Conflict, "Too much geometry is joined by constraints to solve");
  }
  const solver::Targets main = targets({}, false), whole = targets({}, true);
  if (whole.points.size() + whole.radii.size() > main.points.size() + main.radii.size()) {
    whole_ = std::make_unique<solver::Drag>(sketch_->sketch(), whole, cancelled);
  }
  drag_ = std::make_unique<solver::Drag>(sketch_->sketch(), main, cancelled);
}

solver::Targets RuleDrag::targets(Vec2 to, bool whole) const {
  const Entity& e = entities_.at(id_);
  const RuleSketch::Placed& p = sketch_->placed().at(id_);
  const auto at = [&](int i) { return sketch_->sketch().points[size_t(i)].at; };
  const double r = p.curve >= 0 ? sketch_->sketch().curves[size_t(p.curve)].radius : 0;
  solver::Targets t;
  const auto moved = [&](std::initializer_list<int> points, Vec2 by) {
    for (int i : points) {
      if (i >= 0) t.points.push_back({i, at(i) + by});
    }
  };
  const bool round = e.type == "circle" || e.type == "arc";
  if (radius_ && round) {
    t.radii.push_back({p.curve, std::max(1e-6, geom2d::dist(to, at(p.centre)))});
    if (whole) moved({p.centre}, {});
    return t;
  }
  const auto was = radius_ ? std::nullopt : anchorPoint(e, grip_);
  if (!was) throw Error(ErrorKind::InvalidArgument, "that isn't a grip of a " + e.type);
  switch (grip_.kind) {
    case PartKind::Mid: moved({p.a, p.b}, to - *was); break;
    case PartKind::Centre:
      moved({p.centre}, to - *was);
      if (!whole) break;
      moved({p.focus, p.a, p.b}, to - *was);
      if (p.curve >= 0) t.radii.push_back({p.curve, r});
      break;
    case PartKind::Vertex: t.points.push_back({p.vertices.at(grip_.index), to}); break;
    default: {
      const bool end = grip_.kind == PartKind::End;
      int k = end ? p.b : p.a;
      if (e.type == "polyline") k = p.vertices.at(end ? p.vertices.size() - 1 : 0);
      if (e.type == "arc") {  // an arc's end runs round its circle
        const Vec2 c = at(p.centre), u = geom2d::unit(to - c);
        if (whole) {
          moved({p.centre}, {});
          t.radii.push_back({p.curve, r});
        }
        to = u == Vec2{} ? *was : c + u * r;
      }
      t.points.push_back({k, to});
    }
  }
  return t;
}

const std::map<EntityId, Entity>& RuleDrag::move(Vec2 to) {
  const auto solve = [&]() -> const solver::Solution& {
    if (whole_) {
      const solver::Targets t = targets(to, true);
      const solver::Solution& s = whole_->move(t);
      const auto there = [&](const auto& g) { return geom2d::dist(s.points[size_t(g.point)], g.at) < 1e-6; };
      const auto sized = [&](const auto& g) { return std::abs(s.radii[size_t(g.curve)] - g.radius) < 1e-6; };
      if (std::all_of(t.points.begin(), t.points.end(), there) && std::all_of(t.radii.begin(), t.radii.end(), sized)) {
        return s;
      }
    }
    return drag_->move(targets(to, false));
  };
  const solver::Solution& s = solve();
  try {
    std::map<EntityId, Entity> next = sketch_->apply(s);
    follow(next);
    changed_ = std::move(next);
  } catch (const RuleError&) {
    // It would change a value that is set by an expression: stay at the last place that doesn't.
  }
  return changed_;
}

// Dimensions go along with what they measure.
void RuleDrag::follow(std::map<EntityId, Entity>& changed) const {
  const auto find = [&](EntityId i) -> const Entity* {
    const auto it = changed.find(i);
    return it != changed.end() ? &it->second : view_.find(i);
  };
  std::set<EntityId> dims;
  for (const auto& [id, _] : changed) {
    for (EntityId h : view_.holders(id)) {
      if (const Entity* e = view_.find(h); e && e->type == "dimension") dims.insert(h);
    }
  }
  for (EntityId id : dims) {
    Entity e = *view_.find(id);
    const auto pts = followedPoints(e, find);
    if (!pts || *pts == std::get<Points>(e.props.at("points"))) continue;
    e.props["points"] = *pts;
    changed.emplace(id, std::move(e));
  }
}

}  // namespace aiocad::doc
