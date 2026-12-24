// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

#include <mapbox/earcut.hpp>

#include "plan/furniture.h"
#include "document/geometry.h"

namespace aiocad::plan {

namespace {

using geom2d::cross;
using geom2d::dot;
using geom2d::perp;

constexpr double kLeaf = 40;     // door leaf thickness (mm)
constexpr double kGlass = 6;     // pane thickness
constexpr double kOpenDeg = 30;  // doors are shown this far open

template <class T>
const T* prop(const doc::Entity& e, const char* k) {
  auto it = e.props.find(k);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}
double num(const doc::Entity& e, const char* k, double def = 0) {
  const double* v = prop<double>(e, k);
  return v ? *v : def;
}

// Appends prisms to a mesh: flat-shaded, with outline edges (top and bottom rings, and the
// vertical edges at corners).
struct Builder {
  geom::Mesh& m;

  uint32_t vertex(Vec2 p, double z, float nx, float ny, float nz) {
    const uint32_t i = uint32_t(m.positions.size() / 3);
    m.positions.insert(m.positions.end(), {float(p.x), float(p.y), float(z)});
    m.normals.insert(m.normals.end(), {nx, ny, nz});
    return i;
  }
  void edge(Vec2 a, double za, Vec2 b, double zb) {
    m.edgePositions.insert(m.edgePositions.end(),
                           {float(a.x), float(a.y), float(za), float(b.x), float(b.y), float(zb)});
  }

  // The region (outer anticlockwise, holes clockwise) from z0 up to z1.
  void prism(const Region& r, double z0, double z1) {
    if (z1 - z0 <= 1e-6 || r.outer.size() < 3) return;
    std::vector<std::vector<std::array<double, 2>>> rings;
    std::vector<Vec2> flat;
    auto addRing = [&](const Ring& ring) {
      auto& out = rings.emplace_back();
      for (Vec2 p : ring) {
        out.push_back({p.x, p.y});
        flat.push_back(p);
      }
    };
    addRing(r.outer);
    for (const Ring& h : r.holes) {
      if (h.size() >= 3) addRing(h);
    }
    const std::vector<uint32_t> tri = mapbox::earcut<uint32_t>(rings);
    // Caps: earcut keeps the outer ring's orientation (anticlockwise: facing +z).
    const uint32_t top = uint32_t(m.positions.size() / 3);
    for (Vec2 p : flat) vertex(p, z1, 0, 0, 1);
    const uint32_t bottom = uint32_t(m.positions.size() / 3);
    for (Vec2 p : flat) vertex(p, z0, 0, 0, -1);
    for (size_t k = 0; k + 2 < tri.size(); k += 3) {
      // earcut's winding follows the input; make each top triangle anticlockwise seen from above.
      uint32_t a = tri[k], b = tri[k + 1], c = tri[k + 2];
      if (cross(flat[b] - flat[a], flat[c] - flat[a]) < 0) std::swap(b, c);
      m.indices.insert(m.indices.end(), {top + a, top + b, top + c});
      m.indices.insert(m.indices.end(), {bottom + a, bottom + c, bottom + b});
    }
    // Sides: one quad per edge, normal to the right of the ring's direction (outward for both
    // the anticlockwise outer and the clockwise holes).
    auto sides = [&](const Ring& ring) {
      const size_t n = ring.size();
      for (size_t i = 0; i < n; ++i) {
        const Vec2 a = ring[i], b = ring[(i + 1) % n];
        const double len = geom2d::dist(a, b);
        if (len <= 1e-9) continue;
        const Vec2 d = (b - a) * (1 / len), out{d.y, -d.x};
        const uint32_t v = vertex(a, z0, float(out.x), float(out.y), 0);
        vertex(b, z0, float(out.x), float(out.y), 0);
        vertex(b, z1, float(out.x), float(out.y), 0);
        vertex(a, z1, float(out.x), float(out.y), 0);
        m.indices.insert(m.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3});
        edge(a, z0, b, z0);
        edge(a, z1, b, z1);
        // A vertical edge where the outline turns (not along curves' small steps).
        const Vec2 p = ring[(i + n - 1) % n];
        const double lp = geom2d::dist(p, a);
        if (lp > 1e-9) {
          const Vec2 dp = (a - p) * (1 / lp);
          if (std::abs(cross(dp, d)) > 0.17 || dot(dp, d) < 0) edge(a, z0, a, z1);
        }
      }
    };
    sides(r.outer);
    for (const Ring& h : r.holes) {
      if (h.size() >= 3) sides(h);
    }
  }

