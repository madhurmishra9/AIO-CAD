// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/plan.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include <clipper2/clipper.h>

#include "document/document.h"

namespace aiocad::plan {

namespace C = Clipper2Lib;
using geom2d::cross;
using geom2d::dot;
using geom2d::norm;
using geom2d::perp;

bool Opening::isDoor() const { return kind == "door" || kind == "double_door" || kind == "sliding_door" || kind == "opening"; }
bool Opening::isWindow() const { return !isDoor(); }

// ---- input

namespace {

template <class T>
const T* prop(const doc::Entity& e, const char* k) {
  auto it = e.props.find(k);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}
double num(const doc::Entity& e, const char* k, double def) {
  const double* v = prop<double>(e, k);
  return v ? *v : def;
}
std::string str(const doc::Entity& e, const char* k, std::string def = {}) {
  const std::string* v = prop<std::string>(e, k);
  return v ? *v : def;
}
Vec2 pt(const doc::Entity& e, const char* k) {
  const doc::Point* p = prop<doc::Point>(e, k);
  return p ? Vec2{p->x, p->y} : Vec2{};
}
EntityId refOf(const doc::Entity& e, const char* k) {
  const doc::Ref* r = prop<doc::Ref>(e, k);
  return r ? r->id : 0;
}

void add(Input& in, const doc::Entity& e) {
  if (e.type == "wall") {
    Wall w;
    w.id = e.id;
    w.start = pt(e, "start");
    w.end = pt(e, "end");
    w.thickness = num(e, "thickness", 230);
    w.height = num(e, "height", 3000);
    const std::string j = str(e, "justification", "centre");
    w.justification = j == "left" ? Wall::Justification::Left
                      : j == "right" ? Wall::Justification::Right
                                     : Wall::Justification::Centre;
    w.fill = str(e, "fill", "solid");
    w.layer = refOf(e, "layer");
    in.walls.push_back(std::move(w));
  } else if (e.type == "opening") {
    Opening o;
    o.id = e.id;
    o.wall = refOf(e, "wall");
    o.kind = str(e, "kind", "door");
    o.offset = num(e, "offset", 1000);
    o.width = num(e, "width", 900);
    o.height = num(e, "height", 2100);
    o.sill = num(e, "sill", 0);
    o.frame = num(e, "frame", 50);
    o.hingeAtEnd = str(e, "hinge") == "end";
    o.openLeft = str(e, "side", "left") == "left";
    o.layer = refOf(e, "layer");
    in.openings.push_back(std::move(o));
  } else if (e.type == "column") {
    Column c;
    c.id = e.id;
    c.centre = pt(e, "centre");
    c.round = str(e, "shape") == "round";
    c.width = num(e, "width", 300);
    c.depth = num(e, "depth", 300);
    c.rotation = num(e, "rotation", 0);
    c.height = num(e, "height", 3000);
    c.layer = refOf(e, "layer");
    in.columns.push_back(c);
  } else if (e.type == "room") {
    in.rooms.push_back({e.id, e.name, pt(e, "label")});
  }
}

}  // namespace

Input inputFrom(const doc::Document& d) {
  Input in;
  for (const char* t : {"wall", "opening", "column", "room"}) {
    for (EntityId id : d.list(t)) {
      if (auto e = d.get(id)) add(in, *e);
    }
  }
  return in;
}

Input inputFrom(const std::vector<doc::Entity>& entities) {
  Input in;
  for (const auto& e : entities) add(in, e);
  return in;
}

// ---- rings

double area(const Ring& r) {
  double a = 0;
  for (size_t i = 0, n = r.size(); i < n; ++i) a += cross(r[i], r[(i + 1) % n]);
  return a / 2;
}

double perimeter(const Ring& r) {
  double l = 0;
  for (size_t i = 0, n = r.size(); i < n; ++i) l += geom2d::dist(r[i], r[(i + 1) % n]);
  return l;
}

double area(const Region& r) {
  double a = std::abs(area(r.outer));
  for (const auto& h : r.holes) a -= std::abs(area(h));
  return a;
}

bool contains(const Ring& r, Vec2 p) {
  bool in = false;
  for (size_t i = 0, n = r.size(), j = n - 1; i < n; j = i++) {
    const Vec2 a = r[i], b = r[j];
    // On the boundary counts as inside.
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len > 0 && std::abs(cross(ab, p - a)) / len < 1e-9 && dot(p - a, ab) >= 0 && dot(p - b, a - b) >= 0) {
      return true;
    }
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
  }
  return in;
}

