// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/attachments.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "document/constraints.h"
#include "document/geometry.h"

namespace aiocad::doc::edit {

namespace {

using geom2d::Vec2;

constexpr double kSame = 1e-7;  // mm

const Anchors* anchorsOf(const Entity& e) {
  const auto it = e.props.find("anchors");
  return it == e.props.end() ? nullptr : &std::get<Anchors>(it->second);
}
const std::string& kindOf(const Entity& e) { return std::get<std::string>(e.props.at("kind")); }
bool drives(const Entity& e) { return e.type == "dimension" && isRule(e); }
bool near(Vec2 a, Vec2 b) { return geom2d::norm(a - b) <= kSame; }

// The value a driving dimension sets.
const char* driven(const Entity& dim) { return kindOf(dim) == "angular" ? "angle" : "length"; }

void stopDriving(Document& d, EntityId dim) {
  d.set(dim, "driving", false);
  for (const char* k : {"length", "angle"}) d.setExpression(dim, k, "");
  d.countLostRule();
}

// Is `b` on the same line or circle as `a`, and do they overlap?
bool sameCarrier(const geom2d::Curve& a, const geom2d::Curve& b) {
  if (const auto* l = std::get_if<geom2d::Line>(&a)) {
    const auto* k = std::get_if<geom2d::Line>(&b);
    if (!k) return false;
    const Vec2 u = geom2d::unit(l->b - l->a);
    const auto off = [&](Vec2 p) { return std::fabs(geom2d::cross(u, p - l->a)); };
    if (off(k->a) > kSame || off(k->b) > kSame) return false;
    const double len = geom2d::norm(l->b - l->a), s = geom2d::dot(k->a - l->a, u), t = geom2d::dot(k->b - l->a, u);
    return std::min(len, std::max(s, t)) - std::max(0.0, std::min(s, t)) > kSame;
  }
  const auto *p = std::get_if<geom2d::Arc>(&a), *q = std::get_if<geom2d::Arc>(&b);
  if (!p || !q || !near(p->c, q->c) || std::fabs(p->r - q->r) > kSame) return false;
  const auto inside = [](const geom2d::Arc& arc, double angle) {
    return geom2d::sweep(arc.start, angle) <= geom2d::sweep(arc.start, arc.end);
  };
  const auto mid = [](const geom2d::Arc& arc) { return arc.start + geom2d::sweep(arc.start, arc.end) / 2; };
  return inside(*p, mid(*q)) || inside(*q, mid(*p));
}

std::vector<Part> endsOf(const Entity& e) {
  if (e.type != "polyline") return {{PartKind::Start}, {PartKind::End}};
  std::vector<Part> out;
  for (size_t i = 0; i < std::get<Points>(e.props.at("vertices")).size(); ++i) out.push_back({PartKind::Vertex, i});
  return out;
}

std::optional<Anchor> survivor(const Entity& old, const Part& part, const std::vector<Entity>& pieces) {
  if (pieces.empty()) return std::nullopt;
  const Entity& main = pieces[0];
  const auto same = [&] { return Anchor{main.id, partName(part)}; };
  switch (part.kind) {
    case PartKind::Whole:
    case PartKind::Origin:
    case PartKind::XAxis:
    case PartKind::YAxis: return same();
    case PartKind::Centre:
    case PartKind::Mid: return anchorPoint(main, part) ? std::optional(same()) : std::nullopt;
    case PartKind::Segment: {
      const auto was = anchorCurve(old, part);
      if (!was) return std::nullopt;
      for (const Entity& e : pieces) {
        if (e.type != "polyline") continue;
        for (size_t i = 0; i < std::get<Points>(e.props.at("vertices")).size(); ++i) {
          const Part p{PartKind::Segment, i};
          const auto is = anchorCurve(e, p);
          if (is && sameCarrier(*was, *is)) return Anchor{e.id, partName(p)};
        }
      }
      return std::nullopt;
    }
    case PartKind::Start:
    case PartKind::End:
    case PartKind::Vertex: break;
  }
  const auto was = anchorPoint(old, part);
  if (!was) return std::nullopt;
  if (const auto p = anchorPoint(main, part); p && near(*p, *was)) return same();
  for (const Entity& e : pieces) {
    for (const Part& p : endsOf(e)) {
      if (const auto at = anchorPoint(e, p); at && near(*at, *was)) return Anchor{e.id, partName(p)};
    }
  }
  // The end moved along (a line cut back or lengthened).
  if (old.type == "polyline") {
    const auto count = [](const Entity& e) { return std::get<Points>(e.props.at("vertices")).size(); };
    if (main.type != "polyline" || count(old) != count(main) || old.props.at("closed") != main.props.at("closed")) {
      return std::nullopt;
    }
  }
  return anchorPoint(main, part) ? std::optional(same()) : std::nullopt;
}

}  // namespace

bool constrained(const Document& d, EntityId id) {
  const RuleView view = d.pendingView();
  for (EntityId h : view.holders(id)) {
    if (isRule(*view.find(h))) return true;
  }
  return false;
}

void addRule(Document& d, const char* kind, Anchors anchors) {
  const RuleView view = d.pendingView();
  Anchors turned(anchors.rbegin(), anchors.rend());
  for (EntityId h : view.holders(anchors.at(0).id)) {
    const Entity& e = *view.find(h);
    if (e.type == "constraint" && kindOf(e) == kind && (*anchorsOf(e) == anchors || *anchorsOf(e) == turned)) return;
  }
  const EntityId id = d.create("constraint");
  d.set(id, "kind", std::string(kind));
  d.set(id, "anchors", std::move(anchors));
}

Attached attachmentsOf(const Document& d, const std::set<EntityId>& originals) {
  Attached out;
  const RuleView view = d.pendingView();
  for (EntityId id : originals) {
    for (EntityId h : view.holders(id)) {
      const Entity& e = *view.find(h);
      if (e.type == "constraint" || originals.count(h)) out.emplace(h, e);
    }
  }
  return out;
}

void dropImplied(Document& d, const std::vector<EntityId>& olds,
                 const std::function<std::optional<Anchor>(const Anchor&)>& now) {
  std::set<EntityId> implied;
  {
    const RuleView view = d.pendingView();
    for (EntityId id : olds) {
      for (EntityId h : view.holders(id)) {
        const Entity& e = *view.find(h);
        if (e.type != "constraint") continue;
        const Anchors& as = *anchorsOf(e);
        std::set<std::pair<EntityId, std::string>> to;
        const bool all = std::all_of(as.begin(), as.end(), [&](const Anchor& a) {
          const auto n = now(a);
          if (n) to.emplace(n->id, n->part);
          return n.has_value();
        });
        if (all && as.size() > 1 && to.size() == 1) implied.insert(h);
      }
    }
  }
  for (EntityId h : implied) d.remove(h);
}

void copyAttachments(Document& d, const Attached& attached, const std::map<EntityId, EntityId>& copies,
                     const geom2d::Affine& m) {
  const double s = m.scaleFactor();
  const bool level = std::fabs(m.c) <= 1e-9 * s, quarter = std::fabs(m.a) <= 1e-9 * s;
  for (const auto& [id, e] : attached) {
    Anchors to = *anchorsOf(e);
    const bool inside = std::all_of(to.begin(), to.end(), [&](Anchor& a) {
      const auto it = copies.find(a.id);
      if (it == copies.end()) return false;
      a.id = it->second;
      return true;
    });
    if (!inside) continue;
    if (e.type == "constraint") {
      std::string kind = kindOf(e);
      if (kind == "horizontal" || kind == "vertical") {
        if (!level && !quarter) continue;
        if (quarter) kind = kind == "horizontal" ? "vertical" : "horizontal";
      }
      const EntityId copy = d.create("constraint");
      d.set(copy, "kind", kind);
      d.set(copy, "anchors", std::move(to));
      continue;
    }
    const EntityId copy = copies.at(id);
    d.set(copy, "anchors", std::move(to));
    if (!drives(e) || (kindOf(e) == "linear" && !level && !quarter)) continue;
    d.set(copy, "driving", true);
    const std::string prop = driven(e);
    const double scale = prop == "length" ? s : 1;
    if (const auto x = e.exprs.find(prop); x != e.exprs.end() && scale == 1) {
      d.setExpression(copy, prop, x->second);
    } else {
      d.set(copy, prop, std::get<double>(e.props.at(prop)) * scale);
    }
  }
}

void scaleDrivers(Document& d, const std::set<EntityId>& ids, double s) {
  std::map<EntityId, double> lengths;
  std::vector<EntityId> computed;
  {
    const RuleView view = d.pendingView();
    for (EntityId id : ids) {
      for (EntityId h : view.holders(id)) {
        const Entity& e = *view.find(h);
        if (!drives(e) || kindOf(e) == "angular" || lengths.count(h)) continue;
        const Anchors& as = *anchorsOf(e);
        if (!std::all_of(as.begin(), as.end(), [&](const Anchor& a) { return ids.count(a.id) > 0; })) continue;
        lengths[h] = std::get<double>(e.props.at("length")) * s;
        if (e.exprs.count("length")) computed.push_back(h);
      }
    }
    if (!computed.empty()) {
      const Entity& e = *view.find(computed[0]);
      d.refuse(RuleError(ErrorKind::Conflict,
                         "Can't scale this: " + ruleTitle(e) + " is computed from '" + e.exprs.at("length") + "'",
                         computed));
    }
  }
  for (const auto& [id, length] : lengths) d.set(id, "length", length);
}

void extendBoundaries(Document& d, EntityId a, EntityId b, EntityId joint) {
  std::set<EntityId> both;
  {
    const RuleView view = d.pendingView();
    const std::set<EntityId> hb = view.holders(b);
    for (EntityId h : view.holders(a)) {
      if (hb.count(h) && view.find(h)->type == "hatch") both.insert(h);
    }
  }
  for (EntityId h : both) {
    Anchors as = *anchorsOf(*d.getPending(h));
    as.push_back({joint, ""});
    d.set(h, "anchors", as);
  }
}

void reattach(Document& d, const Entity& old, const Survivor& now, const std::vector<EntityId>& pieces) {
  std::set<EntityId> holders = d.pendingView().holders(old.id);
  // Rules that hold or not once all of them are attached to the new geometry.
  std::vector<EntityId> check;
  for (EntityId id : holders) {
    const Entity e = *d.getPending(id);
    Anchors as;
    if (e.type == "hatch") {  // whatever is left of a boundary object still bounds it
      for (const Anchor& a : *anchorsOf(e)) {
        if (a.id != old.id) {
          as.push_back(a);
          continue;
        }
        for (EntityId piece : pieces) {
          if (std::find(as.begin(), as.end(), Anchor{piece, ""}) == as.end()) as.push_back({piece, ""});
        }
      }
      if (as != *anchorsOf(e)) d.set(id, "anchors", as);
      continue;
    }
    bool lost = false;
    for (const Anchor& a : *anchorsOf(e)) {
      const auto to = a.id == old.id ? now(*parsePart(a.part)) : std::optional(a);
      if (to) as.push_back(*to);
      else lost = true;
    }
    Entity moved = e;
    moved.props["anchors"] = as;
    try {
      if (!lost) checkAnchors(moved, d.pendingView().find);
    } catch (const Error&) {
      lost = true;
    }
    if (e.type == "constraint" && !lost && kindOf(e) == "fixed") {
      // What was fixed must still be exactly there.
      const Entity to = *d.getPending(as[0].id);
      const Part was = *parsePart(anchorsOf(e)->at(0).part), is = *parsePart(as[0].part);
      const auto p = anchorPoint(old, was), q = anchorPoint(to, is);
      lost = p ? !q || !near(*p, *q) : to.id != old.id || to.props != old.props;
    }
    if (lost && e.type == "constraint") {
      d.remove(id);
      d.countLostRule();
      continue;
    }
    if (lost) {
      if (drives(e)) stopDriving(d, id);
      d.set(id, "anchors", Anchors{});
      continue;
    }
    if (as != *anchorsOf(e)) d.set(id, "anchors", as);
    if (isRule(e)) check.push_back(id);
  }
  std::vector<EntityId> broken;
  {
    const RuleView view = d.pendingView();
    std::copy_if(check.begin(), check.end(), std::back_inserter(broken), [&](EntityId id) { return !ruleHolds(view, id); });
  }
  for (EntityId id : broken) {
    if (d.getPending(id)->type == "dimension") {
      stopDriving(d, id);
    } else {
      d.remove(id);
      d.countLostRule();
    }
  }
}

void reattach(Document& d, const Entity& old, const std::vector<EntityId>& pieces) {
  std::vector<Entity> now;
  for (EntityId id : pieces) now.push_back(*d.getPending(id));
  // A direction is every piece's.
  std::vector<std::pair<std::string, Anchors>> shared;
  if (now.size() > 1) {
    const RuleView view = d.pendingView();
    for (EntityId h : view.holders(old.id)) {
      const Entity& e = *view.find(h);
      if (e.type != "constraint") continue;
      const std::string& kind = kindOf(e);
      if (kind != "horizontal" && kind != "vertical" && kind != "parallel" && kind != "perpendicular" &&
          kind != "concentric") {
        continue;
      }
      const Anchors& as = *anchorsOf(e);
      const auto on = std::find_if(as.begin(), as.end(), [&](const Anchor& a) { return a.id == old.id && a.part.empty(); });
      if (on == as.end()) continue;
      for (size_t i = 1; i < now.size(); ++i) {
        Anchors other = as;
        other[size_t(on - as.begin())].id = now[i].id;
        shared.emplace_back(kind, std::move(other));
      }
    }
  }
  reattach(d, old, [&](const Part& p) { return survivor(old, p, now); }, pieces);
  for (auto& [kind, as] : shared) addRule(d, kind.c_str(), std::move(as));
}

}  // namespace aiocad::doc::edit
