// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/roof.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include "document/geometry.h"

namespace aiocad::plan {

namespace {

using geom2d::cross;
using geom2d::dist;
using geom2d::dot;
using geom2d::perp;

// An edge of the outline: the line n · p = c + v t at time t.
struct Edge {
  Vec2 d, n;
  double c = 0, v = 1;
  int face = 0;
};

std::optional<Vec2> meet(const Edge& e, const Edge& f, double t) {
  const double det = cross(e.n, f.n);
  if (std::fabs(det) < 1e-9) return std::nullopt;
  const double a = e.c + e.v * t, b = f.c + f.v * t;
  return Vec2{(a * f.n.y - b * e.n.y) / det, (e.n.x * b - f.n.x * a) / det};
}

struct Front {  // a corner of the moving outline, between edges l and r
  const Edge *l, *r;
  Vec2 p;
  double t;
  Vec2 at(double when) const {
    if (auto q = meet(*l, *r, when)) return *q;
    return p + l->n * (l->v * (when - t));
  }
};

struct Side {  // what is left of an edge at an event
  const Edge* e;
  Vec2 a, b;
  double along() const { return dot(b - a, e->d); }
};

using Segments = std::vector<std::pair<Vec2, Vec2>>;

// Traces the closed boundary of a face from its edge of the outline; empty if it doesn't close.
Ring traced(Vec2 a, Vec2 b, const Segments& segments) {
  std::vector<Vec2> nodes;
  const auto node = [&](Vec2 p) {
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (dist(nodes[i], p) < 5e-3) return i;
    }
    nodes.push_back(p);
    return nodes.size() - 1;
  };
  std::vector<std::pair<size_t, size_t>> links;
  const auto link = [&](Vec2 p, Vec2 q) {
    const size_t i = node(p), k = node(q);
    if (i == k) return;
    // The same line twice encloses nothing.
    const auto was = std::find_if(links.begin(), links.end(), [&](const auto& l) {
      return (l.first == i && l.second == k) || (l.first == k && l.second == i);
    });
    was == links.end() ? void(links.emplace_back(i, k)) : void(links.erase(was));
  };
  link(a, b);
  for (const auto& [p, q] : segments) link(p, q);
  if (links.empty() || links[0] != std::pair{node(a), node(b)}) return {};
  std::vector<bool> used(links.size());
  used[0] = true;
  const size_t first = links[0].first;
  size_t from = first, at = links[0].second;
  Ring out{nodes[first]};
  while (at != first) {
    out.push_back(nodes[at]);
    const Vec2 in = geom2d::unit(nodes[at] - nodes[from]);
    size_t best = links.size();
    double turn = HUGE_VAL;
    for (size_t i = 0; i < links.size(); ++i) {
      if (used[i] || (links[i].first != at && links[i].second != at)) continue;
      const size_t to = links[i].first == at ? links[i].second : links[i].first;
      const Vec2 d = geom2d::unit(nodes[to] - nodes[at]);
      const double k = std::atan2(cross(in, d), dot(in, d));  // the rightmost way keeps all of the face
      if (k < turn) turn = k, best = i;
    }
    if (best == links.size()) return {};
    used[best] = true;
    from = at;
    at = links[best].first == at ? links[best].second : links[best].first;
  }
  return out;
}

class Skeleton {
 public:
  Skeleton(std::vector<Edge> edges, const Ring& corners) : edges_(std::move(edges)), faces_(edges_.size()) {
    std::vector<Front> loop;
    for (size_t i = 0; i < edges_.size(); ++i) {
      loop.push_back({&edges_[(i + edges_.size() - 1) % edges_.size()], &edges_[i], corners[i], 0});
    }
    loops_.push_back(std::move(loop));
  }

  bool run() {
    size_t events = 0;
    while (!loops_.empty()) {
      if (++events > 20 * edges_.size() + 50) return false;
      std::vector<Front> loop = std::move(loops_.back());
      loops_.pop_back();
      if (!step(loop)) return false;
    }
    return true;
  }
  const std::vector<Segments>& faces() const { return faces_; }