  // The region between two planes, which may slope.
  void between(const Region& r, const Plane& low, const Plane& high) {
    if (r.outer.size() < 3) return;
    std::vector<std::vector<std::array<double, 2>>> rings;
    std::vector<Vec2> flat;
    const auto add = [&](const Ring& ring) {
      auto& out = rings.emplace_back();
      for (Vec2 p : ring) out.push_back({p.x, p.y}), flat.push_back(p);
    };
    add(r.outer);
    for (const Ring& h : r.holes) {
      if (h.size() >= 3) add(h);
    }
    const std::vector<uint32_t> tri = mapbox::earcut<uint32_t>(rings);
    const auto cap = [&](const Plane& plane, double up) {
      const double l = std::sqrt(1 + dot(plane.slope, plane.slope)) * up;
      const uint32_t first = uint32_t(m.positions.size() / 3);
      for (Vec2 p : flat) vertex(p, plane.at(p), float(-plane.slope.x / l), float(-plane.slope.y / l), float(1 / l));
      for (size_t k = 0; k + 2 < tri.size(); k += 3) {
        uint32_t a = tri[k], b = tri[k + 1], c = tri[k + 2];
        if ((cross(flat[b] - flat[a], flat[c] - flat[a]) < 0) == (up > 0)) std::swap(b, c);
        m.indices.insert(m.indices.end(), {first + a, first + b, first + c});
      }
    };
    cap(high, 1);
    cap(low, -1);
    const auto sides = [&](const Ring& ring) {
      const size_t n = ring.size();
      for (size_t i = 0; i < n; ++i) {
        const Vec2 a = ring[i], b = ring[(i + 1) % n];
        const double len = geom2d::dist(a, b);
        if (len <= 1e-9) continue;
        const Vec2 d = (b - a) * (1 / len), out{d.y, -d.x};
        const uint32_t v = vertex(a, low.at(a), float(out.x), float(out.y), 0);
        vertex(b, low.at(b), float(out.x), float(out.y), 0);
        vertex(b, high.at(b), float(out.x), float(out.y), 0);
        vertex(a, high.at(a), float(out.x), float(out.y), 0);
        m.indices.insert(m.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3});
        edge(a, low.at(a), b, low.at(b));
        edge(a, high.at(a), b, high.at(b));
        edge(a, low.at(a), a, high.at(a));
      }
    };
    sides(r.outer);
    for (const Ring& h : r.holes) {
      if (h.size() >= 3) sides(h);
    }
  }

  // A box on the floor plan: from `o` along unit `u` by `lu`, along perp(u) by `lv`, z0 to z1.
  void box(Vec2 o, Vec2 u, double lu, double lv, double z0, double z1) {
    if (lu <= 1e-6 || lv <= 1e-6) return;
    const Vec2 v = perp(u);
    Region r;
    r.outer = {o, o + u * lu, o + u * lu + v * lv, o + v * lv};
    prism(r, z0, z1);
  }
};

void bounds(geom::Mesh& m) {
  if (m.positions.empty()) return;
  for (int k = 0; k < 3; ++k) {
    m.boundsMin[k] = m.boundsMax[k] = m.positions[size_t(k)];
  }
  for (size_t i = 0; i < m.positions.size(); i += 3) {
    for (int k = 0; k < 3; ++k) {
      m.boundsMin[k] = std::min(m.boundsMin[k], m.positions[i + size_t(k)]);
      m.boundsMax[k] = std::max(m.boundsMax[k], m.positions[i + size_t(k)]);
    }
  }
}

