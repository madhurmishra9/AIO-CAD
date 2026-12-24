// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/building.h"

#include <algorithm>

namespace aiocad::plan {

namespace {

EntityId ownerOf(const doc::Entity& e) {
  const auto it = e.props.find("owner");
  const doc::Ref* r = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  return r ? r->id : 0;
}

bool same(const std::vector<Ring>& a, const std::vector<Ring>& b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Ring& x, const Ring& y) {
           return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](Vec2 p, Vec2 q) { return p.x == q.x && p.y == q.y; });
         });
}

}  // namespace

std::vector<FloorPtr> Floors::build(const std::vector<doc::Entity>& entities) {
  std::vector<const doc::Entity*> levels;
  for (const auto& e : entities) {
    if (e.type == "document" || e.type == "level") levels.push_back(&e);
  }
  const std::vector<doc::Storey> storeys = doc::storeysOf(levels);
  std::vector<Kept> now;
  std::vector<FloorPtr> out;
  std::vector<Ring> below;  // the outer boundary of the floor below
  for (size_t i = 0; i < storeys.size(); ++i) {
    const EntityId id = storeys[i].id;
    Kept k;
    k.storey = storeys[i];
    k.below = below;
    // What it is made from: its own objects, the floor below's stairs, and the heights around it.
    for (const auto& e : entities) {
      if (!isPlanInput(e.type)) continue;
      const EntityId owner = ownerOf(e);
      if (e.type == "document" || e.type == "level" || owner == id || (i && e.type == "stair" && owner == storeys[i - 1].id)) k.from.push_back(e);
    }
    const auto was = std::find_if(kept_.begin(), kept_.end(), [&](const Kept& w) {
      return w.floor->in.floor == id && w.storey.floor == k.storey.floor && w.from == k.from && same(w.below, below);
    });
    if (was != kept_.end()) {
      k.floor = was->floor;
    } else {
      auto f = std::make_shared<Floor>();
      f->storey = storeys[i];
      f->hasBelow = i > 0;
      f->in = inputFrom(k.from, id);
      f->plan = plan::build(f->in);
      for (const Stair& s : f->in.stairs) f->stairs.push_back(stairOf(s));
      for (const Stair& s : f->in.stairsBelow) {
        f->stairsBelow.push_back(stairOf(s));
        for (Ring& r : wellOf(f->stairsBelow.back(), f->in.belowCeiling)) f->wells.push_back(std::move(r));
      }
      for (const Slab& s : f->in.slabs) {
        if (!s.opening) continue;
        Ring r = s.outline;
        if (area(r) < 0) std::reverse(r.begin(), r.end());
        f->wells.push_back(std::move(r));
      }
      for (const Roof& r : f->in.roofs) f->roofs.push_back(roofOf(r, f->plan, f->in.ceiling));
      std::vector<Ring> under = below;
      for (const Region& r : f->plan.mass) {
        if (r.level == 0) under.push_back(r.outer);
      }
      f->slab = difference(under, f->wells);
      k.floor = std::move(f);
    }
    below.clear();
    for (const Region& r : k.floor->plan.mass) {
      if (r.level == 0) below.push_back(r.outer);
    }
    out.push_back(k.floor);
    now.push_back(std::move(k));
  }
  kept_ = std::move(now);
  return out;
}

FloorPtr floorAt(const std::vector<FloorPtr>& floors, EntityId id) {
  FloorPtr ground;
  for (const FloorPtr& f : floors) {
    if (f->in.floor == id) return f;
    if (f->in.floor == 0) ground = f;
  }
  return ground;
}

}  // namespace aiocad::plan