 private:
  bool step(const std::vector<Front>& loop) {
    const size_t m = loop.size();
    double now = 0;
    for (const Front& v : loop) now = std::max(now, v.t);
    std::vector<Vec2> p0, p1;  // where the corners are now, and one unit of time later: they move straight
    for (const Front& v : loop) p0.push_back(v.at(now)), p1.push_back(v.at(now + kLook));
    double best = HUGE_VAL;
    size_t corner = m, onto = m;
    // An edge shrinks to nothing.
    for (size_t k = 0; k < m; ++k) {
      const size_t j = (k + 1) % m;
      const Vec2 d = loop[k].r->d;
      const double f = dot(p0[j] - p0[k], d), g = (dot(p1[j] - p1[k], d) - f) / kLook;
      if (g >= -1e-12) continue;
      const double t = std::max(now, now - f / g);
      if (t < best - 1e-6) best = t, corner = k;
    }
    // A corner that points inwards runs into another edge.
    for (size_t k = 0; k < m; ++k) {
      const Front& v = loop[k];
      if (cross(v.l->d, v.r->d) > -1e-9) continue;
      for (size_t j = 0; j < m; ++j) {
        const Edge& e = *loop[j].r;
        if (&e == v.l || &e == v.r) continue;
        const double f = dot(p0[k], e.n) - e.c - e.v * now;
        const double g = (dot(p1[k], e.n) - e.c - e.v * (now + kLook) - f) / kLook;
        if (f < -1e-3 || g >= -1e-12) continue;
        const double t = std::max(now, now - f / g);
        if (t >= best - 1e-6) continue;
        const Vec2 p = v.at(t), a = loop[j].at(t), b = loop[(j + 1) % m].at(t);
        if (dot(p - a, e.d) >= -1e-3 && dot(b - p, e.d) >= -1e-3) best = t, corner = k, onto = j;
      }
    }
    if (best == HUGE_VAL || !std::isfinite(best)) return false;  // it would rise for ever
    std::vector<Vec2> at;
    for (const Front& v : loop) {
      at.push_back(v.at(best));
      record(*v.l, v.p, at.back());
      record(*v.r, v.p, at.back());
    }
    std::vector<Side> sides;
    for (size_t k = 0; k < m; ++k) sides.push_back({loop[k].r, at[k], at[(k + 1) % m]});
    if (onto == m) {
      next(std::move(sides), best);
      return true;
    }
    std::vector<Side> one, two{{sides[onto].e, at[corner], sides[onto].b}};
    for (size_t i = corner; i != onto; i = (i + 1) % m) one.push_back(sides[i]);
    one.push_back({sides[onto].e, sides[onto].a, at[corner]});
    for (size_t i = (onto + 1) % m; i != corner; i = (i + 1) % m) two.push_back(sides[i]);
    next(std::move(one), best);
    next(std::move(two), best);
    return true;
  }

  void record(const Edge& e, Vec2 a, Vec2 b) {
    if (dist(a, b) > 1e-6) faces_[size_t(e.face)].emplace_back(a, b);
  }

  void next(std::vector<Side> sides, double t) {
    std::erase_if(sides, [](const Side& s) { return s.along() < 1e-2 && dist(s.a, s.b) < 1e-2; });
    if (sides.size() < 2) return;
    double twice = 0, around = 0;
    for (const Side& s : sides) {
      twice += cross(s.a - sides[0].a, s.b - sides[0].a);
      around += dist(s.a, s.b);
    }
    if (sides.size() == 2 || std::fabs(twice) < 1e-2 * std::max(1.0, around)) return ridge(sides);
    std::vector<Front> loop;
    for (size_t i = 0; i < sides.size(); ++i) {
      loop.push_back({sides[(i + sides.size() - 1) % sides.size()].e, sides[i].e, sides[i].a, t});
    }
    loops_.push_back(std::move(loop));
  }

