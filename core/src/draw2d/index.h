// SPDX-License-Identifier: GPL-3.0-or-later
// Spatial index and hit tests for drawn items: picking, window and crossing selection, and the
// candidates for object snaps. A bounding-volume hierarchy over item bounds, rebuilt in one go
// (about 10 ms for 50 000 items); callers rebuild lazily after a batch of changes.
#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "draw2d/drawing.h"

namespace aiocad::draw2d {

class Index {
 public:
  void build(std::vector<std::pair<EntityId, geom2d::Box2>> boxes);
  void clear() { build({}); }
  size_t size() const { return items_.size(); }
  // Calls f(id, box) for every item whose bounds overlap `b`.
  void query(const geom2d::Box2& b, const std::function<void(EntityId, const geom2d::Box2&)>& f) const;

 private:
  struct Node {
    geom2d::Box2 box;
    uint32_t first = 0, count = 0;  // leaf: items_[first, first + count)
    uint32_t left = 0, right = 0;   // inner: children
  };
  uint32_t buildNode(uint32_t first, uint32_t count);
  std::vector<Node> nodes_;
  std::vector<std::pair<EntityId, geom2d::Box2>> items_;
};

// Which parts count: parts on hidden layers can't be hit.
using PartFilter = std::function<bool(const Part&)>;

// Distance from p to the nearest stroke of the item (0 inside a text's bounds when `area`).
double distanceTo(const Item& item, geom2d::Vec2 p, bool area, const PartFilter& filter);
// Window selection: every stroke point inside `b` (and at least one).
bool inside(const Item& item, const geom2d::Box2& b, const PartFilter& filter);
// Crossing selection: inside, or any stroke segment touching `b`.
bool crosses(const Item& item, const geom2d::Box2& b, const PartFilter& filter);

// Segment against box (Liang–Barsky).
bool segmentTouches(geom2d::Vec2 a, geom2d::Vec2 b, const geom2d::Box2& box);
double segmentDistance(geom2d::Vec2 p, geom2d::Vec2 a, geom2d::Vec2 b);

}  // namespace aiocad::draw2d