const WallGeometry* Plan::wall(EntityId id) const {
  for (const auto& w : walls) {
    if (w.id == id) return &w;
  }
  return nullptr;
}

// ---- walls

namespace {

// Clipper2 works in integers: 1 unit = 1 µm.
constexpr double kScale = 1000.0;

C::Point64 toC(Vec2 p) { return {std::llround(p.x * kScale), std::llround(p.y * kScale)}; }
Vec2 fromC(const C::Point64& p) { return {double(p.x) / kScale, double(p.y) / kScale}; }

C::Path64 toC(const Ring& r) {
  C::Path64 p;
  p.reserve(r.size());
  for (Vec2 v : r) p.push_back(toC(v));
  return p;
}
Ring fromC(const C::Path64& p) {
  Ring r;
  r.reserve(p.size());
  for (const auto& v : p) r.push_back(fromC(v));
  return r;
}

void collect(const C::PolyPath64& node, std::vector<Region>& out) {
  for (const auto& child : node) {
    // Children of the root and of holes are outer rings; their children are holes.
    Region r;
    r.outer = fromC(child->Polygon());
    if (area(r.outer) < 0) std::reverse(r.outer.begin(), r.outer.end());
    for (const auto& hole : *child) {
      Ring h = fromC(hole->Polygon());
      if (area(h) > 0) std::reverse(h.begin(), h.end());
      r.holes.push_back(std::move(h));
      collect(*hole, out);  // islands inside the hole
    }
    out.push_back(std::move(r));
  }
}

std::vector<Region> regions(C::ClipType op, const C::Paths64& subjects, const C::Paths64& clips) {
  C::PolyTree64 tree;
  C::BooleanOp(op, C::FillRule::NonZero, subjects, clips, tree);
  std::vector<Region> out;
  collect(tree, out);
  return out;
}

C::Paths64 toC(const std::vector<Region>& rs) {
  C::Paths64 out;
  for (const auto& r : rs) {
    out.push_back(toC(r.outer));
    for (const auto& h : r.holes) out.push_back(toC(h));
  }
  return out;
}

struct Line {  // p + t·d
  Vec2 p, d;
};

std::optional<Vec2> intersect(const Line& a, const Line& b) {
  const double den = cross(a.d, b.d);
  if (std::abs(den) < 1e-9) return std::nullopt;
  const double t = cross(b.p - a.p, b.d) / den;
  return a.p + a.d * t;
}

// One end of a wall, seen from the node it joins at: `out` points away from the node, into the
// wall. Its "ccw" face is on the left of `out`, its "cw" face on the right.
struct End {
  size_t wall;
  bool atStart;
  Vec2 out;
  double angle;
  Vec2 point;  // the drawn end point
};

}  // namespace

