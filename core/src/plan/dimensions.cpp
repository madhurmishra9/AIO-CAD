// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/dimensions.h"

#include <algorithm>
#include <cmath>

namespace aiocad::plan {

using geom2d::dot;

namespace {

constexpr double kOn = 1.0;  // a face or corner within this of a side is on it (mm)


struct Side {
  Vec2 along;    // the direction measured
  Vec2 out;      // outward from the building
  double line;   // the side's coordinate along `out`
  double rotation;
};

doc::Entity linear(Vec2 a, Vec2 b, Vec2 onLine, double rotation, EntityId layer) {
  doc::Entity e;
  e.type = "dimension";
  e.props["kind"] = std::string("linear");
  e.props["points"] = doc::Points{{a.x, a.y, 0}, {b.x, b.y, 0}, {onLine.x, onLine.y, 0}};
  e.props["rotation"] = rotation;
  e.props["text"] = std::string();
  e.props["layer"] = doc::Ref{layer};
  e.props["colour"] = doc::Colour{0};
  e.props["linetype"] = std::string();
  e.props["lineweight"] = int64_t(-1);
  return e;
}

}  // namespace

draw2d::DimStyle planDimStyle(const doc::Entity* document) {
  draw2d::DimStyle s = draw2d::DimStyle::of(document);
  if (s.textHeight < 50) {
    s.textHeight *= 100;
    s.arrow *= 100;
    s.extOffset *= 100;
    s.extBeyond *= 100;
    s.textGap *= 100;
  }
  return s;
}

std::vector<doc::Entity> autoDimensions(const Input& in, const Plan& plan, double textHeight) {
  std::vector<doc::Entity> out;
  if (in.walls.empty() || plan.mass.empty()) return out;
  geom2d::Box2 box;
  for (const Region& r : plan.mass) {
    for (Vec2 p : r.outer) box.add(p);
  }
  if (box.empty()) return out;
  const EntityId layer = in.walls.front().layer;
  double thickest = 0;
  for (const Wall& w : in.walls) thickest = std::max(thickest, w.thickness);

  const Side sides[] = {
      {{1, 0}, {0, -1}, -box.min.y, 0},  // bottom
      {{1, 0}, {0, 1}, box.max.y, 0},    // top
      {{0, 1}, {-1, 0}, -box.min.x, 90},  // left
      {{0, 1}, {1, 0}, box.max.x, 90},   // right
  };
  const double first = 4 * textHeight, step = 2.5 * textHeight;

  for (const Side& s : sides) {
    const double lo = s.along.x != 0 ? box.min.x : box.min.y, hi = s.along.x != 0 ? box.max.x : box.max.y;
    std::vector<double> ts{lo, hi};
    for (size_t k = 0; k < plan.walls.size() && k < in.walls.size(); ++k) {
      const WallGeometry& g = plan.walls[k];
      const Wall& w = in.walls[k];
      if (g.length <= 0) continue;
      const bool parallel = std::abs(dot(g.u, s.out)) < 1e-6;
      const bool across = std::abs(dot(g.u, s.along)) < 1e-6;
      if (parallel) {
        // A wall along this side: the corners of its outline on the side, and its openings.
        bool onSide = false;
        for (Vec2 p : g.outline) {
          if (std::abs(dot(p, s.out) - s.line) <= kOn) {
            ts.push_back(dot(p, s.along));
            onSide = true;
          }
        }
        if (!onSide) continue;
        for (const OpeningGeometry& o : plan.openings) {
          if (o.wall != w.id || !o.fits) continue;
          ts.push_back(dot(w.start + g.u * o.from, s.along));
          ts.push_back(dot(w.start + g.u * o.to, s.along));
        }
      } else if (across) {
        // A wall meeting this side from inside: its faces.
        const double reach = std::max(dot(w.start, s.out), dot(w.end, s.out));
        if (s.line - reach > thickest + kOn) continue;
        ts.push_back(dot(w.start + g.n * g.left, s.along));
        ts.push_back(dot(w.start + g.n * g.right, s.along));
      }
    }
    std::sort(ts.begin(), ts.end());
    std::vector<double> chain;
    for (double t : ts) {
      if (t < lo - kOn || t > hi + kOn) continue;
      if (chain.empty() || t - chain.back() > kOn) chain.push_back(std::clamp(t, lo, hi));
    }
    auto at = [&](double t) { return s.along * t + s.out * s.line; };
    auto line = [&](double gap) { return s.out * (s.line + gap); };
    if (chain.size() > 2) {
      for (size_t i = 0; i + 1 < chain.size(); ++i) {
        out.push_back(linear(at(chain[i]), at(chain[i + 1]), line(first), s.rotation, layer));
      }
      out.push_back(linear(at(lo), at(hi), line(first + step), s.rotation, layer));
    } else {
      out.push_back(linear(at(lo), at(hi), line(first), s.rotation, layer));
    }
  }
  return out;
}

}  // namespace aiocad::plan
