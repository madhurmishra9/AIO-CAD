// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

#include <mapbox/earcut.hpp>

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

void opening3d(Model3D& out, const Opening& o, const OpeningGeometry& og, const Wall& w, const WallGeometry& g) {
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
  if (o.kind == "opening" || head - sill <= 0) return;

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
  }
  return 0xFFFFFFFF;
}

std::vector<Furniture> furnitureOf(const draw2d::Scene& scene) {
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
    if (owner && owner->id != doc::kNoEntity) return;  // inside a block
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
    f.height = h;
    f.footprint = {t.apply(b.min), t.apply({b.max.x, b.min.y}), t.apply(b.max), t.apply({b.min.x, b.max.y})};
    if (area(f.footprint) < 0) std::reverse(f.footprint.begin(), f.footprint.end());
    out.push_back(std::move(f));
  });
  std::sort(out.begin(), out.end(), [](const Furniture& a, const Furniture& b) { return a.id < b.id; });
  return out;
}

Model3D model3d(const Input& in, const Plan& plan, const std::vector<Furniture>& furniture, double slabThickness) {
  Model3D out;
  // Walls, grouped by height: each group's outlines (and the junctions whose tallest wall is in
  // it) united, less the openings in its walls. Heights in whole µm, as the polygons.
  std::map<long long, std::pair<std::vector<Ring>, std::vector<Ring>>> byHeight;
  auto key = [](double h) { return std::llround(h * 1000); };
  std::map<EntityId, size_t> wallIndex;
  for (size_t k = 0; k < in.walls.size() && k < plan.walls.size(); ++k) {
    wallIndex[in.walls[k].id] = k;
    if (in.walls[k].height > 0 && plan.walls[k].outline.size() >= 3) {
      byHeight[key(in.walls[k].height)].first.push_back(plan.walls[k].outline);
    }
  }
  for (const Junction& j : plan.junctions) {
    double h = 0;
    for (size_t k : j.walls) {
      if (k < in.walls.size()) h = std::max(h, in.walls[k].height);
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
    opening3d(out, in.openings[k], og, in.walls[w->second], plan.walls[w->second]);
  }
  // Columns.
  Builder columns{out.parts[int(Surface::Column)]};
  for (size_t k = 0; k < in.columns.size() && k < plan.columns.size(); ++k) {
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
  Builder furn{out.parts[int(Surface::Furniture)]};
  for (const Furniture& f : furniture) {
    Region r;
    r.outer = f.footprint;
    furn.prism(r, 0, f.height);
  }
  for (auto& m : out.parts) bounds(m);
  return out;
}

}  // namespace aiocad::plan