void opening3d(Model3D& out, const Opening& o, const OpeningGeometry& og, const Wall& w, const WallGeometry& g,
               bool holeOnly) {
  Builder wall{out.parts[int(Surface::Wall)]}, door{out.parts[int(Surface::Door)]},
      frame{out.parts[int(Surface::Frame)]}, glass{out.parts[int(Surface::Glass)]};
  const Vec2 S = w.start, u = g.u, n = g.n;
  auto at = [&](double t, double across) { return S + u * t + n * across; };
  const double T = g.left - g.right, H = w.height;
  const double from = og.from, to = og.to, width = to - from;
  const double sill = std::clamp(o.sill, 0.0, H), head = std::clamp(o.sill + o.height, sill, H);
  // The wall below and above the opening, at the wall's faces.
  wall.box(at(from, g.right), u, width, T, 0, sill);
  wall.box(at(from, g.right), u, width, T, head, H);
  if (holeOnly || o.kind == "opening" || head - sill <= 0) return;

  const double fr = std::min(o.frame, width / 4);
  const bool isDoor = o.kind == "door" || o.kind == "double_door" || o.kind == "sliding_door";
  const double depth = std::min(T, 100.0), mid = g.right + T / 2, fd = mid - depth / 2;
  // Frame: jambs and head (and a bottom rail for windows).
  frame.box(at(from, fd), u, fr, depth, sill, head);
  frame.box(at(to - fr, fd), u, fr, depth, sill, head);
  frame.box(at(from + fr, fd), u, width - 2 * fr, depth, head - fr, head);
  if (!isDoor) frame.box(at(from + fr, fd), u, width - 2 * fr, depth, sill, sill + fr);
  const double a = from + fr, z = to - fr, top = head - fr, bottom = isDoor ? sill : sill + fr;

  if (o.kind == "door" || o.kind == "double_door") {
    const double face = o.openLeft ? g.left : g.right;
    const double turn = (o.openLeft ? 1 : -1) * kOpenDeg * doc::kDegToRad;
    auto leaf = [&](double hingeT, double closedT) {
      const double len = std::abs(closedT - hingeT);
      if (len <= 0) return;
      const Vec2 h = at(hingeT, face), closedDir = closedT > hingeT ? u : -u;
      // Turned towards the side it opens to: anticlockwise for closedDir × side > 0.
      const Vec2 side = o.openLeft ? n : -n;
      const double sign = cross(closedDir, side) > 0 ? 1 : -1;
      const Vec2 d = geom2d::Affine::rotate(sign * std::abs(turn)).applyVector(closedDir);
      // The leaf's back face on the wall face, its thickness into the swing.
      const Vec2 across = perp(d) * (cross(d, side) > 0 ? 1.0 : -1.0);
      Builder b = door;
      Region r;
      r.outer = {h, h + d * len, h + d * len + across * kLeaf, h + across * kLeaf};
      if (area(r.outer) < 0) std::reverse(r.outer.begin(), r.outer.end());
      b.prism(r, bottom, top);
    };
    if (o.kind == "double_door") {
      leaf(a, (a + z) / 2);
      leaf(z, (a + z) / 2);
    } else if (o.hingeAtEnd) {
      leaf(z, a);
    } else {
      leaf(a, z);
    }
  } else if (o.kind == "sliding_door" || o.kind == "sliding_window") {
    const double half = (z - a) / 2, lap = std::min(50.0, (z - a) / 8);
    Builder& panel = o.kind == "sliding_door" ? door : glass;
    const double t = o.kind == "sliding_door" ? kLeaf : kGlass;
    panel.box(at(a, g.right + T / 3 - t / 2), u, half + lap, t, bottom, top);
    panel.box(at(a + half - lap, g.right + 2 * T / 3 - t / 2), u, half + lap, t, bottom, top);
  } else {  // windows, fixed windows and ventilators: one pane in the middle of the frame
    glass.box(at(a, mid - kGlass / 2), u, z - a, kGlass, bottom, top);
  }
}

}  // namespace

