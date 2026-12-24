// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/stairs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "document/geometry.h"

namespace aiocad::plan {

namespace {

// Turned steps are on the engine's grid only to a µm, which would leave slits between them.
std::vector<Region> united(const std::vector<Ring>& rings) {
  std::vector<Ring> grown;
  for (const Region& r : offset(rings, 0.02)) {
    grown.push_back(r.outer);
    grown.insert(grown.end(), r.holes.begin(), r.holes.end());
  }
  return offset(grown, -0.02);
}

}  // namespace

int risesFor(double height) { return int(std::clamp(std::ceil(height / 175 - 1e-9), 2.0, double(kMaxSteps))); }

StairGeometry stairOf(const Stair& s) {
  StairGeometry g;
  g.id = s.id;
  g.layer = s.layer;
  g.height = s.height;
  g.going = s.going;
  const int n = std::clamp(s.steps > 0 ? s.steps : risesFor(s.height), 2, kMaxSteps);
  g.rises = n;
  g.rise = s.height / n;
  const double w = s.width, half = w / 2, r = g.rise, go = s.going, side = s.right ? -1 : 1;
  const Vec2 u = geom2d::polar(s.rotation * doc::kDegToRad), v = geom2d::perp(u) * side;
  const auto at = [&](double x, double y) { return s.position + u * x + v * y; };
  // A tread as wide as from `b` to `c` at its front, going `go` along `d` (all in the stair's own x and y).
  const auto tread = [&](Vec2 b, Vec2 c, Vec2 d, double deep, double top, bool landing) {
    const auto world = [&](Vec2 p) { return at(p.x, p.y); };
    Step step;
    step.ring = {world(b), world(b + d * deep), world(c + d * deep), world(c)};
    if (area(step.ring) < 0) step.ring = {step.ring[3], step.ring[2], step.ring[1], step.ring[0]};
    step.ahead = u * d.x + v * d.y;
    step.top = top;
    step.landing = landing;
    g.steps.push_back(std::move(step));
  };
  if (s.kind == Stair::Kind::Straight) {
    for (int i = 1; i < n; ++i) tread({(i - 1) * go, -half}, {(i - 1) * go, half}, {1, 0}, go, i * r, false);
    g.path = {at(0, 0), at((n - 1) * go, 0)};
  } else {
    const int a = std::clamp(s.first > 0 ? s.first : n / 2, 1, n - 1);  // the landing is the a-th step
    const double x = (a - 1) * go;
    for (int i = 1; i < a; ++i) tread({(i - 1) * go, -half}, {(i - 1) * go, half}, {1, 0}, go, i * r, false);
    if (s.kind == Stair::Kind::L) {
      tread({x, -half}, {x, half}, {1, 0}, w, a * r, true);
      for (int j = 1; a + j < n; ++j) tread({x + w, half + (j - 1) * go}, {x, half + (j - 1) * go}, {0, 1}, go, (a + j) * r, false);
      g.path = {at(0, 0), at(x + half, 0), at(x + half, half + (n - a - 1) * go)};
    } else {
      const double lo = half + s.gap, mid = lo + half;
      tread({x, -half}, {x, lo + w}, {1, 0}, w, a * r, true);
      for (int j = 1; a + j < n; ++j) tread({x - (j - 1) * go, lo + w}, {x - (j - 1) * go, lo}, {-1, 0}, go, (a + j) * r, false);
      g.path = {at(0, 0), at(x + half, 0), at(x + half, mid), at(x - (n - a - 1) * go, mid)};
    }
  }
  std::vector<Ring> all;
  for (const Step& st : g.steps) all.push_back(st.ring);
  g.outline = united(all);
  char buf[96] = "";
  if (g.rise > 190.0001) {
    std::snprintf(buf, sizeof buf, "steep: each step is %.0f mm high (190 at most is comfortable)", g.rise);
  } else if (go < 250) {
    std::snprintf(buf, sizeof buf, "narrow: each step is %.0f mm deep (250 or more is comfortable)", go);
  }
  g.warning = buf;
  return g;
}

std::vector<Ring> wellOf(const StairGeometry& g, double ceiling) {
  std::vector<Ring> out;
  if (g.height < ceiling) return out;
  for (const Step& s : g.steps) {
    if (s.top > ceiling - kHeadroom) out.push_back(s.ring);
  }
  std::vector<Region> all = united(out);
  out.clear();
  for (Region& r : all) out.push_back(std::move(r.outer));
  return out;
}

}  // namespace aiocad::plan