  // What is left has closed up into lines: each side gets the points of the others on it, so that
  // both sides of a ridge have the same pieces.
  void ridge(const std::vector<Side>& sides) {
    std::vector<Vec2> all;
    for (const Side& s : sides) {
      for (Vec2 p : {s.a, s.b}) {
        if (std::none_of(all.begin(), all.end(), [&](Vec2 q) { return dist(p, q) < 5e-3; })) all.push_back(p);
      }
    }
    for (const Side& s : sides) {
      std::vector<std::pair<double, Vec2>> on;
      for (Vec2 p : all) {
        const double a = dot(p - s.a, s.e->d);
        if (std::fabs(dot(p - s.a, s.e->n)) < 0.05 && a > -0.05 && a < s.along() + 0.05) on.emplace_back(a, p);
      }
      std::sort(on.begin(), on.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (size_t i = 0; i + 1 < on.size(); ++i) record(*s.e, on[i].second, on[i + 1].second);
    }
  }

  static constexpr double kLook = 1000;  // mm: far enough for exact speeds
  std::vector<Edge> edges_;
  std::vector<Segments> faces_;
  std::vector<std::vector<Front>> loops_;
};

std::vector<Edge> edgesOf(const Ring& r, const std::vector<double>& speeds) {
  std::vector<Edge> out;
  for (size_t i = 0; i < r.size(); ++i) {
    Edge e;
    e.d = geom2d::unit(r[(i + 1) % r.size()] - r[i]);
    e.n = perp(e.d);
    e.c = dot(e.n, r[i]);
    e.v = speeds[i];
    e.face = int(i);
    out.push_back(e);
  }
  return out;
}

// The rings of all faces, or none: together they have to be the outline.
std::vector<Ring> facesOf(const Ring& outline, const std::vector<double>& speeds) {
  if (outline.size() < 3 || outline.size() > kMaxRoofEdges || speeds.size() != outline.size()) return {};
  Skeleton s(edgesOf(outline, speeds), outline);
  if (!s.run()) return {};
  std::vector<Ring> out;
  double sum = 0;
  for (size_t i = 0; i < outline.size(); ++i) {
    Ring r = traced(outline[i], outline[(i + 1) % outline.size()], s.faces()[i]);
    if (r.size() < 3 && speeds[i] > 0) return {};
    const double a = area(r);
    if (a < -1) return {};
    sum += a;
    out.push_back(std::move(r));
  }
  const double whole = area(outline);
  if (!(std::fabs(sum - whole) <= 1e-5 * whole + 10)) return {};
  return out;
}

// Without corners that aren't any; `edge[i]` is the first of the outline's edges in the i-th.
struct Clean {
  Ring ring;
  std::vector<std::vector<int>> edges;
};
Clean cleaned(Ring r, bool reversed) {
  const size_t n = r.size();
  std::vector<int> index(n);
  for (size_t i = 0; i < n; ++i) index[i] = int(i);
  if (reversed) {
    std::reverse(r.begin(), r.end());
    // Edge i then runs from the old corner n-1-i to n-2-i: the old edge n-2-i.
    for (size_t i = 0; i < n; ++i) index[i] = int((2 * n - 2 - i) % n);
  }
  Clean c;
  c.ring = r;
  for (int i : index) c.edges.push_back({i});
  for (bool again = true; again && c.ring.size() > 3;) {
    again = false;
    for (size_t i = 0; i < c.ring.size(); ++i) {
      const size_t k = c.ring.size(), before = (i + k - 1) % k;
      const Vec2 a = c.ring[before], b = c.ring[i], d = c.ring[(i + 1) % k];
      const double l = dist(a, b), m = dist(b, d);
      if (l > 0.01 && m > 0.01 && std::fabs(cross(b - a, d - b)) > 1e-5 * l * m) continue;
      if (l > 0.01 && m > 0.01 && dot(b - a, d - b) < 0) continue;  // a spike: leave it to the check
      c.edges[before].insert(c.edges[before].end(), c.edges[i].begin(), c.edges[i].end());
      c.edges.erase(c.edges.begin() + ptrdiff_t(i));
      c.ring.erase(c.ring.begin() + ptrdiff_t(i));
      again = true;
      break;
    }
  }
  return c;
}

// The ends of a gable roof nobody chose: short edges between corners that point out, no two beside
// each other.
std::vector<bool> chosenGables(const Ring& r) {
  const size_t n = r.size();
  std::vector<size_t> order;
  const auto convex = [&](size_t i) { return cross(r[i] - r[(i + n - 1) % n], r[(i + 1) % n] - r[i]) > 0; };
  for (size_t i = 0; i < n; ++i) {
    if (convex(i) && convex((i + 1) % n)) order.push_back(i);
  }
  const auto length = [&](size_t i) { return std::llround(dist(r[i], r[(i + 1) % n])); };
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return length(a) < length(b); });
  std::vector<bool> out(n);
  for (size_t i : order) {
    if (!out[(i + 1) % n] && !out[(i + n - 1) % n]) out[i] = true;
  }
  return out;
}

}  // namespace

std::vector<Ring> skeletonFaces(const Ring& outline, const std::vector<double>& speeds) { return facesOf(outline, speeds); }