Plan build(const Input& in) {
  Plan plan;
  const size_t n = in.walls.size();
  plan.walls.resize(n);
  // Per wall end: the corner on the wall's left face and on its right face (absolute sides).
  std::vector<std::optional<Vec2>> leftAt[2], rightAt[2];
  for (auto& v : leftAt) v.resize(n);
  for (auto& v : rightAt) v.resize(n);
  std::vector<C::Path64> hubs;

  for (size_t i = 0; i < n; ++i) {
    const Wall& w = in.walls[i];
    WallGeometry& g = plan.walls[i];
    g.id = w.id;
    g.length = geom2d::dist(w.start, w.end);
    g.u = g.length > 0 ? (w.end - w.start) / g.length : Vec2{1, 0};
    g.n = perp(g.u);
    switch (w.justification) {
      case Wall::Justification::Centre: g.left = w.thickness / 2, g.right = -w.thickness / 2; break;
      case Wall::Justification::Left: g.left = w.thickness, g.right = 0; break;
      case Wall::Justification::Right: g.left = 0, g.right = -w.thickness; break;
    }
  }
  auto face = [&](size_t i, bool left) {
    const WallGeometry& g = plan.walls[i];
    return Line{in.walls[i].start + g.n * (left ? g.left : g.right), g.u};
  };
  auto centre = [&](size_t i) {
    const WallGeometry& g = plan.walls[i];
    return Line{in.walls[i].start + g.n * ((g.left + g.right) / 2), g.u};
  };
  // Where a face line crosses the line through the end point perpendicular to the wall.
  auto square = [&](size_t i, bool atStart, bool left) {
    const WallGeometry& g = plan.walls[i];
    return (atStart ? in.walls[i].start : in.walls[i].end) + g.n * (left ? g.left : g.right);
  };

  // Nodes: drawn ends within the join tolerance.
  std::vector<End> ends;
  for (size_t i = 0; i < n; ++i) {
    if (plan.walls[i].length <= 0) continue;
    for (bool atStart : {true, false}) {
      const Vec2 out = atStart ? plan.walls[i].u : -plan.walls[i].u;
      ends.push_back({i, atStart, out, geom2d::angleOf(out), atStart ? in.walls[i].start : in.walls[i].end});
    }
  }
  std::vector<int> nodeOf(ends.size(), -1);
  std::vector<std::vector<size_t>> nodes;
  for (size_t a = 0; a < ends.size(); ++a) {
    if (nodeOf[a] >= 0) continue;
    nodeOf[a] = int(nodes.size());
    nodes.push_back({a});
    for (size_t k = 0; k < nodes.back().size(); ++k) {  // transitively: chains of near points
      const Vec2 p = ends[nodes.back()[k]].point;
      for (size_t b = 0; b < ends.size(); ++b) {
        if (nodeOf[b] < 0 && geom2d::dist(ends[b].point, p) <= kJoinTolerance) {
          nodeOf[b] = nodeOf[a];
          nodes.back().push_back(b);
        }
      }
    }
  }

  // Ends alone at their node may end on another wall's body: a T.
  std::vector<std::vector<std::pair<double, double>>> blocked(n);  // per wall: stretches others join
  for (const auto& node : nodes) {
    if (node.size() == 1) {
      const End& e = ends[node[0]];
      const size_t i = e.wall;
      for (size_t j = 0; j < n; ++j) {
        if (j == i || plan.walls[j].length <= 0) continue;
        const WallGeometry& h = plan.walls[j];
        const Vec2 rel = e.point - in.walls[j].start;
        const double along = dot(rel, h.u), across = dot(rel, h.n);
        if (along < -kJoinTolerance || along > h.length + kJoinTolerance) continue;
        if (across < h.right - kJoinTolerance || across > h.left + kJoinTolerance) continue;
        if (std::abs(cross(plan.walls[i].u, h.u)) < 1e-6) continue;  // parallel: an overlap, not a T
        // Cut this wall's end along the host's centre line.
        const Line c = centre(j);
        const auto l = intersect(face(i, true), c), r = intersect(face(i, false), c);
        if (!l || !r) continue;
        // Keep the cut within a few thicknesses (very oblique walls).
        const double reach = 4 * (in.walls[i].thickness + in.walls[j].thickness);
        if (geom2d::dist(*l, e.point) > reach || geom2d::dist(*r, e.point) > reach) continue;
        const int s = e.atStart ? 0 : 1;
        leftAt[s][i] = *l;
        rightAt[s][i] = *r;
        // The host can't take an opening where this wall meets its face.
        double lo = 1e300, hi = -1e300;
        for (const Line& f : {face(i, true), face(i, false)}) {
          for (bool hostLeft : {true, false}) {
            if (auto p = intersect(f, face(j, hostLeft))) {
              const double t = dot(*p - in.walls[j].start, h.u);
              lo = std::min(lo, t);
              hi = std::max(hi, t);
            }
          }
        }
        if (lo <= hi) blocked[j].push_back({lo, hi});
        break;
      }
      continue;
    }
    // Two or more ends: corners between neighbours in angular order.
    std::vector<size_t> order = node;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return ends[a].angle < ends[b].angle; });
    std::vector<Vec2> hub;
    for (size_t k = 0; k < order.size(); ++k) {
      const End& a = ends[order[k]];
      const End& b = ends[order[(k + 1) % order.size()]];
      // a's face on its anticlockwise side (looking along `out`), b's on its clockwise side.
      // Looking away from the start, anticlockwise is the wall's left; from the end, its right.
      const bool aLeft = a.atStart, bLeft = !b.atStart;
      const Line fa = face(a.wall, aLeft), fb = face(b.wall, bLeft);
      std::optional<Vec2> p = a.wall == b.wall ? std::nullopt : intersect(fa, fb);
      const double reach = 5 * std::max(in.walls[a.wall].thickness, in.walls[b.wall].thickness);
      std::optional<Vec2> pa = p, pb = p;
      if (!p || geom2d::dist(*p, a.point) > reach || geom2d::dist(*p, b.point) > reach) {
        // Parallel or nearly so (a straight run, or walls folded onto each other): square ends.
        pa = square(a.wall, a.atStart, aLeft);
        pb = square(b.wall, b.atStart, bLeft);
      }
      (aLeft ? leftAt : rightAt)[a.atStart ? 0 : 1][a.wall] = *pa;
      (bLeft ? leftAt : rightAt)[b.atStart ? 0 : 1][b.wall] = *pb;
      hub.push_back(*pa);
      if (!(*pb == *pa)) hub.push_back(*pb);
    }
    // With three or more walls the space between the corners belongs to the junction.
    if (order.size() >= 3 && hub.size() >= 3) {
      Ring r = hub;
      if (area(r) < 0) std::reverse(r.begin(), r.end());
      hubs.push_back(toC(r));
    }
  }

  // Outlines.
  C::Paths64 subjects = hubs;
  for (size_t i = 0; i < n; ++i) {
    WallGeometry& g = plan.walls[i];
    if (g.length <= 0) continue;
    auto corner = [&](int s, bool left) {
      const auto& slot = (left ? leftAt : rightAt)[s][i];
      return slot ? *slot : square(i, s == 0, left);
    };
    g.outline = {corner(0, false), corner(1, false), corner(1, true), corner(0, true)};
    if (area(g.outline) < 0) std::reverse(g.outline.begin(), g.outline.end());
    // The clear stretch: between the furthest-reaching corner at each end.
    auto t = [&](Vec2 p) { return dot(p - in.walls[i].start, g.u); };
    g.clearFrom = std::max({0.0, t(corner(0, false)), t(corner(0, true))});
    g.clearTo = std::min({g.length, t(corner(1, false)), t(corner(1, true))});
    subjects.push_back(toC(g.outline));
  }
  plan.mass = regions(C::ClipType::Union, subjects, {});

  // Openings.
  std::map<EntityId, std::vector<size_t>> byWall;
  for (size_t k = 0; k < in.openings.size(); ++k) byWall[in.openings[k].wall].push_back(k);
  plan.openings.resize(in.openings.size());
  C::Paths64 cuts;
  for (size_t i = 0; i < n; ++i) {
    const Wall& w = in.walls[i];
    const WallGeometry& g = plan.walls[i];
    auto it = byWall.find(w.id);
    if (it == byWall.end()) continue;
    std::vector<size_t> ks = it->second;
    std::sort(ks.begin(), ks.end(), [&](size_t a, size_t b) { return in.openings[a].offset < in.openings[b].offset; });
    double last = -1e300;
    for (size_t k : ks) {
      const Opening& o = in.openings[k];
      OpeningGeometry& og = plan.openings[k];
      og.id = o.id;
      og.wall = o.wall;
      og.from = o.offset - o.width / 2;
      og.to = o.offset + o.width / 2;
      constexpr double eps = 1e-6;
      if (g.length <= 0) {
        og.problem = "its wall has no length";
      } else if (og.from < g.clearFrom - eps || og.to > g.clearTo + eps) {
        og.problem = "it doesn't fit in its wall";
      } else if (og.from < last - eps) {
        og.problem = "it overlaps another opening";
      } else {
        for (const auto& [lo, hi] : blocked[i]) {
          if (og.from < hi - eps && og.to > lo + eps) og.problem = "it overlaps a wall that joins here";
        }
      }
      if (!og.problem.empty()) continue;
      og.fits = true;
      last = og.to;
      // A little past both faces, so the cut is clean.
      const double over = 1.0;
      const Vec2 a = w.start + g.u * og.from, b = w.start + g.u * og.to;
      og.cut = {a + g.n * (g.right - over), b + g.n * (g.right - over), b + g.n * (g.left + over),
                a + g.n * (g.left + over)};
      cuts.push_back(toC(og.cut));
    }
  }
  for (size_t k = 0; k < in.openings.size(); ++k) {
    if (plan.openings[k].id == 0) {  // its wall doesn't exist
      plan.openings[k].id = in.openings[k].id;
      plan.openings[k].wall = in.openings[k].wall;
      plan.openings[k].problem = "its wall is missing";
    }
  }
  plan.drawn = cuts.empty() ? plan.mass : regions(C::ClipType::Difference, toC(plan.mass), cuts);
  return plan;
}

}  // namespace aiocad::plan
