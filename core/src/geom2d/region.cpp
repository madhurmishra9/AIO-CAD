// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom2d/region.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <unordered_map>
#include <utility>

#include "error.h"

namespace aiocad::geom2d {

namespace {

struct Seg {
  Vec2 a, b;
};

// Uniform grid over the segments' box: each cell lists the segments passing through it.
class Grid {
 public:
  Grid(const Box2& box, size_t count, double pad) : lo_(box.min), pad_(pad) {
    const double w = std::max(box.max.x - box.min.x, pad), h = std::max(box.max.y - box.min.y, pad);
    cs_ = std::max(std::sqrt(w * h / double(std::max<size_t>(count, 1))) * 2, pad);
    cols_ = std::max(1, int(std::ceil(w / cs_)) + 1);
    rows_ = std::max(1, int(std::ceil(h / cs_)) + 1);
    cells_.resize(size_t(cols_) * size_t(rows_));
  }
  void insert(const Seg& s, int id) {
    const int x0 = col(std::min(s.a.x, s.b.x) - pad_), x1 = col(std::max(s.a.x, s.b.x) + pad_);
    const int y0 = row(std::min(s.a.y, s.b.y) - pad_), y1 = row(std::max(s.a.y, s.b.y) + pad_);
    if (size_t(x1 - x0 + 1) * size_t(y1 - y0 + 1) <= 16) {
      for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) add(x, y, id);
      }
      return;
    }
    // A long segment: walk its cells (with their neighbours, so nothing at a corner is missed).
    int cx = col(s.a.x), cy = row(s.a.y);
    const int ex = col(s.b.x), ey = row(s.b.y);
    const Vec2 d = s.b - s.a;
    const int sx = d.x > 0 ? 1 : -1, sy = d.y > 0 ? 1 : -1;
    double tx = d.x != 0 ? ((cx + (sx > 0)) * cs_ + lo_.x - s.a.x) / d.x : HUGE_VAL;
    double ty = d.y != 0 ? ((cy + (sy > 0)) * cs_ + lo_.y - s.a.y) / d.y : HUGE_VAL;
    const double dx = d.x != 0 ? cs_ / std::fabs(d.x) : HUGE_VAL, dy = d.y != 0 ? cs_ / std::fabs(d.y) : HUGE_VAL;
    auto around = [&](int x, int y) {
      for (int j = std::max(0, y - 1); j <= std::min(rows_ - 1, y + 1); ++j) {
        for (int i = std::max(0, x - 1); i <= std::min(cols_ - 1, x + 1); ++i) add(i, j, id);
      }
    };
    around(cx, cy);
    for (int guard = 0; (cx != ex || cy != ey) && guard < cols_ + rows_ + 4; ++guard) {
      if (tx < ty) {
        cx = std::clamp(cx + sx, 0, cols_ - 1);
        tx += dx;
      } else {
        cy = std::clamp(cy + sy, 0, rows_ - 1);
        ty += dy;
      }
      around(cx, cy);
    }
  }
  const std::vector<std::vector<int>>& cells() const { return cells_; }

 private:
  int col(double x) const { return std::clamp(int(std::floor((x - lo_.x) / cs_)), 0, cols_ - 1); }
  int row(double y) const { return std::clamp(int(std::floor((y - lo_.y) / cs_)), 0, rows_ - 1); }
  void add(int x, int y, int id) {
    auto& c = cells_[size_t(y) * size_t(cols_) + size_t(x)];
    if (c.empty() || c.back() != id) c.push_back(id);
  }
  Vec2 lo_;
  double pad_, cs_ = 1;
  int cols_ = 1, rows_ = 1;
  std::vector<std::vector<int>> cells_;
};

// Points within `gap` of each other become one node.
class Nodes {
 public:
  explicit Nodes(double gap) : gap_(gap) {}
  int at(Vec2 p) {
    const int64_t kx = int64_t(std::floor(p.x / gap_)), ky = int64_t(std::floor(p.y / gap_));
    for (int64_t j = ky - 1; j <= ky + 1; ++j) {
      for (int64_t i = kx - 1; i <= kx + 1; ++i) {
        auto it = cells_.find(key(i, j));
        if (it == cells_.end()) continue;
        for (int n : it->second) {
          if (dist(points[size_t(n)], p) <= gap_) return n;
        }
      }
    }
    points.push_back(p);
    const int n = int(points.size()) - 1;
    cells_[key(kx, ky)].push_back(n);
    return n;
  }
  std::vector<Vec2> points;

 private:
  static uint64_t key(int64_t i, int64_t j) { return uint64_t(i) * 0x9E3779B97F4A7C15ull ^ uint64_t(j); }
  double gap_;
  std::unordered_map<uint64_t, std::vector<int>> cells_;
};