uint32_t surfaceColour(Surface s) {
  switch (s) {
    case Surface::Wall: return 0xEDE9E1FF;
    case Surface::Column: return 0xD9D4CAFF;
    case Surface::Slab: return 0xB5B0A6FF;
    case Surface::Door: return 0x9A6A3EFF;
    case Surface::Frame: return 0x5B524AFF;
    case Surface::Glass: return 0xA8D0E659;
    case Surface::Furniture: return 0xCBB894FF;
    case Surface::Stair: return 0xC4BCAEFF;
    case Surface::Beam: return 0xC9C3B8FF;
    case Surface::Roof: return 0xA65F45FF;
    case Surface::Fabric: return 0x7D93A8FF;
    case Surface::Ceramic: return 0xF6F6F3FF;
    case Surface::Metal: return 0x8C9196FF;
  }
  return 0xFFFFFFFF;
}

std::vector<Furniture> furnitureOf(const draw2d::Scene& scene, EntityId floor) {
  std::vector<Furniture> out;
  std::map<EntityId, geom2d::Box2> boxes;  // block -> the box around its members
  auto boxOf = [&](const doc::Entity& block) -> const geom2d::Box2& {
    auto [it, fresh] = boxes.try_emplace(block.id);
    if (!fresh) return it->second;
    geom2d::Box2& b = it->second;
    for (EntityId id : scene.members(block.id)) {
      const doc::Entity* e = scene.find(id);
      if (!e) continue;
      if (e->type == "line") {
        if (auto* p = prop<doc::Point>(*e, "start")) b.add(doc::vec(*p));
        if (auto* p = prop<doc::Point>(*e, "end")) b.add(doc::vec(*p));
      } else if (e->type == "polyline") {
        if (auto* v = prop<doc::Points>(*e, "vertices")) {
          for (const auto& p : *v) b.add(Vec2{p.x, p.y});
        }
      } else if (e->type == "circle" || e->type == "arc") {
        if (auto* c = prop<doc::Point>(*e, "centre")) {
          const double r = num(*e, "radius");
          b.add(doc::vec(*c) - Vec2{r, r});
          b.add(doc::vec(*c) + Vec2{r, r});
        }
      }
    }
    return b;
  };
  scene.forEach([&](const doc::Entity& e) {
    if (e.type != "insert") return;
    auto* owner = prop<doc::Ref>(e, "owner");
    if ((owner ? owner->id : doc::kNoEntity) != floor) return;  // inside a block, or on another floor
    auto* bref = prop<doc::Ref>(e, "block");
    const doc::Entity* block = bref ? scene.find(bref->id) : nullptr;
    if (!block) return;
    const double h = num(*block, "height");
    if (!(h > 0)) return;
    const geom2d::Box2& b = boxOf(*block);
    if (b.empty() || b.max.x - b.min.x <= 0 || b.max.y - b.min.y <= 0) return;
    const auto* base = prop<doc::Point>(*block, "base");
    const auto* pos = prop<doc::Point>(e, "position");
    const geom2d::Affine t = geom2d::Affine::translate(-(base ? doc::vec(*base) : Vec2{}))
                                 .then(geom2d::Affine::scale(num(e, "scale_x", 1), num(e, "scale_y", 1)))
                                 .then(geom2d::Affine::rotate(num(e, "rotation") * doc::kDegToRad))
                                 .then(geom2d::Affine::translate(pos ? doc::vec(*pos) : Vec2{}));
    Furniture f;
    f.id = e.id;
    if (auto* layer = prop<doc::Ref>(e, "layer")) f.layer = layer->id;
    f.height = h;
    f.footprint = {t.apply(b.min), t.apply({b.max.x, b.min.y}), t.apply(b.max), t.apply({b.min.x, b.max.y})};
    const bool mirrored = area(f.footprint) < 0;
    if (mirrored) std::reverse(f.footprint.begin(), f.footprint.end());
    const auto* source = prop<std::string>(*block, "source");
    if (source) f.solids = furnitureSolids(*source, b, h);
    for (Solid& s : f.solids) {
      for (Ring* r : {&s.ring, &s.hole}) {
        for (Vec2& p : *r) p = t.apply(p);
        if (mirrored) std::reverse(r->begin(), r->end());
      }
    }
    if (f.solids.empty()) f.solids.push_back({f.footprint, {}, 0, h, Surface::Furniture});
    out.push_back(std::move(f));
  });
  std::sort(out.begin(), out.end(), [](const Furniture& a, const Furniture& b) { return a.id < b.id; });
  return out;
}

