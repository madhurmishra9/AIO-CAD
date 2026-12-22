// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/index.h"

#include <algorithm>
#include <cmath>

namespace aiocad::draw2d {

using geom2d::Box2;
using geom2d::Vec2;

namespace {
constexpr uint32_t kLeafSize = 8;
}

void Index::build(std::vector<std::pair<EntityId, Box2>> boxes) {
  items_ = std::move(boxes);
  items_.erase(std::remove_if(items_.begin(), items_.end(), [](const auto& it) { return it.second.empty(); }),
               items_.end());
  nodes_.clear();
  if (items_.empty()) return;
  nodes_.reserve(2 * items_.size() / kLeafSize + 2);
  buildNode(0, static_cast<uint32_t>(items_.size()));
}

uint32_t Index::buildNode(uint32_t first, uint32_t count) {
  const auto self = static_cast<uint32_t>(nodes_.size());
  nodes_.emplace_back();
  Box2 box, centres;
  for (uint32_t i = first; i < first + count; ++i) {
    box.add(items_[i].second);
    centres.add(items_[i].second.centre());
  }
  nodes_[self].box = box;
  if (count <= kLeafSize) {
    nodes_[self].first = first;
    nodes_[self].count = count;
    return self;
  }
  // Median split along the wider spread of centres.
  const bool alongX = centres.max.x - centres.min.x >= centres.max.y - centres.min.y;
  const uint32_t half = count / 2;
  auto begin = items_.begin() + first;
  std::nth_element(begin, begin + half, begin + count, [alongX](const auto& a, const auto& b) {
    return alongX ? a.second.centre().x < b.second.centre().x : a.second.centre().y < b.second.centre().y;
  });
  const uint32_t left = buildNode(first, half);
  const uint32_t right = buildNode(first + half, count - half);
  nodes_[self].left = left;
  nodes_[self].right = right;
  return self;
}

void Index::query(const Box2& b, const std::function<void(EntityId, const Box2&)>& f) const {
  if (nodes_.empty() || b.empty()) return;
  uint32_t stack[64];
  int top = 0;
  stack[top++] = 0;
  while (top > 0) {
    const Node& n = nodes_[stack[--top]];
    if (!n.box.overlaps(b)) continue;
    if (n.count > 0) {
      for (uint32_t i = n.first; i < n.first + n.count; ++i) {
        if (items_[i].second.overlaps(b)) f(items_[i].first, items_[i].second);
      }
    } else if (top + 2 <= 64) {
      stack[top++] = n.left;
      stack[top++] = n.right;
    }
  }
}

double segmentDistance(Vec2 p, Vec2 a, Vec2 b) {
  const Vec2 d = b - a;
  const double l2 = d.x * d.x + d.y * d.y;
  double t = l2 > 0 ? ((p.x - a.x) * d.x + (p.y - a.y) * d.y) / l2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  return geom2d::dist(p, a + d * t);
}

bool segmentTouches(Vec2 a, Vec2 b, const Box2& box) {
  if (box.empty()) return false;
  double t0 = 0, t1 = 1;
  const double dx = b.x - a.x, dy = b.y - a.y;
  const double p[4] = {-dx, dx, -dy, dy};
  const double q[4] = {a.x - box.min.x, box.max.x - a.x, a.y - box.min.y, box.max.y - a.y};
  for (int i = 0; i < 4; ++i) {
    if (p[i] == 0) {
      if (q[i] < 0) return false;
      continue;
    }
    const double r = q[i] / p[i];
    if (p[i] < 0) {
      t0 = std::max(t0, r);
    } else {
      t1 = std::min(t1, r);
    }
    if (t0 > t1) return false;
  }
  return true;
}

double distanceTo(const Item& item, Vec2 p, bool area, const PartFilter& filter) {
  double best = HUGE_VAL;
  for (const Part& part : item.parts) {
    if (filter && !filter(part)) continue;
    if (area && item.bounds.contains(p)) return 0;
    for (const Stroke& s : part.strokes) {
      if (s.size() == 1) best = std::min(best, geom2d::dist(p, s[0]));
      for (size_t i = 0; i + 1 < s.size(); ++i) best = std::min(best, segmentDistance(p, s[i], s[i + 1]));
    }
    // Fills are hit anywhere inside, and near their edges.
    for (const Polygon& f : part.fills) {
      if (contains(f, p)) return 0;
      for (const Stroke& r : f) {
        for (size_t i = 0, n = r.size(); i < n; ++i) best = std::min(best, segmentDistance(p, r[i], r[(i + 1) % n]));
      }
    }
  }
  return best;
}

bool inside(const Item& item, const Box2& b, const PartFilter& filter) {
  bool any = false;
  for (const Part& part : item.parts) {
    if (filter && !filter(part)) continue;
    for (const Stroke& s : part.strokes) {
      for (Vec2 q : s) {
        if (!b.contains(q)) return false;
        any = true;
      }
    }
    for (const Polygon& f : part.fills) {
      for (Vec2 q : f[0]) {
        if (!b.contains(q)) return false;
        any = true;
      }
    }
  }
  return any;
}

bool crosses(const Item& item, const Box2& b, const PartFilter& filter) {
  if (!item.bounds.overlaps(b)) return false;
  for (const Part& part : item.parts) {
    if (filter && !filter(part)) continue;
    for (const Stroke& s : part.strokes) {
      if (s.size() == 1 && b.contains(s[0])) return true;
      for (size_t i = 0; i + 1 < s.size(); ++i) {
        if (segmentTouches(s[i], s[i + 1], b)) return true;
      }
    }
    for (const Polygon& f : part.fills) {
      if (contains(f, b.min)) return true;  // the box is inside the fill
      for (const Stroke& r : f) {
        for (size_t i = 0, n = r.size(); i < n; ++i) {
          if (segmentTouches(r[i], r[(i + 1) % n], b)) return true;
        }
      }
    }
  }
  return false;
}

}  // namespace aiocad::draw2d