int findRoot(std::vector<int>& parent, int i) {
  while (parent[size_t(i)] != i) {
    parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
    i = parent[size_t(i)];
  }
  return i;
}

// Drops vertices on a straight run (lines split where others cross them).
std::vector<Vec2> withoutStraightRuns(const std::vector<Vec2>& loop, double gap) {
  // Drops vertices on straight runs. Every dropped vertex stays within `gap` of the edge that
  // replaces it, measured against the vertices kept (not its original neighbours, which may be
  // dropped too: two short steps dropped together could move the boundary far more than `gap`).
  const size_t n = loop.size();
  if (n < 4) return loop;
  // Start at the lowest-leftmost vertex: a corner of the convex hull, always kept.
  size_t s = 0;
  for (size_t i = 1; i < n; ++i) {
    if (loop[i].x < loop[s].x || (loop[i].x == loop[s].x && loop[i].y < loop[s].y)) s = i;
  }
  auto near = [&](Vec2 p, Vec2 a, Vec2 c) {
    const Vec2 r = c - a;
    const double len2 = dot(r, r);
    if (len2 <= 0) return false;
    const double t = dot(p - a, r) / len2;
    return t > 0 && t < 1 && dist(a + r * t, p) <= gap;
  };
  std::vector<Vec2> out{loop[s]};
  std::vector<Vec2> dropped;
  for (size_t k = 1; k < n; ++k) {
    const Vec2 b = loop[(s + k) % n], c = loop[(s + k + 1) % n], a = out.back();
    bool drop = dot(b - a, c - b) > 0 && near(b, a, c);
    for (size_t i = 0; drop && i < dropped.size(); ++i) drop = near(dropped[i], a, c);
    if (drop) {
      dropped.push_back(b);
    } else {
      out.push_back(b);
      dropped.clear();
    }
  }
  return out.size() >= 3 ? out : loop;
}

}  // namespace

double signedArea(const std::vector<Vec2>& loop) {
  double a = 0;
  for (size_t i = 0, n = loop.size(); i < n; ++i) a += cross(loop[i], loop[(i + 1) % n]);
  return a / 2;
}

