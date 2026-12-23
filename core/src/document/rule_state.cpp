// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/rule_state.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <unordered_map>

#include "document/anchors.h"
#include "document/constraints.h"
#include "document/geometry.h"
#include "document/hatching.h"
#include "document/snapshot.h"

namespace aiocad::doc {

namespace {

using geom2d::Vec2;

const Anchors& anchorsOf(const Entity& e) { return std::get<Anchors>(e.props.at("anchors")); }

// Where a glyph for this anchor goes: the point, or the middle of the curve.
std::optional<Vec2> placeOf(const Entity& e, const Part& part) {
  if (const auto p = anchorPoint(e, part)) return p;
  if (const auto c = anchorCurve(e, part)) return geom2d::midpoint(*c);
  if (e.type == "polyline") {
    const auto& v = std::get<Points>(e.props.at("vertices"));
    if (!v.empty()) return Vec2{v[0].x, v[0].y};
  }
  return std::nullopt;
}

// A driving dimension's lock goes where its dimension line or arc starts, clear of its text.
Vec2 lockOf(const Entity& e) {
  const Points& p = std::get<Points>(e.props.at("points"));
  const auto at = [&](size_t i) { return Vec2{p[i].x, p[i].y}; };
  const std::string& kind = std::get<std::string>(e.props.at("kind"));
  if (kind == "angular") return at(0) + geom2d::unit(at(1) - at(0)) * geom2d::dist(at(3), at(0));
  if (kind == "radial" || kind == "diameter") return at(1);
  const Vec2 u = kind == "linear" ? geom2d::polar(std::get<double>(e.props.at("rotation")) * kDegToRad)
                                  : geom2d::unit(at(1) - at(0));
  return at(0) + geom2d::perp(u) * geom2d::dot(at(2) - at(0), geom2d::perp(u));
}

std::vector<RuleState::Glyph> glyphsOf(const Entity& rule, const FindEntity& find) {
  const std::string kind = rule.type == "projection" ? "projected" : std::get<std::string>(rule.props.at("kind"));
  const Anchors& as = anchorsOf(rule);
  std::vector<Vec2> at;
  const auto part = [&](size_t i) { return *parsePart(as[i].part); };
  if (kind == "tangent") {
    // Where they touch, for lines and round curves.
    const auto a = anchorCurve(*find(as[0].id), part(0)), b = anchorCurve(*find(as[1].id), part(1));
    const auto round = [](const std::optional<geom2d::Curve>& c) -> std::optional<geom2d::Circle> {
      if (!c) return std::nullopt;
      if (const auto* k = std::get_if<geom2d::Circle>(&*c)) return *k;
      if (const auto* k = std::get_if<geom2d::Arc>(&*c)) return geom2d::Circle{k->c, k->r};
      return std::nullopt;
    };
    const auto ca = round(a), cb = round(b);
    const auto* la = a ? std::get_if<geom2d::Line>(&*a) : nullptr;
    const auto* lb = b ? std::get_if<geom2d::Line>(&*b) : nullptr;
    if (const auto* l = la ? la : lb; l && (ca || cb)) {
      const Vec2 c = (ca ? *ca : *cb).c, u = geom2d::unit(l->b - l->a);
      at.push_back(l->a + u * geom2d::dot(c - l->a, u));
    } else if (ca && cb && geom2d::norm(cb->c - ca->c) > 0) {
      const bool inside = geom2d::norm(cb->c - ca->c) < std::max(ca->r, cb->r);
      const Vec2 u = geom2d::unit(cb->c - ca->c) * (inside && cb->r > ca->r ? -1.0 : 1.0);
      at.push_back(ca->c + u * ca->r);
    }
  } else if (kind == "coincident" || kind == "point_on_curve" || kind == "midpoint") {
    if (const auto p = placeOf(*find(as[0].id), part(0))) at.push_back(*p);
  } else if (kind == "concentric") {
    for (size_t i = 0; i < as.size() && at.empty(); ++i) {
      const Entity& e = *find(as[i].id);
      if (const auto p = anchorPoint(e, {PartKind::Centre})) at.push_back(*p);
      else if (const auto c = anchorCurve(e, part(i)); c && std::holds_alternative<geom2d::Arc>(*c)) at.push_back(std::get<geom2d::Arc>(*c).c);
    }
  }
  if (at.empty()) {  // on everything it joins
    const size_t n = kind == "symmetric" ? 2 : as.size();
    for (size_t i = 0; i < n; ++i) {
      if (const auto p = placeOf(*find(as[i].id), part(i))) at.push_back(*p);
    }
  }
  std::vector<RuleState::Glyph> out;
  for (const Vec2& p : at) out.push_back({rule.id, kind, p});
  return out;
}

RuleState analyseGroup(const std::vector<EntityId>& rules, const std::set<EntityId>& geometry, const RuleView& view,
                       const std::function<bool()>& cancelled) {
  RuleState out;
  out.groups = 1;
  for (EntityId id : rules) {
    const Entity& e = *view.find(id);
    if (e.type == "dimension") {
      out.glyphs.push_back({id, "driving", lockOf(e)});
      continue;
    }
    for (auto& g : glyphsOf(e, view.find)) out.glyphs.push_back(std::move(g));
  }
  size_t values = 0;
  for (EntityId id : geometry) {
    const Entity& e = *view.find(id);
    values += e.type == "polyline" ? 2 * std::get<Points>(e.props.at("vertices")).size() : 4;
  }
  if (values > kMaxGroupValues) {
    out.skipped = 1;
    return out;
  }
  RuleSketch sk(rules, view);
  sk.complete();
  const solver::Sketch& s = sk.sketch();
  std::set<EntityId> broken;
  for (size_t i = 0; i < s.rules.size(); ++i) {
    if (!solver::holds(s, s.rules[i]) && sk.owners()[i] != kNoEntity) broken.insert(sk.owners()[i]);
  }
  if (!broken.empty() || !solver::holds(s)) {
    out.broken.assign(broken.begin(), broken.end());
    for (EntityId r : broken) {
      for (const auto& a : anchorsOf(*view.find(r))) out.conflict.insert(a.id);
    }
    if (broken.empty()) out.conflict = geometry;
    return out;
  }
  const solver::Analysis a = solver::analyse(s, cancelled);
  if (cancelled && cancelled()) throw Error(ErrorKind::Cancelled, "cancelled");
  out.dof = a.dof;
  for (const auto& [id, p] : sk.placed()) {
    if (view.find(id)->type == "sketch") continue;
    bool free = false;
    const auto point = [&](int i) { free = free || (i >= 0 && (a.freeX[size_t(i)] || a.freeY[size_t(i)])); };
    const auto curve = [&](int i) { free = free || (i >= 0 && a.freeRadius[size_t(i)]); };
    for (int i : {p.a, p.b, p.centre, p.focus}) point(i);
    curve(p.curve);
    for (const auto& [_, i] : p.vertices) point(i);
    for (const auto& [_, g] : p.segments) curve(g.curve);
    // Only a spline's ends take part, so the rest of it can always change.
    if (view.find(id)->type == "spline") free = true;
    (free ? out.free : out.full).insert(id);
  }
  std::map<EntityId, std::set<EntityId>> redundant;
  for (const auto& r : a.redundant) {
    const EntityId owner = sk.owners()[size_t(r.rule)];
    if (owner == kNoEntity) continue;
    auto& by = redundant[owner];
    for (int i : r.impliedBy) {
      if (const EntityId o = sk.owners()[size_t(i)]; o != kNoEntity && o != owner) by.insert(o);
    }
  }
  for (const auto& [id, by] : redundant) out.redundant.push_back({id, {by.begin(), by.end()}});
  return out;
}

}  // namespace

RuleState RuleStates::analyse(const Document& d, const std::function<bool()>& cancelled,
                              std::optional<EntityId> space) {
  std::lock_guard lock(mutex_);
  if (const uint64_t revision = d.revision(); !d.anythingAttached() && d.revision() == revision) {
    groups_.clear();
    RuleState none;
    none.revision = revision;
    return none;
  }
  const Snapshot now(d);
  const RuleView& view = now.view();
  RuleState out;
  out.revision = now.revision();
  std::vector<EntityId> rules;
  for (const Entity& e : now.entities()) {
    if (!e.props.count("anchors")) continue;
    if (e.type == "hatch") {
      if (space && spaceOf(e) != *space) continue;
      const Points& v = std::get<Points>(e.props.at("vertices"));
      if (hatchState(e, view.find) == HatchState::Open) out.glyphs.push_back({e.id, "open", {v[0].x, v[0].y}});
    } else if (isRule(e)) {
      // What a rule joins is in one place.
      if (space && spaceOf(*view.find(anchorsOf(e).at(0).id)) != *space) continue;
      rules.push_back(e.id);
    }
  }
  std::map<EntityId, Group> kept;
  std::set<EntityId> seen;
  for (EntityId seed : rules) {
    if (seen.count(seed)) continue;
    if (cancelled && cancelled()) throw Error(ErrorKind::Cancelled, "cancelled");
    const std::vector<EntityId> group = connectedRules(view, seed);
    seen.insert(group.begin(), group.end());
    std::set<EntityId> geometry, layers;
    for (EntityId r : group) {
      for (const auto& a : anchorsOf(*view.find(r))) geometry.insert(a.id);
    }
    Group g;
    for (EntityId r : group) g.parts.push_back(*view.find(r));
    for (EntityId id : geometry) {
      g.parts.push_back(*view.find(id));
      if (g.parts.back().type != "sketch") layers.insert(std::get<Ref>(g.parts.back().props.at("layer")).id);
    }
    for (EntityId id : layers) {
      if (const Entity* e = view.find(id)) g.parts.push_back(*e);
    }
    const auto old = groups_.find(group[0]);
    if (old != groups_.end() && old->second.parts == g.parts) {
      g.state = std::move(old->second.state);
      old->second.parts.clear();
    } else {
      g.state = analyseGroup(group, geometry, view, cancelled);
    }
    out.dof += g.state.dof;
    out.groups += g.state.groups;
    out.skipped += g.state.skipped;
    out.free.insert(g.state.free.begin(), g.state.free.end());
    out.full.insert(g.state.full.begin(), g.state.full.end());
    out.conflict.insert(g.state.conflict.begin(), g.state.conflict.end());
    out.broken.insert(out.broken.end(), g.state.broken.begin(), g.state.broken.end());
    out.redundant.insert(out.redundant.end(), g.state.redundant.begin(), g.state.redundant.end());
    out.glyphs.insert(out.glyphs.end(), g.state.glyphs.begin(), g.state.glyphs.end());
    kept[group[0]] = std::move(g);
  }
  groups_ = std::move(kept);
  return out;
}

std::string toJson(const RuleState& s) {
  using nlohmann::json;
  json glyphs = json::array(), redundant = json::array();
  for (const auto& g : s.glyphs) glyphs.push_back({g.rule, g.kind, g.at.x, g.at.y});
  for (const auto& r : s.redundant) redundant.push_back({r.rule, r.impliedBy});
  return json{{"revision", s.revision}, {"dof", s.dof},           {"groups", s.groups},       {"skipped", s.skipped},
              {"free", s.free},         {"full", s.full},         {"conflict", s.conflict},   {"broken", s.broken},
              {"redundant", redundant}, {"glyphs", glyphs}}
      .dump();
}

}  // namespace aiocad::doc
