// SPDX-License-Identifier: GPL-3.0-or-later
#include "sheet/auto_dims.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include "document/sheets.h"
#include "document/transact.h"
#include "error.h"

namespace aiocad::sheet {

using doc::Entity;
using doc::EntityId;
using doc::Ref;
using doc::ShapeRef;
using geom2d::Vec2;

namespace {

constexpr size_t kMostRows = 6;    // of dimension lines on one side
constexpr size_t kMostHoles = 100;

double across(Vec2 v, bool upright) { return upright ? v.y : v.x; }
Vec2 along(bool upright, double value, double other) { return upright ? Vec2{other, value} : Vec2{value, other}; }

struct Hole {
  Vec2 centre;
  double radius = 0;
  const ShapeRef* ref = nullptr;
};

// The round edges in sight, each once.
std::vector<Hole> holesOf(const PartView& part, double eps) {
  std::vector<Hole> out;
  for (const PartLine& l : part.lines) {
    if (l.hidden || l.kind != PartLine::Edge || !l.points.empty() || l.source >= part.meanings.size()) continue;
    const auto& m = part.meanings[l.source];
    const auto* whole = std::get_if<geom2d::Circle>(&l.curve);
    if (!whole || !m || m->kind != Target::Circle) continue;
    const bool known = std::any_of(out.begin(), out.end(), [&](const Hole& h) {
      return geom2d::dist(h.centre, m->a) < eps && std::abs(h.radius - m->radius) < eps;
    });
    if (!known) out.push_back({m->a, m->radius, &part.sources[l.source]});
  }
  std::sort(out.begin(), out.end(), [&](const Hole& a, const Hole& b) {
    if (std::abs(a.centre.x - b.centre.x) > eps) return a.centre.x < b.centre.x;
    if (std::abs(a.centre.y - b.centre.y) > eps) return a.centre.y < b.centre.y;
    return a.radius < b.radius;
  });
  if (out.size() > kMostHoles) out.resize(kMostHoles);
  return out;
}

}  // namespace

std::vector<EntityId> autoDimensions(doc::Document& d, EntityId id, const PartView& part) {
  const auto view = d.getPending(id);
  if (!view || view->type != "view" || std::get<std::string>(view->props.at("kind")) != "part") {
    throw Error(ErrorKind::InvalidArgument, "that isn't a view of a part");
  }
  const doc::Vec3 z = doc::axesOf(*view).z;
  if (std::all_of(z.begin(), z.end(), [](double v) { return std::abs(v) > 1e-6; })) {
    throw Error(ErrorKind::InvalidArgument, "lengths look shorter than they are in this view");
  }
  if (part.bounds.empty()) return {};
  const EntityId sheet = std::get<Ref>(view->props.at("owner")).id;
  const auto paper = d.getPending(sheet);
  const double scale = doc::mapOf(*view).scale;
  const double text = paper ? std::get<double>(paper->props.at("text_height")) * scale : 2.5 * scale;
  const double eps = std::max(1e-7, part.bounds.diagonal() * 1e-6);
  const geom2d::Box2 box = part.bounds;

  // What is there already.
  struct Known {
    std::string kind;
    double rotation;
    doc::Shapes shapes;
  };
  std::vector<Known> known;
  for (EntityId m : d.listPending()) {
    const auto e = d.getPending(m);
    if (!e || (e->type != "dimension" && e->type != "centre_mark") || std::get<Ref>(e->props.at("view")).id != id) continue;
    const double r = e->type == "dimension" ? std::get<double>(e->props.at("rotation")) : 0;
    known.push_back({std::get<std::string>(e->props.at("kind")), r, std::get<doc::Shapes>(e->props.at("shapes"))});
  }
  const auto there = [&](const std::string& kind, double rotation, const doc::Shapes& shapes) {
    return std::any_of(known.begin(), known.end(), [&](const Known& k) {
      return k.kind == kind && k.rotation == rotation && k.shapes == shapes;
    });
  };

  struct Item {
    const char* type;
    std::string kind;
    double rotation;
    doc::Points points;
    doc::Shapes shapes;
    std::string says;
  };
  std::vector<Item> items;
  const auto put = [&](const char* type, const std::string& kind, double rotation, doc::Points points, doc::Shapes shapes,
                       const std::string& says) {
    if (there(kind, rotation, shapes)) return;
    items.push_back({type, kind, rotation, std::move(points), std::move(shapes), says});
  };

  const std::vector<Hole> holes = holesOf(part, eps);
  for (const bool upright : {false, true}) {
    const double lo = across(box.min, upright), hi = across(box.max, upright);
    const double edge = across(box.min, !upright);  // where the dimension lines start from
    // The corners at both ends, those nearest to the dimension lines.
    const PartView::Spot *first = nullptr, *last = nullptr;
    for (const PartView::Spot& s : part.spots) {
      if (s.source) continue;
      const double at = across(s.at, upright), off = across(s.at, !upright);
      if (std::abs(at - lo) < eps && (!first || off < across(first->at, !upright) - eps)) first = &s;
      if (std::abs(at - hi) < eps && (!last || off < across(last->at, !upright) - eps)) last = &s;
    }
    const double rotation = upright ? 90 : 0;
    size_t row = 0;
    const auto lineAt = [&] { return edge - text * (4 + 3 * double(row++)); };
    const auto between = [&](Vec2 a, Vec2 b, const ShapeRef& p, const ShapeRef& q) {
      const Vec2 line = along(upright, (across(a, upright) + across(b, upright)) / 2, lineAt());
      put("dimension", "linear", rotation, {{a.x, a.y, 0}, {b.x, b.y, 0}, {line.x, line.y, 0}}, {p, q}, "");
    };
    if (first) {
      std::vector<const Hole*> places;
      for (const Hole& h : holes) {
        const double at = across(h.centre, upright);
        if (at - lo < eps || (at - h.radius - lo < eps && hi - at - h.radius < eps)) continue;  // it is the part's own outline
        if (std::none_of(places.begin(), places.end(), [&](const Hole* p) { return std::abs(across(p->centre, upright) - at) < eps; })) {
          places.push_back(&h);
        }
      }
      std::sort(places.begin(), places.end(), [&](const Hole* a, const Hole* b) { return across(a->centre, upright) < across(b->centre, upright); });
      for (const Hole* h : places) {
        if (row + 1 < kMostRows) between(first->at, h->centre, first->ref, *h->ref);
      }
    }
    if (first && last && hi - lo > eps) {
      between(first->at, last->at, first->ref, last->ref);
      continue;
    }
    // No corners there: a round face from the side, as wide as the part?
    for (const PartLine& l : part.lines) {
      if (l.kind != PartLine::Outline || l.source >= part.meanings.size()) continue;
      const auto& m = part.meanings[l.source];
      if (!m || m->kind != Target::Line || !(m->radius > 0) || std::abs(2 * m->radius - (hi - lo)) > eps) continue;
      if (std::abs(across(m->a, upright) - across(m->b, upright)) > eps) continue;  // the axis runs the other way
      const Vec2 end = across(m->a, !upright) < across(m->b, !upright) ? m->a : m->b;
      const Vec2 a = along(upright, across(end, upright) - m->radius, across(end, !upright));
      const Vec2 b = along(upright, across(end, upright) + m->radius, across(end, !upright));
      const Vec2 line = along(upright, across(end, upright), lineAt());
      put("dimension", "aligned", 0, {{a.x, a.y, 0}, {b.x, b.y, 0}, {line.x, line.y, 0}}, {part.sources[l.source]}, "Ø<>");
      break;
    }
  }

  // Each size of hole once, with how many there are.
  std::vector<double> sizes;
  for (const Hole& h : holes) {
    if (std::any_of(sizes.begin(), sizes.end(), [&](double r) { return std::abs(r - h.radius) < eps; })) continue;
    sizes.push_back(h.radius);
    const auto n = std::count_if(holes.begin(), holes.end(), [&](const Hole& o) { return std::abs(o.radius - h.radius) < eps; });
    const Vec2 u = geom2d::polar(geom2d::kPi / 4);
    const Vec2 a = h.centre - u * h.radius, b = h.centre + u * h.radius, at = b + u * (2.5 * text);
    put("dimension", "diameter", 0, {{a.x, a.y, 0}, {b.x, b.y, 0}, {at.x, at.y, 0}}, {*h.ref},
        n > 1 ? std::to_string(n) + "× <>" : "");
  }
  for (size_t i = 0; i < holes.size(); ++i) {
    // Of circles around one point, the largest.
    const Hole& h = holes[i];
    const bool inner = std::any_of(holes.begin(), holes.end(), [&](const Hole& o) {
      return o.radius > h.radius + eps && geom2d::dist(o.centre, h.centre) < eps;
    });
    if (!inner) put("centre_mark", "mark", 0, {{h.centre.x, h.centre.y, 0}, {h.centre.x + h.radius, h.centre.y, 0}}, {*h.ref}, "");
  }
  if (items.empty()) return {};
  return doc::inTransaction(d, "Automatic dimensions", [&] {
    std::vector<EntityId> out;
    for (Item& i : items) {
      const EntityId e = d.create(i.type);
      d.set(e, "owner", Ref{sheet});
      d.set(e, "layer", view->props.at("layer"));
      d.set(e, "view", Ref{id});
      d.set(e, "kind", i.kind);
      if (std::string(i.type) == "dimension") {
        d.set(e, "rotation", i.rotation);
        d.set(e, "text", i.says);
      }
      d.set(e, "points", std::move(i.points));
      d.set(e, "shapes", std::move(i.shapes));
      out.push_back(e);
    }
    return out;
  });
}

}  // namespace aiocad::sheet