Model3D model3d(const Input& in, const Plan& plan, const std::vector<Furniture>& furniture, double slabThickness,
                const Hidden& hidden) {
  Model3D out;
  // Walls, grouped by height: each group's outlines (and the junctions whose tallest wall is in
  // it) united, less the openings in its walls. Heights in whole µm, as the polygons.
  std::map<long long, std::pair<std::vector<Ring>, std::vector<Ring>>> byHeight;
  auto key = [](double h) { return std::llround(h * 1000); };
  std::map<EntityId, size_t> wallIndex;
  for (size_t k = 0; k < in.walls.size() && k < plan.walls.size(); ++k) {
    if (hidden.count(in.walls[k].layer)) continue;
    wallIndex[in.walls[k].id] = k;
    if (in.walls[k].height > 0 && plan.walls[k].outline.size() >= 3) {
      byHeight[key(in.walls[k].height)].first.push_back(plan.walls[k].outline);
    }
  }
  for (const Junction& j : plan.junctions) {
    double h = 0;
    for (size_t k : j.walls) {
      if (k < in.walls.size() && !hidden.count(in.walls[k].layer)) h = std::max(h, in.walls[k].height);
    }
    if (h > 0 && j.ring.size() >= 3) byHeight[key(h)].first.push_back(j.ring);
  }
  for (size_t k = 0; k < in.openings.size() && k < plan.openings.size(); ++k) {
    const OpeningGeometry& og = plan.openings[k];
    auto w = wallIndex.find(og.wall);
    if (!og.fits || w == wallIndex.end()) continue;
    byHeight[key(in.walls[w->second].height)].second.push_back(og.cut);
  }
  Builder walls{out.parts[int(Surface::Wall)]};
  for (const auto& [h, group] : byHeight) {
    for (const Region& r : difference(group.first, group.second)) walls.prism(r, 0, double(h) / 1000);
  }
  for (size_t k = 0; k < in.openings.size() && k < plan.openings.size(); ++k) {
    const OpeningGeometry& og = plan.openings[k];
    auto w = wallIndex.find(og.wall);
    if (!og.fits || w == wallIndex.end()) continue;
    opening3d(out, in.openings[k], og, in.walls[w->second], plan.walls[w->second], hidden.count(in.openings[k].layer) > 0);
  }
  // Columns.
  Builder columns{out.parts[int(Surface::Column)]};
  for (size_t k = 0; k < in.columns.size() && k < plan.columns.size(); ++k) {
    if (hidden.count(in.columns[k].layer)) continue;
    Region r;
    r.outer = plan.columns[k];
    if (area(r.outer) < 0) std::reverse(r.outer.begin(), r.outer.end());
    columns.prism(r, 0, in.columns[k].height);
  }
  // The slab under the building's outer boundary.
  if (slabThickness > 0) {
    Builder slab{out.parts[int(Surface::Slab)]};
    for (const Region& r : plan.mass) {
      if (r.level != 0) continue;
      Region outer;
      outer.outer = r.outer;
      slab.prism(outer, -slabThickness, 0);
    }
  }
  for (const Furniture& f : furniture) {
    if (hidden.count(f.layer)) continue;
    for (const Solid& s : f.solids) {
      Region r;
      r.outer = s.ring;
      if (!s.hole.empty()) r.holes.push_back(s.hole);
      Builder{out.parts[int(s.surface)]}.prism(r, s.bottom, s.top);
    }
  }
  for (auto& m : out.parts) bounds(m);
  return out;
}

