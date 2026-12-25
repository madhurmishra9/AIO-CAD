// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/walk.h"

#include <algorithm>
#include <cmath>

#include "document/geometry.h"

namespace aiocad::plan {

namespace {

using geom2d::dot;

Vec2 closestOnSegment(Vec2 p, Vec2 a, Vec2 b) {
  const Vec2 r = b - a;
  const double l2 = dot(r, r);
  if (l2 <= 0) return a;
  return a + r * std::clamp(dot(p - a, r) / l2, 0.0, 1.0);
}

bool insideSolid(const Obstacles& o, Vec2 p) {
  for (const Region& r : o.solids) {
    if (!contains(r.outer, p)) continue;
    bool inHole = false;
    for (const Ring& h : r.holes) inHole = inHole || contains(h, p);
    if (!inHole) return true;
  }
  return false;
}

// Pushes p out of every edge closer than `radius` (a few passes for corners).
Vec2 resolve(const Obstacles& o, Vec2 p, double radius) {
  for (int pass = 0; pass < 4; ++pass) {
    bool moved = false;
    for (const auto& [a, b] : o.edges) {
      const Vec2 c = closestOnSegment(p, a, b);
      const Vec2 d = p - c;
      const double dist = std::sqrt(dot(d, d));
      if (dist >= radius) continue;
      if (dist > 1e-9) {
        p = c + d * (radius / dist);
      } else {  // exactly on the edge: out along the edge's right-hand normal (rings face out)
        const Vec2 e = b - a;
        const double l = std::sqrt(dot(e, e));
        if (l > 0) p = c + Vec2{e.y, -e.x} * (radius / l);
      }
      moved = true;
    }
    if (!moved) break;
  }
  return p;
}

}  // namespace

Obstacles obstaclesOf(const Input& in, const Plan& plan) {
  Obstacles o;
  std::vector<Ring> doorways;
  for (size_t k = 0; k < in.openings.size() && k < plan.openings.size(); ++k) {
    const Opening& op = in.openings[k];
    const OpeningGeometry& og = plan.openings[k];
    if (og.fits && op.isDoor() && op.sill <= 300) doorways.push_back(og.cut);
  }
  // Each region of the wall mass (islands are regions of their own) less its holes and doorways.
  for (const Region& r : plan.mass) {
    std::vector<Ring> cuts = doorways;
    // Anticlockwise like the doorways: overlapping clockwise and anticlockwise clips would cancel.
    for (const Ring& h : r.holes) cuts.push_back(Ring(h.rbegin(), h.rend()));
    for (Region& piece : difference({r.outer}, cuts)) o.solids.push_back(std::move(piece));
  }
  for (size_t k = 0; k < plan.columns.size(); ++k) {
    Region c;
    c.outer = plan.columns[k];
    if (area(c.outer) < 0) std::reverse(c.outer.begin(), c.outer.end());
    o.solids.push_back(std::move(c));
  }
  for (const Region& r : o.solids) {
    auto ring = [&](const Ring& g) {
      for (size_t i = 0; i < g.size(); ++i) o.edges.emplace_back(g[i], g[(i + 1) % g.size()]);
    };
    ring(r.outer);
    for (const Ring& h : r.holes) ring(h);
  }
  return o;
}

Vec2 walkStep(const Obstacles& o, Vec2 from, Vec2 move, double radius) {
  if (o.empty() || insideSolid(o, from)) return from + move;
  // Sub-steps of at most half the radius, so a step can't jump through a wall.
  const double len = std::sqrt(dot(move, move));
  const int steps = std::max(1, int(std::ceil(len / (radius / 2))));
  Vec2 p = from;
  for (int i = 0; i < steps; ++i) {
    const Vec2 next = resolve(o, p + move * (1.0 / steps), radius);
    if (insideSolid(o, next)) break;  // pushed through a thin corner: stay put
    p = next;
  }
  return p;
}

Vec2 walkStart(const Plan& plan) {
  const Space* best = nullptr;
  for (const Space& s : plan.spaces) {
    if (s.enclosed && (!best || s.carpetArea > best->carpetArea)) best = &s;
  }
  if (best && best->ring.size() >= 3) {
    // The middle of the widest horizontal chord through the ring's middle height.
    double lo = HUGE_VAL, hi = -HUGE_VAL;
    for (Vec2 p : best->ring) lo = std::min(lo, p.y), hi = std::max(hi, p.y);
    const double y = (lo + hi) / 2 + 0.5e-3;
    std::vector<double> xs;
    const Ring& r = best->ring;
    for (size_t i = 0; i < r.size(); ++i) {
      const Vec2 a = r[i], b = r[(i + 1) % r.size()];
      if ((a.y > y) != (b.y > y)) xs.push_back(a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y));
    }
    std::sort(xs.begin(), xs.end());
    double width = -1, x = 0;
    for (size_t i = 0; i + 1 < xs.size(); i += 2) {
      if (xs[i + 1] - xs[i] > width) width = xs[i + 1] - xs[i], x = (xs[i] + xs[i + 1]) / 2;
    }
    if (width > 0) return {x, y};
  }
  geom2d::Box2 box;
  for (const Region& r : plan.mass) {
    for (Vec2 p : r.outer) box.add(p);
  }
  if (!box.empty()) return {(box.min.x + box.max.x) / 2, box.min.y - 3000};
  return {0, 0};
}

