// SPDX-License-Identifier: GPL-3.0-or-later
#include "sheet/attach.h"

#include <algorithm>
#include <cmath>

#include "document/measure.h"

namespace aiocad::sheet {

using geom2d::Vec2;

namespace {

Vec2 closest(const Target& t, Vec2 to) {
  if (t.kind == Target::Point) return t.a;
  if (t.kind == Target::Circle) {
    const Vec2 u = geom2d::unit(to - t.a);
    return t.a + (u == Vec2{} ? Vec2{1, 0} : u) * t.radius;
  }
  const Vec2 d = t.b - t.a;
  const double l = geom2d::dot(d, d);
  return l > 0 ? t.a + d * std::clamp(geom2d::dot(to - t.a, d) / l, 0.0, 1.0) : t.a;
}

doc::Points dimensionPoints(doc::Points p, Vec2 a, Vec2 b) {
  p[0] = {a.x, a.y, 0}, p[1] = {b.x, b.y, 0};
  return p;
}

}  // namespace

std::optional<doc::Points> attachedPoints(const doc::Entity& e, const std::vector<std::optional<Target>>& on) {
  const doc::Points& p = std::get<doc::Points>(e.props.at("points"));
  if (on.empty() || p.size() < 2 || std::any_of(on.begin(), on.end(), [](const auto& t) { return !t; })) return std::nullopt;
  const auto at = [&](size_t i) { return Vec2{p[i].x, p[i].y}; };
  const auto pw = [](Vec2 v) { return doc::PointW{v.x, v.y, 0}; };
  const Target& first = *on[0];
  if (e.type == "leader") {
    // At a point: there. On a line or a circle: as near to its text as before.
    doc::Points out = p;
    out[0] = pw(closest(first, first.kind == Target::Circle ? at(1) : at(0)));
    return geom2d::dist({out[0].x, out[0].y}, at(1)) > 0 ? std::optional(out) : std::nullopt;
  }
  if (e.type == "centre_mark") {
    if (std::get<std::string>(e.props.at("kind")) == "mark") {
      if (first.kind != Target::Circle) return std::nullopt;
      return doc::Points{pw(first.a), pw(first.a + Vec2{first.radius, 0})};
    }
    Vec2 a = first.a, b = first.b;
    if (on.size() == 1) {
      if (first.kind != Target::Line) return std::nullopt;
    } else if (const Target& other = *on[1]; first.kind == Target::Line && other.kind == Target::Line) {
      // Halfway between the two.
      const bool same = geom2d::dot(first.b - first.a, other.b - other.a) >= 0;
      a = (first.a + (same ? other.a : other.b)) / 2;
      b = (first.b + (same ? other.b : other.a)) / 2;
    } else if (first.kind != Target::Line && other.kind != Target::Line) {
      b = other.a;
    } else {
      return std::nullopt;
    }
    return geom2d::dist(a, b) > 1e-9 ? std::optional(doc::Points{pw(a), pw(b)}) : std::nullopt;
  }
  if (e.type != "dimension") return std::nullopt;

  const std::string& kind = std::get<std::string>(e.props.at("kind"));
  const bool length = kind == "linear" || kind == "aligned";
  if (length && on.size() == 1 && first.kind == Target::Line && first.radius > 0 && p.size() == 3) {
    // A round face from the side: straight across, at the end nearer to the dimension line.
    const Vec2 u = geom2d::unit(first.b - first.a), n = geom2d::perp(u) * first.radius, line = at(2);
    const Vec2 end = std::abs(geom2d::dot(first.a - line, u)) <= std::abs(geom2d::dot(first.b - line, u)) ? first.a : first.b;
    const Vec2 old = (at(0) + at(1)) / 2;
    Vec2 a = end - n, b = end + n;
    if (geom2d::dot(b - a, at(1) - at(0)) < 0) std::swap(a, b);
    doc::Points out = dimensionPoints(p, a, b);
    out[2] = pw(line + (end - old));
    return out;
  }
  if (length && on.size() == 1 && first.kind == Target::Circle && p.size() == 3) {
    // Across a circle, in the dimension's direction.
    const double r = std::get<double>(e.props.at("rotation")) * geom2d::kPi / 180;
    const Vec2 u = kind == "linear" ? geom2d::polar(r) : geom2d::unit(at(1) - at(0));
    doc::Points out = dimensionPoints(p, first.a - u * first.radius, first.a + u * first.radius);
    out[2] = pw(at(2) + first.a - (at(0) + at(1)) / 2);
    return out;
  }
  std::vector<doc::Measured> what;
  for (const auto& t : on) {
    doc::Measured m;
    if (t->kind == Target::Point) m.point = t->a;
    if (t->kind == Target::Line) m.curve = geom2d::Line{t->a, t->b};
    if (t->kind == Target::Circle) m.point = t->a, m.curve = geom2d::Circle{t->a, t->radius};
    what.push_back(std::move(m));
  }
  return doc::followedPoints(e, what);
}

}  // namespace aiocad::sheet
