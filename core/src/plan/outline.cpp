// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/outline.h"

#include <algorithm>
#include <map>
#include <set>

#include "document/geometry.h"
#include "document/schema.h"
#include "draw2d/drawing.h"
#include "plan/drawing.h"
#include "plan/plan.h"

namespace aiocad::plan {
namespace {

using draw2d::Stroke;
using geom2d::Box2;

Stroke rectangle(const Box2& b) { return {b.min, {b.max.x, b.min.y}, b.max, {b.min.x, b.max.y}, b.min}; }

EntityId refOf(const doc::Entity& e, const char* prop) {
  const auto it = e.props.find(prop);
  return it == e.props.end() ? doc::kNoEntity : std::get<doc::Ref>(it->second).id;
}

struct Shape {
  Box2 box;
  std::vector<Stroke> strokes;
};

Box2 boxOf(const doc::Entity& e, const Box2& drawn) {
  if (doc::isCurveType(e.type) && e.type != "polyline" && e.type != "spline") return geom2d::bounds(doc::toCurve(e));
  if (e.type != "polyline") return drawn;
  Box2 b;
  for (const auto& s : geom2d::segments(doc::toPolyline(e))) b.add(geom2d::bounds(s.curve));
  return b.empty() ? drawn : b;
}

std::map<EntityId, Shape> shapesOf(const std::vector<doc::Entity>& all, const std::set<EntityId>& chosen, double tolerance) {
  draw2d::Scene scene;
  for (const auto& e : all) scene.put(e);
  std::map<EntityId, Shape> out;
  const auto add = [&](EntityId id, const draw2d::Item& item, bool lines) {
    Shape& s = out[id];
    s.box = item.bounds;
    if (!lines) return;
    for (const auto& part : item.parts) s.strokes.insert(s.strokes.end(), part.strokes.begin(), part.strokes.end());
  };
  std::set<EntityId> floors;  // where chosen plan objects are
  draw2d::DrawOptions opt;
  opt.tolerance = tolerance;
  for (const auto& e : all) {
    const doc::TypeSpec* t = doc::findType(e.type);
    if (!t || !chosen.count(e.id)) continue;
    if (t->plan) {
      floors.insert(refOf(e, "owner"));
    } else if (t->drawable2d) {
      const bool filled = e.type == "hatch" || e.type == "text" || e.type == "field" || e.type == "image";
      add(e.id, draw2d::draw(scene, e, opt), !filled);
      out[e.id].box = boxOf(e, out[e.id].box);
      if (e.type == "hatch") out[e.id].strokes = draw2d::hatchLoops(e, tolerance);
    }
  }
  for (EntityId floor : floors) {
    const Input in = inputFrom(all, floor);
    DrawOptions plan;
    plan.tolerance = tolerance;
    for (const auto& x : draw(scene, in, build(in), plan)) {
      if (chosen.count(x.id)) add(x.id, x.item, true);
    }
  }
  for (auto& [_, s] : out) {
    if (s.strokes.empty() && !s.box.empty()) s.strokes.push_back(rectangle(s.box));
  }
  return out;
}

}  // namespace

Outline outlineOf(const doc::Document& d, const std::vector<doc::EntityId>& ids, size_t maxPoints) {
  std::vector<doc::Entity> all = d.snapshot();
  std::set<EntityId> chosen(ids.begin(), ids.end());
  std::set<EntityId> blocks;
  for (const auto& e : all) {
    if (e.type == "block") blocks.insert(e.id);
  }
  const auto drawn = [](const doc::Entity& e) {
    const doc::TypeSpec* t = doc::findType(e.type);
    return t && (t->drawable2d || t->plan);
  };
  if (ids.empty()) {
    for (const auto& e : all) {
      if (drawn(e) && !blocks.count(refOf(e, "owner"))) chosen.insert(e.id);
    }
  }
  // Only what they are drawn with: a wall's neighbours would lengthen or shorten it.
  std::erase_if(all, [&](const doc::Entity& e) {
    if (e.type == "opening" && chosen.count(refOf(e, "wall"))) return false;
    return drawn(e) && !chosen.count(e.id) && !blocks.count(refOf(e, "owner"));
  });
  for (const auto& e : all) {
    if (e.type == "opening") chosen.insert(e.id);
  }
  Outline out;
  const auto boxed = [&](const std::map<EntityId, Shape>& shapes) {
    out.box = {};
    for (const auto& [_, s] : shapes) out.box.add(s.box);
  };
  auto shapes = shapesOf(all, chosen, 1);
  boxed(shapes);
  if (out.box.empty()) return out;
  // Fine enough for a screen it fills.
  const double fine = std::max(out.box.diagonal() / 4000, 1e-6);
  if (fine < 1 && chosen.size() <= maxPoints / 2) {
    shapes = shapesOf(all, chosen, fine);
    boxed(shapes);
  }
  size_t points = 0;
  for (const auto& [_, s] : shapes) {
    for (const auto& x : s.strokes) points += x.size() + 1;
  }
  if (points > maxPoints && shapes.size() * 6 > maxPoints) {
    out.strokes.push_back(rectangle(out.box));
    return out;
  }
  for (auto& [_, s] : shapes) {
    if (points > maxPoints) {
      if (!s.box.empty()) out.strokes.push_back(rectangle(s.box));
    } else {
      for (auto& x : s.strokes) out.strokes.push_back(std::move(x));
    }
  }
  return out;
}

}  // namespace aiocad::plan
