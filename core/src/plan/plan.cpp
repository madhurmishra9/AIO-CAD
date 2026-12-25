// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/plan.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include <clipper2/clipper.h>

#include "document/building.h"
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

std::vector<Vec2> ringOf(const doc::Entity& e) {
  std::vector<Vec2> out;
  if (const doc::Points* v = prop<doc::Points>(e, "vertices")) {
    for (const auto& q : *v) out.push_back({q.x, q.y});
  }
  return out;
}

Stair stairFrom(const doc::Entity& e) {
  Stair s;
  s.id = e.id;
  const std::string k = str(e, "kind", "straight");
  s.kind = k == "u" ? Stair::Kind::U : k == "l" ? Stair::Kind::L : Stair::Kind::Straight;
  s.position = pt(e, "position");
  s.rotation = num(e, "rotation", 0);
  s.width = num(e, "width", 900);
  s.going = num(e, "going", 250);
  s.gap = num(e, "gap", 100);
  if (const int64_t* n = prop<int64_t>(e, "steps")) s.steps = int(*n);
  if (const int64_t* n = prop<int64_t>(e, "first")) s.first = int(*n);
  s.right = str(e, "turn") == "right";
  s.height = num(e, "height", 0);
  s.layer = refOf(e, "layer");
  return s;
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
    w.fillScale = num(e, "fill_scale", 1);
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
  } else if (e.type == "stair") {
    in.stairs.push_back(stairFrom(e));
  } else if (e.type == "beam") {
    in.beams.push_back({e.id, pt(e, "start"), pt(e, "end"), num(e, "width", 230), num(e, "depth", 450), num(e, "drop", 0), refOf(e, "layer")});
  } else if (e.type == "slab") {
    const bool* opening = prop<bool>(e, "opening");
    in.slabs.push_back({e.id, ringOf(e), num(e, "thickness", 150), num(e, "top", 0), opening && *opening, refOf(e, "layer")});
  } else if (e.type == "roof") {
    Roof r;
    r.id = e.id;
    const std::string k = str(e, "kind", "hip");
    r.kind = k == "flat" ? Roof::Kind::Flat : k == "shed" ? Roof::Kind::Shed : k == "gable" ? Roof::Kind::Gable : Roof::Kind::Hip;
    r.outline = ringOf(e);
    r.pitch = num(e, "pitch", 30);
    r.fall = num(e, "fall", 270);
    r.overhang = num(e, "overhang", 600);
    r.thickness = num(e, "thickness", 150);
    r.base = num(e, "base", 0);
    if (const doc::Numbers* g = prop<doc::Numbers>(e, "gables")) {
      for (double x : *g) r.gables.push_back(int(x));
    }
    r.layer = refOf(e, "layer");
    in.roofs.push_back(std::move(r));
  } else if (e.type == "room") {
    in.rooms.push_back({e.id, e.name, pt(e, "label")});
  } else if (e.type == "plot") {
    if (const doc::Points* v = prop<doc::Points>(e, "vertices")) {
      in.plot.clear();
      for (const auto& q : *v) in.plot.push_back({q.x, q.y});
    }
  }
}

}  // namespace

bool isPlanInput(const std::string& type) {
  const doc::TypeSpec* t = doc::findType(type);
  return t && (t->plan || type == "document" || type == "level");
}

Input inputFrom(const doc::Document& d, EntityId floor) {
  std::vector<doc::Entity> all;
  for (const auto& t : doc::allTypes()) {
    if (!isPlanInput(t.name)) continue;
    for (EntityId id : d.list(t.name)) {
      if (auto e = d.get(id)) all.push_back(std::move(*e));
    }
  }
  return inputFrom(all, floor);
}