namespace {

bool within(const std::vector<Region>& all, Vec2 p) {
  return std::any_of(all.begin(), all.end(), [&](const Region& r) {
    return contains(r.outer, p) && std::none_of(r.holes.begin(), r.holes.end(), [&](const Ring& h) { return contains(h, p); });
  });
}
bool within(const std::vector<Ring>& all, Vec2 p) {
  return std::any_of(all.begin(), all.end(), [&](const Ring& r) { return contains(r, p); });
}

// Where the feet are at p, coming from `feet`; NaN if one can't go there.
double groundAt(const Walkway& way, Vec2 p, double feet) {
  double best = NAN;
  const auto offer = [&](double z) {
    if (z <= feet + kStepUp && !(z <= best)) best = z;
  };
  for (const WalkFloor& w : way) {
    if (w.ground ? !within(w.of->wells, p) : within(w.of->slab, p)) offer(w.floor);
    for (const Slab& s : w.of->in.slabs) {
      if (!s.opening && contains(s.outline, p) && !within(w.of->wells, p)) offer(w.floor + s.top);
    }
    for (const StairGeometry& g : w.of->stairs) {
      for (const Step& s : g.steps) {
        if (!contains(s.ring, p)) continue;
        const double top = w.floor + s.top;
        // Smoothly up a step, as if on a ramp.
        const double along = s.landing ? 1 : std::clamp(dot(p - s.ring.front(), s.ahead) / std::max(g.going, 1.0), 0.0, 1.0);
        offer(top - g.rise * (1 - along));
        if (top > feet + kStepUp && top - 2 * g.rise < feet + kEyeHeight) return NAN;  // no room under it
      }
    }
  }
  return feet - best > kDropDown ? NAN : best;
}

}  // namespace

Walkway walkwayOf(const std::vector<FloorPtr>& floors) {
  Walkway out;
  for (const FloorPtr& f : floors) out.push_back({f->storey.floor, f->in.ceiling, f->in.floor == 0, obstaclesOf(f->in, f->plan), f});
  return out;
}

Walker walkStep(const Walkway& way, Walker from, Vec2 move) {
  const double len = std::sqrt(dot(move, move));
  if (!(len > 0)) return from;
  const int steps = std::clamp(int(std::ceil(len / (kWalkRadius / 2))), 1, 10000);
  const Vec2 one = move * (1.0 / steps);
  for (int i = 0; i < steps; ++i) {
    bool moved = false;
    // Straight on, or else along what holds one back.
    for (double turn : {0.0, 20.0, -20.0, 45.0, -45.0, 70.0, -70.0}) {
      const double a = turn * doc::kDegToRad;
      Vec2 p = from.at + geom2d::Affine::rotate(a).applyVector(one) * std::cos(a);
      for (const WalkFloor& w : way) {
        if (from.feet + kEyeHeight < w.floor || from.feet + kStepUp > w.floor + w.ceiling) continue;
        p = walkStep(w.obstacles, from.at, p - from.at);
      }
      const double z = groundAt(way, p, from.feet);
      if (std::isnan(z)) continue;
      moved = !(p == from.at);
      from = {p, z};
      break;
    }
    if (!moved) break;
  }
  return from;
}

}  // namespace aiocad::plan