namespace {

constexpr double kWaist = 150;     // of a stair's slab, under its steps
constexpr double kUnderRoof = 230; // the walls that fill up to a roof

void stair3d(Builder& b, const StairGeometry& g) {
  for (const Step& s : g.steps) {
    Region r;
    r.outer = s.ring;
    if (s.landing) {
      b.prism(r, std::max(0.0, s.top - kWaist - g.rise), s.top);
      continue;
    }
    // The underside climbs with the stair; where that is below the floor, the step is solid.
    const double tan = g.rise / std::max(g.going, 1.0), waist = kWaist * std::sqrt(1 + tan * tan);
    const Vec2 front = s.ring.front();
    Plane low{s.top - g.rise - waist, s.ahead * tan};
    low.z0 -= dot(low.slope, front);
    double least = HUGE_VAL;
    for (Vec2 p : s.ring) least = std::min(least, low.at(p));
    if (least < 0) low = {};
    b.between(r, low, {s.top, {}});
  }
}

}  // namespace

Model3D model3d(const Floor& f, const std::vector<Furniture>& furniture, const Hidden& hidden) {
  Model3D out = model3d(f.in, f.plan, furniture, 0, hidden);
  Builder slab{out.parts[int(Surface::Slab)]}, stairs{out.parts[int(Surface::Stair)]}, beams{out.parts[int(Surface::Beam)]},
      roof{out.parts[int(Surface::Roof)]}, walls{out.parts[int(Surface::Wall)]};
  for (const Region& r : f.slab) slab.prism(r, -f.storey.slab, 0);
  for (const Slab& s : f.in.slabs) {
    if (s.opening || hidden.count(s.layer)) continue;
    for (const Region& r : difference({s.outline}, f.wells)) slab.prism(r, s.top - s.thickness, s.top);
  }
  for (const StairGeometry& g : f.stairs) {
    if (!hidden.count(g.layer)) stair3d(stairs, g);
  }
  for (const Beam& b : f.in.beams) {
    if (hidden.count(b.layer)) continue;
    const Vec2 u = geom2d::unit(b.end - b.start);
    const double top = f.in.ceiling - b.drop;
    beams.box(b.start - perp(u) * (b.width / 2), u, geom2d::dist(b.start, b.end), b.width, std::max(0.0, top - b.depth), top);
  }
  for (const RoofGeometry& g : f.roofs) {
    if (hidden.count(g.layer)) continue;  // and the walls that fill up to it
    std::vector<Ring> band;
    for (const Ring& w : g.walls) {
      std::vector<Ring> inner;
      for (const Region& r : offset({w}, -kUnderRoof)) inner.push_back(r.outer);
      for (const Region& r : difference({w}, inner)) {
        band.push_back(r.outer);
        for (const Ring& h : r.holes) band.push_back(h);
      }
    }
    for (const RoofFace& face : g.faces) {
      Region r;
      r.outer = face.ring;
      Plane high = face.under;
      high.z0 += g.thickness;
      roof.between(r, face.under, high);
      if (face.under.slope == Vec2{0, 0}) continue;
      const Plane base{std::min(g.base, f.in.ceiling), {}};
      for (const Region& w : intersection(band, {face.ring})) walls.between(w, base, face.under);
    }
  }
  for (auto& m : out.parts) bounds(m);
  return out;
}

void append(Model3D& to, const Model3D& add, double up) {
  for (int k = 0; k < kSurfaceCount; ++k) {
    geom::Mesh& t = to.parts[k];
    const geom::Mesh& a = add.parts[k];
    const uint32_t first = uint32_t(t.positions.size() / 3);
    const auto raised = [&](std::vector<float>& into, const std::vector<float>& from) {
      into.reserve(into.size() + from.size());
      for (size_t i = 0; i < from.size(); ++i) into.push_back(i % 3 == 2 ? float(from[i] + up) : from[i]);
    };
    raised(t.positions, a.positions);
    raised(t.edgePositions, a.edgePositions);
    t.normals.insert(t.normals.end(), a.normals.begin(), a.normals.end());
    for (uint32_t i : a.indices) t.indices.push_back(first + i);
    bounds(t);
  }
}

}  // namespace aiocad::plan