Input inputFrom(const std::vector<doc::Entity>& entities, EntityId floor) {
  Input in;
  in.floor = floor;
  std::vector<const doc::Entity*> levels;
  for (const auto& e : entities) {
    if (e.type == "document" || e.type == "level") levels.push_back(&e);
  }
  const std::vector<doc::Storey> storeys = doc::storeysOf(levels);
  size_t at = 0;
  for (size_t i = 0; i < storeys.size(); ++i) {
    if (storeys[i].id == floor) at = i;
  }
  const auto ceiling = [&](size_t i) {
    return std::max(100.0, storeys[i].height - (i + 1 < storeys.size() ? storeys[i + 1].slab : storeys[i].slab));
  };
  in.ceiling = ceiling(at);
  in.slabAbove = at + 1 < storeys.size() ? storeys[at + 1].slab : storeys[at].slab;
  if (at) in.belowCeiling = ceiling(at - 1);
  for (const auto& e : entities) {
    const EntityId on = refOf(e, "owner");
    if (on == floor) {
      add(in, e);
    } else if (at && e.type == "stair" && on == storeys[at - 1].id) {
      in.stairsBelow.push_back(stairFrom(e));
      if (!(in.stairsBelow.back().height > 0)) in.stairsBelow.back().height = storeys[at - 1].height;
    }
  }
  for (Wall& w : in.walls) w.height = w.height > 0 ? w.height : in.ceiling;
  for (Column& c : in.columns) c.height = c.height > 0 ? c.height : in.ceiling;
  for (Stair& s : in.stairs) s.height = s.height > 0 ? s.height : storeys[at].height;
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

void collect(const C::PolyPath64& node, std::vector<Region>& out, int level = 0) {
  for (const auto& child : node) {
    // Children of the root and of holes are outer rings; their children are holes.
    Region r;
    r.level = level;
    r.outer = fromC(child->Polygon());
    if (area(r.outer) < 0) std::reverse(r.outer.begin(), r.outer.end());
    for (const auto& hole : *child) {
      Ring h = fromC(hole->Polygon());
      if (area(h) > 0) std::reverse(h.begin(), h.end());
      r.holes.push_back(std::move(h));
      collect(*hole, out, level + 1);  // islands inside the hole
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

// ---- columns and spaces

Ring outline(const Column& c) {
  Ring r;
  const double a = c.rotation * geom2d::kPi / 180;
  const Vec2 u = geom2d::polar(a), v = perp(u);
  if (c.round) {
    // 64 sides, with the radius chosen so the polygon has the circle's area.
    constexpr int kSides = 64;
    const double k = std::sqrt(geom2d::kPi / (kSides / 2.0 * std::sin(geom2d::kTwoPi / kSides)));
    for (int i = 0; i < kSides; ++i) r.push_back(c.centre + geom2d::polar(geom2d::kTwoPi * i / kSides, k * c.width / 2));
  } else {
    const Vec2 hu = u * (c.width / 2), hv = v * (c.depth / 2);
    r = {c.centre - hu - hv, c.centre + hu - hv, c.centre + hu + hv, c.centre - hu + hv};
  }
  return r;
}

// The share of the wall behind each stretch of an enclosed space's boundary, and the ring that
// results from pushing every stretch out by its share.
Ring builtUpRing(const Ring& ring, const Input& in, const Plan& plan, const std::vector<const Ring*>& enclosed) {
  constexpr double tol = 0.01;  // mm: Clipper2 rounds to 1 µm
  struct Seg {
    Vec2 a, b, d;  // offset ends, direction
  };
  std::vector<Seg> segs;
  // Vertices of every ring of the mass, where what lies beyond a face can change.
  std::vector<Vec2> marks;
  for (const auto& r : plan.mass) {
    marks.insert(marks.end(), r.outer.begin(), r.outer.end());
    for (const auto& h : r.holes) marks.insert(marks.end(), h.begin(), h.end());
  }
  for (size_t i = 0, n = ring.size(); i < n; ++i) {
    const Vec2 a = ring[i], b = ring[(i + 1) % n];
    const double len = geom2d::dist(a, b);
    if (len < tol) continue;
    const Vec2 d = (b - a) / len;
    const Vec2 out = -perp(d);  // the ring is anticlockwise: outside is on the right
    // Walls with a face along this edge.
    struct Face {
      size_t wall;
      double thickness, from, to;  // along the edge
    };
    std::vector<Face> faces;
    double reach = 0;
    for (size_t w = 0; w < plan.walls.size(); ++w) {
      const WallGeometry& g = plan.walls[w];
      if (g.length <= 0 || std::abs(cross(g.u, d)) > 1e-6) continue;
      const double off = dot(a - in.walls[w].start, g.n);
      if (std::abs(off - g.left) > tol && std::abs(off - g.right) > tol) continue;
      if (std::abs(dot(b - in.walls[w].start, g.n) - off) > tol) continue;
      double lo = 1e300, hi = -1e300;
      for (Vec2 q : g.outline) {
        const double t = dot(q - a, d);
        lo = std::min(lo, t);
        hi = std::max(hi, t);
      }
      if (hi < tol || lo > len - tol) continue;
      faces.push_back({w, g.left - g.right, lo, hi});
      reach = std::max(reach, g.left - g.right);
    }
    std::vector<double> cuts{0, len};
    for (const Face& f : faces) cuts.push_back(f.from), cuts.push_back(f.to);
    for (Vec2 q : marks) {
      const double across = dot(q - a, out);
      if (across > tol && across < reach + tol) cuts.push_back(dot(q - a, d));
    }
    std::sort(cuts.begin(), cuts.end());
    double prev = 0;
    for (double t : cuts) {
      if (t <= prev + tol || t > len + tol) continue;
      const double t1 = std::min(t, len);
      const double mid = (prev + t1) / 2;
      double share = 0;
      for (const Face& f : faces) {
        if (mid < f.from || mid > f.to) continue;
        // Beyond the wall: another enclosed space (or this one) takes half of it.
        const Vec2 probe = a + d * mid + out * (f.thickness + 1.0);
        bool inside = false;
        for (const Ring* r : enclosed) inside = inside || contains(*r, probe);
        share = inside ? f.thickness / 2 : f.thickness;
        break;
      }
      segs.push_back({a + d * prev + out * share, a + d * t1 + out * share, d});
      prev = t1;
    }
  }
  Ring r;
  for (size_t i = 0, n = segs.size(); i < n; ++i) {
    const Seg& s = segs[i];
    const Seg& t = segs[(i + 1) % n];
    if (std::abs(cross(s.d, t.d)) < 1e-9) {
      r.push_back(s.b);
      if (geom2d::dist(s.b, t.a) > tol) r.push_back(t.a);  // a step between different shares
    } else if (auto p = intersect({s.a, s.d}, {t.a, t.d})) {
      r.push_back(*p);
    }
  }
  return r;
}

void spaces(const Input& in, Plan& plan) {
  C::Paths64 solid = toC(plan.mass);
  for (const auto& c : plan.columns) solid.push_back(toC(c));
  auto space = [&](Ring ring, bool enclosed, const C::Paths64& subtract) {
    Space s;
    if (area(ring) < 0) std::reverse(ring.begin(), ring.end());
    s.enclosed = enclosed;
    s.carpet = regions(C::ClipType::Difference, {toC(ring)}, subtract);
    for (const auto& c : s.carpet) s.carpetArea += area(c);
    s.perimeter = perimeter(ring);
    s.ring = std::move(ring);
    plan.spaces.push_back(std::move(s));
  };
  // Enclosed: the holes in the wall mass.
  for (const auto& r : plan.mass) {
    for (const auto& h : r.holes) space(h, true, solid);
  }
  std::vector<const Ring*> enclosed;
  for (const auto& s : plan.spaces) enclosed.push_back(&s.ring);
  for (auto& s : plan.spaces) {
    s.builtUp = builtUpRing(s.ring, in, plan, enclosed);
    s.builtUpArea = std::abs(area(s.builtUp));
  }
  for (const auto& r : plan.mass) {
    if (r.level == 0) plan.floorBuiltUpArea += std::abs(area(r.outer));
  }
  // Open: the plot less the building.
  if (in.plot.size() >= 3) {
    C::Paths64 building;
    for (const auto& r : plan.mass) building.push_back(toC(r.outer));
    for (const auto& c : plan.columns) building.push_back(toC(c));
    Ring plot = in.plot;
    if (area(plot) < 0) std::reverse(plot.begin(), plot.end());
    for (const auto& r : regions(C::ClipType::Difference, {toC(plot)}, building)) {
      space(r.outer, false, building);
      Space& s = plan.spaces.back();
      s.builtUp = s.ring;
      s.builtUpArea = s.carpetArea;
    }
  }
  // Rooms: the space their label is in. Enclosed spaces come first, so a label inside the
  // building finds its room before the open space around it.
  for (const Room& room : in.rooms) {
    RoomGeometry g;
    g.id = room.id;
    for (size_t i = 0; i < plan.spaces.size(); ++i) {
      if (!contains(plan.spaces[i].ring, room.label)) continue;
      g.space = int(i);
      if (plan.spaces[i].room == 0) {
        plan.spaces[i].room = room.id;
      } else {
        g.problem = "another room's label is in the same space";
      }
      break;
    }
    if (g.space < 0) g.problem = "its label isn't inside a space";
    plan.rooms.push_back(std::move(g));
  }
}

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
      Junction j;
      j.ring = std::move(r);
      for (size_t k : order) j.walls.push_back(ends[k].wall);
      std::sort(j.walls.begin(), j.walls.end());
      j.walls.erase(std::unique(j.walls.begin(), j.walls.end()), j.walls.end());
      plan.junctions.push_back(std::move(j));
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

  for (const Column& c : in.columns) plan.columns.push_back(outline(c));
  spaces(in, plan);
  return plan;
}

std::vector<Region> difference(const std::vector<Ring>& subjects, const std::vector<Ring>& clips) {
  C::Paths64 s, c;
  for (const Ring& r : subjects) s.push_back(toC(r));
  for (const Ring& r : clips) c.push_back(toC(r));
  return regions(C::ClipType::Difference, s, c);
}

std::vector<Region> intersection(const std::vector<Ring>& subjects, const std::vector<Ring>& clips) {
  C::Paths64 s, c;
  for (const Ring& r : subjects) s.push_back(toC(r));
  for (const Ring& r : clips) c.push_back(toC(r));
  return regions(C::ClipType::Intersection, s, c);
}

std::vector<Region> offset(const std::vector<Ring>& rings, double by) {
  C::Paths64 s;
  for (const Ring& r : rings) s.push_back(toC(r));
  s = C::Union(s, C::FillRule::NonZero);
  if (by != 0) s = C::InflatePaths(s, by * kScale, C::JoinType::Miter, C::EndType::Polygon, 10);
  return regions(C::ClipType::Union, s, {});
}

Schedule schedule(const Plan& p) {
  Schedule s;
  s.floorBuiltUpArea = p.floorBuiltUpArea;
  std::vector<bool> used(p.spaces.size());
  for (const auto& r : p.rooms) {
    if (r.space < 0 || used[size_t(r.space)]) continue;
    used[size_t(r.space)] = true;
    const Space& sp = p.spaces[size_t(r.space)];
    s.rows.push_back({r.id, {}, sp.carpetArea, sp.builtUpArea, sp.perimeter});
  }
  for (size_t i = 0; i < p.spaces.size(); ++i) {
    if (!used[i] && p.spaces[i].enclosed) {
      s.rows.push_back({0, "Unnamed space", p.spaces[i].carpetArea, p.spaces[i].builtUpArea, p.spaces[i].perimeter});
    }
  }
  for (const auto& r : s.rows) {
    s.carpetArea += r.carpetArea;
    s.builtUpArea += r.builtUpArea;
  }
  return s;
}

}  // namespace aiocad::plan
