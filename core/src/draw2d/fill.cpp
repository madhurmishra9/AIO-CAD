// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/fill.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <clipper2/clipper.h>
#include <mapbox/earcut.hpp>

namespace aiocad::draw2d {

namespace C = Clipper2Lib;
using geom2d::Vec2;

namespace {

C::Path64 toC(const Stroke& s, double scale) {
  C::Path64 p;
  p.reserve(s.size());
  for (Vec2 v : s) p.emplace_back(std::llround(v.x * scale), std::llround(v.y * scale));
  return p;
}
Stroke fromC(const C::Path64& p, double scale) {
  Stroke s;
  s.reserve(p.size());
  for (const auto& v : p) s.push_back({double(v.x) / scale, double(v.y) / scale});
  return s;
}

double ringArea(const Stroke& r) {
  double a = 0;
  for (size_t i = 0, n = r.size(); i < n; ++i) a += geom2d::cross(r[i], r[(i + 1) % n]);
  return a / 2;
}

void collect(const C::PolyPath64& node, double scale, std::vector<Polygon>& out) {
  for (const auto& child : node) {
    Polygon p{fromC(child->Polygon(), scale)};
    for (const auto& hole : *child) {
      p.push_back(fromC(hole->Polygon(), scale));
      collect(*hole, scale, out);
    }
    out.push_back(std::move(p));
  }
}

std::vector<Polygon> solve(const C::Paths64& paths, C::FillRule rule, double scale) {
  C::PolyTree64 tree;
  C::Clipper64 c;
  c.AddSubject(paths);
  c.Execute(C::ClipType::Union, rule, tree);
  std::vector<Polygon> out;
  collect(tree, scale, out);
  return out;
}

// Coordinates must fit Clipper2's range after scaling; drawings are far smaller.
double scaleFor(double resolution) { return 1.0 / std::max(resolution, 1e-9); }

}  // namespace

std::vector<Polygon> fillPolygons(const std::vector<Stroke>& loops, double resolution) {
  const double scale = scaleFor(resolution);
  C::Paths64 paths;
  for (const auto& l : loops) {
    if (l.size() >= 3) paths.push_back(toC(l, scale));
  }
  return solve(paths, C::FillRule::EvenOdd, scale);
}

std::vector<Polygon> unitePolygons(const std::vector<Polygon>& polys, double resolution) {
  // Each polygon's holes run opposite to its outer ring, so non-zero fills each once.
  const double scale = scaleFor(resolution);
  C::Paths64 paths;
  for (const auto& p : polys) {
    for (size_t k = 0; k < p.size(); ++k) {
      if (p[k].size() < 3) continue;
      C::Path64 path = toC(p[k], scale);
      const bool ccw = C::Area(path) > 0;
      if (ccw != (k == 0)) std::reverse(path.begin(), path.end());
      paths.push_back(std::move(path));
    }
  }
  return solve(paths, C::FillRule::NonZero, scale);
}

std::vector<Polygon> woundPolygons(const std::vector<Stroke>& loops, double resolution) {
  const double scale = scaleFor(resolution);
  C::Paths64 paths;
  for (const auto& l : loops) {
    if (l.size() >= 3) paths.push_back(toC(l, scale));
  }
  return solve(paths, C::FillRule::NonZero, scale);
}

std::vector<Polygon> widePolygons(const std::vector<Stroke>& lines, bool closed, double width) {
  if (!(width > 0)) return {};
  const double scale = scaleFor(std::min(1e-3, width / 1000));
  C::Paths64 paths;
  for (const auto& l : lines) {
    auto p = toC(l, scale);
    if (closed && p.size() > 1 && p.front() == p.back()) p.pop_back();
    if (p.size() > 1) paths.push_back(std::move(p));
  }
  const auto areas = C::InflatePaths(paths, width / 2 * scale, C::JoinType::Miter,
                                     closed ? C::EndType::Joined : C::EndType::Butt, 4.0);
  return solve(areas, C::FillRule::NonZero, scale);
}

double area(const Polygon& p) {
  double a = 0;
  for (size_t k = 0; k < p.size(); ++k) a += (k == 0 ? 1 : -1) * std::abs(ringArea(p[k]));
  return a;
}

bool contains(const Polygon& p, Vec2 q) {
  bool in = false;
  for (const auto& r : p) {
    for (size_t i = 0, n = r.size(), j = n - 1; i < n; j = i++) {
      const Vec2 a = r[i], b = r[j];
      if ((a.y > q.y) != (b.y > q.y) && q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
  }
  return in;
}

std::vector<PatternFamily> parsePatternLines(const std::vector<double>& v) {
  std::vector<PatternFamily> out;
  size_t i = 0;
  while (i + 6 <= v.size()) {
    PatternFamily f;
    f.angle = v[i];
    f.base = {v[i + 1], v[i + 2]};
    f.offset = {v[i + 3], v[i + 4]};
    const double n = v[i + 5];
    if (!(n >= 0) || n != std::floor(n) || i + 6 + size_t(n) > v.size()) break;
    f.dashes.assign(v.begin() + long(i + 6), v.begin() + long(i + 6 + size_t(n)));
    i += 6 + size_t(n);
    out.push_back(std::move(f));
  }
  return out;
}

bool patternStrokes(const std::vector<Polygon>& area, const std::vector<PatternFamily>& families, size_t maxSegments,
                    std::vector<Stroke>& out) {
  geom2d::Box2 box;
  for (const auto& p : area) {
    for (const auto& r : p) {
      for (Vec2 q : r) box.add(q);
    }
  }
  if (box.empty() || families.empty()) return true;
  // Clip at 1 µm.
  constexpr double scale = 1000.0;
  C::Paths64 clip;
  for (const auto& p : area) {
    for (const auto& r : p) clip.push_back(toC(r, scale));
  }
  const Vec2 corners[4] = {box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}};
  size_t segments = 0;
  std::vector<Stroke> result;
  for (const PatternFamily& f : families) {
    const double a = f.angle * geom2d::kPi / 180;
    const Vec2 d{std::cos(a), std::sin(a)}, n = geom2d::perp(d);
    const double spacing = geom2d::dot(f.offset, n);  // between neighbouring lines
    if (!(std::abs(spacing) > 1e-9)) continue;
    double s0 = HUGE_VAL, s1 = -HUGE_VAL, t0 = HUGE_VAL, t1 = -HUGE_VAL;
    for (Vec2 c : corners) {
      s0 = std::min(s0, geom2d::dot(c - f.base, n));
      s1 = std::max(s1, geom2d::dot(c - f.base, n));
      t0 = std::min(t0, geom2d::dot(c - f.base, d));
      t1 = std::max(t1, geom2d::dot(c - f.base, d));
    }
    double k0 = std::ceil(std::min(s0 / spacing, s1 / spacing)), k1 = std::floor(std::max(s0 / spacing, s1 / spacing));
    if (k1 - k0 + 1 > double(maxSegments)) return false;
    // Whole lines across the box, clipped to the area.
    C::Paths64 lines;
    std::vector<double> ks;
    for (double k = k0; k <= k1; ++k) {
      const Vec2 o = f.base + f.offset * k;  // this line's pattern origin
      const double along = geom2d::dot(o - f.base, d);
      lines.push_back(toC({o + d * (t0 - along - 1), o + d * (t1 - along + 1)}, scale));
      ks.push_back(k);
    }
    C::Clipper64 c;
    c.AddOpenSubject(lines);
    c.AddClip(clip);
    C::Paths64 closed, open;
    c.Execute(C::ClipType::Intersection, C::FillRule::EvenOdd, closed, open);
    double period = 0;
    for (double x : f.dashes) period += x == 0 ? 0 : std::abs(x);
    for (const auto& piece : open) {
      if (piece.size() < 2) continue;
      Vec2 p = fromC({piece.front()}, scale)[0], q = fromC({piece.back()}, scale)[0];
      // Which line: the one through the piece, by its offset across.
      const double k = std::round(geom2d::dot(p - f.base, n) / spacing);
      const Vec2 o = f.base + f.offset * k;
      double u0 = geom2d::dot(p - o, d), u1 = geom2d::dot(q - o, d);
      if (u0 > u1) std::swap(u0, u1), std::swap(p, q);
      if (f.dashes.empty() || period <= 0) {
        if (++segments > maxSegments) return false;
        result.push_back({p, q});
        continue;
      }
      // Dashes from the line's origin: start at the period containing u0.
      double u = std::floor(u0 / period) * period;
      if ((u1 - u) / period * double(f.dashes.size()) > double(maxSegments)) return false;
      while (u < u1) {
        for (double x : f.dashes) {
          const double len = std::abs(x);
          if (x > 0) {
            const double a0 = std::max(u, u0), a1 = std::min(u + len, u1);
            if (a1 > a0) {
              if (++segments > maxSegments) return false;
              result.push_back({o + d * a0, o + d * a1});
            }
          } else if (x == 0 && u >= u0 && u <= u1) {
            if (++segments > maxSegments) return false;
            result.push_back({o + d * u});
          }
          u += len;
          if (u >= u1) break;
        }
      }
    }
  }
  for (auto& s : result) out.push_back(std::move(s));
  return true;
}

void FillMesh::append(const Polygon& p) {
  if (p.empty() || p[0].size() < 3) return;
  using Pt = std::array<double, 2>;
  std::vector<std::vector<Pt>> rings;
  rings.reserve(p.size());
  for (const auto& r : p) {
    std::vector<Pt> ring;
    ring.reserve(r.size());
    for (Vec2 v : r) ring.push_back({v.x - origin.x, v.y - origin.y});
    rings.push_back(std::move(ring));
  }
  const std::vector<uint32_t> tri = mapbox::earcut<uint32_t>(rings);
  const auto base = static_cast<uint32_t>(xy.size() / 2);
  for (const auto& r : rings) {
    for (const Pt& v : r) {
      xy.push_back(float(v[0]));
      xy.push_back(float(v[1]));
    }
  }
  for (uint32_t i : tri) indices.push_back(base + i);
  for (Vec2 v : p[0]) bounds.add(v);
}

}  // namespace aiocad::draw2d