bool insideLoop(const std::vector<Vec2>& loop, Vec2 p) {
  bool in = false;
  for (size_t i = 0, n = loop.size(), j = n - 1; i < n; j = i++) {
    const Vec2 a = loop[i], b = loop[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
  }
  return in;
}

std::optional<std::vector<std::vector<Vec2>>> regionAt(const std::vector<Curve>& curves, Vec2 pick, double tolerance,
                                                      const RegionLimits& limits) {
  // 1. The curves as segments.
  std::vector<Seg> segs;
  Box2 box;
  for (const auto& c : curves) {
    Box2 cb;
    const auto pts = tessellate(c, std::max(tolerance, 1e-9), limits.maxSegments + 1);
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
      if (pts[i] == pts[i + 1]) continue;
      segs.push_back({pts[i], pts[i + 1]});
      box.add(pts[i]);
      box.add(pts[i + 1]);
    }
    if (segs.size() > limits.maxSegments) {
      throw Error(ErrorKind::InvalidArgument, "too much geometry to search for a boundary: select the boundary objects");
    }
  }
  if (segs.empty() || !box.contains(pick)) return std::nullopt;
  const double gap = std::max(box.diagonal() * 1e-6, 1e-9);

  // 2. Split every segment where another crosses or touches it.
  std::vector<std::vector<double>> cuts(segs.size(), std::vector<double>{0.0, 1.0});
  {
    Grid grid(box, segs.size(), gap);
    for (size_t i = 0; i < segs.size(); ++i) grid.insert(segs[i], int(i));
    auto touch = [&](size_t i, Vec2 p) {  // p on segment i, inside it
      const Vec2 r = segs[i].b - segs[i].a;
      const double t = dot(p - segs[i].a, r) / dot(r, r);
      if (t > 0 && t < 1 && dist(segs[i].a + r * t, p) <= gap) cuts[i].push_back(t);
    };
    for (const auto& cell : grid.cells()) {
      for (size_t x = 0; x < cell.size(); ++x) {
        for (size_t y = x + 1; y < cell.size(); ++y) {
          const size_t i = size_t(cell[x]), j = size_t(cell[y]);
          const Seg &p = segs[i], &q = segs[j];
          const Vec2 r = p.b - p.a, s = q.b - q.a;
          const double den = cross(r, s);
          if (std::fabs(den) > 1e-12 * norm(r) * norm(s)) {
            const double t = cross(q.a - p.a, s) / den, u = cross(q.a - p.a, r) / den;
            if (t > 0 && t < 1 && u > 0 && u < 1) {
              cuts[i].push_back(t);
              cuts[j].push_back(u);
            }
          }
          touch(i, q.a);
          touch(i, q.b);
          touch(j, p.a);
          touch(j, p.b);
        }
      }
    }
  }

  // 3. The graph: nodes, and edges without repeats or dangling ends.
  Nodes nodes(gap);
  std::vector<std::pair<int, int>> edges;
  for (size_t i = 0; i < segs.size(); ++i) {
    auto& c = cuts[i];
    std::sort(c.begin(), c.end());
    int prev = nodes.at(segs[i].a);
    for (size_t k = 1; k < c.size(); ++k) {
      const int n = k + 1 == c.size() ? nodes.at(segs[i].b) : nodes.at(segs[i].a + (segs[i].b - segs[i].a) * c[k]);
      if (n != prev) edges.emplace_back(std::min(prev, n), std::max(prev, n));
      prev = n;
    }
  }
  std::sort(edges.begin(), edges.end());
  edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
  const auto& pts = nodes.points;
  std::vector<std::vector<int>> adj(pts.size());
  for (const auto& [u, v] : edges) {
    adj[size_t(u)].push_back(v);
    adj[size_t(v)].push_back(u);
  }
  {
    std::vector<int> queue;
    for (size_t n = 0; n < adj.size(); ++n) {
      if (adj[n].size() == 1) queue.push_back(int(n));
    }
    while (!queue.empty()) {
      const int n = queue.back();
      queue.pop_back();
      if (adj[size_t(n)].size() != 1) continue;
      const int m = adj[size_t(n)][0];
      adj[size_t(n)].clear();
      auto& am = adj[size_t(m)];
      am.erase(std::find(am.begin(), am.end(), n));
      if (am.size() == 1) queue.push_back(m);
    }
  }
  // Neighbours counter-clockwise; components.
  std::vector<int> parent(pts.size());
  std::iota(parent.begin(), parent.end(), 0);
  std::vector<size_t> first(pts.size() + 1, 0);
  for (size_t n = 0; n < pts.size(); ++n) {
    auto& a = adj[n];
    std::sort(a.begin(), a.end(), [&](int p, int q) {
      const Vec2 dp = pts[size_t(p)] - pts[n], dq = pts[size_t(q)] - pts[n];
      return std::atan2(dp.y, dp.x) < std::atan2(dq.y, dq.x);
    });
    for (int m : a) parent[size_t(findRoot(parent, int(n)))] = findRoot(parent, m);
    first[n + 1] = first[n] + a.size();
  }

  // 4. Faces: each half-edge once, the face on its left (bounded faces counter-clockwise).
  struct Face {
    std::vector<Vec2> loop;
    double area;
    int component;
  };
  std::vector<Face> faces;
  std::vector<char> used(first.back(), 0);
  for (size_t u = 0; u < pts.size(); ++u) {
    for (size_t k = 0; k < adj[u].size(); ++k) {
      if (used[first[u] + k]) continue;
      Face f;
      size_t a = u, ak = k;
      while (!used[first[a] + ak]) {
        used[first[a] + ak] = 1;
        f.loop.push_back(pts[a]);
        const size_t b = size_t(adj[a][ak]);
        const auto& nb = adj[b];
        const size_t back = size_t(std::find(nb.begin(), nb.end(), int(a)) - nb.begin());
        ak = (back + nb.size() - 1) % nb.size();  // the next edge clockwise from the way back
        a = b;
      }
      f.area = signedArea(f.loop);
      f.component = findRoot(parent, int(u));
      faces.push_back(std::move(f));
    }
  }

  // 5. The smallest bounded face around the pick, and the shapes directly inside it.
  const Face* outer = nullptr;
  for (const auto& f : faces) {
    if (f.area > 0 && (!outer || f.area < outer->area) && insideLoop(f.loop, pick)) outer = &f;
  }
  if (!outer) return std::nullopt;
  std::map<int, const Face*> hull;  // each other component's outside (clockwise) loop
  for (const auto& f : faces) {
    if (f.component == outer->component || f.area >= 0) continue;
    auto& h = hull[f.component];
    if (!h || f.area < h->area) h = &f;
  }
  std::vector<const Face*> islands;
  for (const auto& [c, h] : hull) {
    if (insideLoop(outer->loop, h->loop.front()) && !insideLoop(h->loop, pick)) islands.push_back(h);
  }
  std::vector<std::vector<Vec2>> out{withoutStraightRuns(outer->loop, gap)};
  for (const Face* h : islands) {
    bool nested = false;
    for (const Face* o : islands) nested = nested || (o != h && insideLoop(o->loop, h->loop.front()));
    if (!nested) out.push_back(withoutStraightRuns(h->loop, gap));
  }
  return out;
}

}  // namespace aiocad::geom2d