RoofGeometry roofOf(const Roof& r, const Plan& plan, double ceiling) {
  RoofGeometry g;
  g.id = r.id;
  g.layer = r.layer;
  g.base = r.base > 0 ? r.base : ceiling;
  g.thickness = r.thickness;
  g.top = g.base + r.thickness;
  std::vector<Clean> outlines;
  if (!r.outline.empty()) {
    outlines.push_back(cleaned(r.outline, area(r.outline) < 0));
  } else {
    for (const Region& m : plan.mass) {
      if (m.level == 0) outlines.push_back(cleaned(m.outer, false));
    }
    if (outlines.empty()) g.problem = "there are no walls to stand on";
  }
  const double tan = std::tan(std::clamp(r.pitch, 0.1, 80.0) * doc::kDegToRad);
  const double upright = r.thickness / std::cos(std::clamp(r.pitch, 0.1, 80.0) * doc::kDegToRad);
  const auto flat = [&](const Ring& eaves) { g.faces.push_back({eaves, {g.base, {}}, -1}); };
  bool sloped = false;
  for (const Clean& c : outlines) {
    g.walls.push_back(c.ring);
    std::vector<Region> grown = offset({c.ring}, r.overhang);
    if (grown.empty()) continue;
    const size_t firstEave = g.eaves.size();
    for (const Region& e : grown) g.eaves.push_back(e.outer);
    if (r.kind == Roof::Kind::Flat) {
      for (size_t i = firstEave; i < g.eaves.size(); ++i) flat(g.eaves[i]);
      continue;
    }
    if (r.kind == Roof::Kind::Shed) {
      Plane p;
      p.slope = geom2d::polar(r.fall * doc::kDegToRad) * -tan;
      double low = HUGE_VAL;
      for (Vec2 v : c.ring) low = std::min(low, p.at(v));
      p.z0 = g.base - low;
      for (size_t i = firstEave; i < g.eaves.size(); ++i) g.faces.push_back({g.eaves[i], p, -1});
      sloped = true;
      continue;
    }
    std::vector<bool> gable(c.ring.size());
    if (r.kind == Roof::Kind::Gable) {
      if (r.gables.empty()) {
        gable = chosenGables(c.ring);
      } else {
        for (size_t i = 0; i < gable.size(); ++i) {
          for (int e : c.edges[i]) gable[i] = gable[i] || std::find(r.gables.begin(), r.gables.end(), e) != r.gables.end();
        }
      }
    }
    // The eaves' edges are the outline's, moved out: a gable's is a gable. Exact lines, so that
    // edges that were in line stay so.
    const Ring eaves = cleaned(grown.front().outer, false).ring;
    std::vector<double> speeds;
    for (size_t i = 0; i < eaves.size(); ++i) {
      const Vec2 a = eaves[i], b = eaves[(i + 1) % eaves.size()], d = geom2d::unit(b - a);
      bool isGable = false;
      double closest = 1;
      for (size_t k = 0; k < c.ring.size(); ++k) {
        const Vec2 p = c.ring[k], e = geom2d::unit(c.ring[(k + 1) % c.ring.size()] - p);
        if (dot(d, e) < 0.9999) continue;
        const double off = std::fabs(dot((a + b) / 2 - p, perp(d)) + r.overhang);
        // The nearest along the line, if several are on it.
        const double along = dot((a + b) / 2 - p, e), len = dist(p, c.ring[(k + 1) % c.ring.size()]);
        if (off < 0.5 && along > -r.overhang && along < len + r.overhang && off < closest) closest = off + 1e-9, isGable = gable[k];
      }
      speeds.push_back(isGable ? 0 : 1);
    }
    const std::vector<Ring> rings = grown.size() == 1 && grown.front().holes.empty() ? facesOf(eaves, speeds) : std::vector<Ring>();
    if (rings.empty()) {
      g.problem = r.kind == Roof::Kind::Gable ? "these gables don't close a roof over this outline" : "no roof closes over this outline";
      for (size_t i = firstEave; i < g.eaves.size(); ++i) flat(g.eaves[i]);
      continue;
    }
    sloped = true;
    for (size_t i = 0; i < rings.size(); ++i) {
      if (rings[i].size() < 3 || area(rings[i]) < 1) continue;
      const Vec2 n = perp(geom2d::unit(eaves[(i + 1) % eaves.size()] - eaves[i]));
      Plane p;
      p.slope = n * tan;
      p.z0 = g.base - (dot(n, eaves[i]) + r.overhang) * tan;
      g.faces.push_back({rings[i], p, int(i)});
      for (size_t k = 1; k < rings[i].size(); ++k) {  // the first is the eaves
        const Vec2 a = rings[i][k], b = rings[i][(k + 1) % rings[i].size()];
        // Each fold is in two faces; a gable's rakes are in one, on the eaves.
        const bool seen = std::any_of(g.folds.begin(), g.folds.end(), [&](const auto& f) {
          return (dist(f.first, a) < 0.05 && dist(f.second, b) < 0.05) || (dist(f.first, b) < 0.05 && dist(f.second, a) < 0.05);
        });
        if (!seen) g.folds.emplace_back(a, b);
      }
    }
  }
  if (sloped) g.thickness = upright;
  g.top = g.base;
  for (const RoofFace& f : g.faces) {
    for (Vec2 p : f.ring) g.top = std::max(g.top, f.under.at(p) + g.thickness);
  }
  return g;
}

}  // namespace aiocad::plan
