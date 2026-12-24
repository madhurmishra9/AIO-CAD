// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/measure.h"

#include <algorithm>
#include <cmath>

#include "document/geometry.h"

namespace aiocad::doc {

using geom2d::Vec2;

namespace {

Vec2 at(const Points& p, size_t i) { return {p[i].x, p[i].y}; }
PointW pw(Vec2 v) { return {v.x, v.y, 0}; }

const std::string& kindOfDimension(const Entity& e) { return std::get<std::string>(e.props.at("kind")); }
double rotationOf(const Entity& e) { return std::get<double>(e.props.at("rotation")) * kDegToRad; }

// Where a dimension line at p2 goes when the measured points move from a0, b0 to a1, b1: the same
// distance off the measured line, and the same way along it.
Vec2 carried(Vec2 p2, Vec2 a0, Vec2 b0, Vec2 u0, Vec2 a1, Vec2 b1, Vec2 u1) {
  const Vec2 off = p2 - (a0 + b0) / 2;
  const double len0 = geom2d::dist(a0, b0), len1 = geom2d::dist(a1, b1);
  const double along = len0 > 0 ? geom2d::dot(off, u0) * len1 / len0 : 0;
  return (a1 + b1) / 2 + u1 * along + geom2d::perp(u1) * geom2d::dot(off, geom2d::perp(u0));
}

}  // namespace

bool angularSector(const Points& p, double* start, double* sweep, bool* fromP1) {
  if (p.size() != 4) return false;
  const Vec2 v = at(p, 0);
  if (geom2d::norm(at(p, 1) - v) == 0 || geom2d::norm(at(p, 2) - v) == 0) return false;
  const double a1 = geom2d::angleOf(at(p, 1) - v), a2 = geom2d::angleOf(at(p, 2) - v);
  const double a3 = geom2d::norm(at(p, 3) - v) > 0 ? geom2d::angleOf(at(p, 3) - v) : a1;
  const double s = geom2d::sweep(a1, a2);
  const bool first = geom2d::sweep(a1, a3) <= s;
  *start = first ? a1 : a2;
  *sweep = first ? s : geom2d::sweep(a2, a1);
  if (fromP1) *fromP1 = first;
  return true;
}

double measure(const Entity& e) {
  const Points& p = std::get<Points>(e.props.at("points"));
  const std::string& kind = kindOfDimension(e);
  if (kind == "angular") {
    double start = 0, sweep = 0;
    return angularSector(p, &start, &sweep) ? sweep / kDegToRad : NAN;
  }
  if (p.size() < 2) return NAN;
  const Vec2 d = at(p, 1) - at(p, 0);
  if (kind == "linear" || kind == "ordinate") return std::abs(geom2d::dot(d, geom2d::polar(rotationOf(e))));
  return geom2d::norm(d);  // aligned, radial (centre to circle), diameter (end to end)
}

std::optional<Points> followedPoints(const Entity& e, const FindEntity& find) {
  const Anchors& as = std::get<Anchors>(e.props.at("anchors"));
  std::vector<Measured> on;
  for (const auto& a : as) {
    const Entity* t = find(a.id);
    const auto part = parsePart(a.part);
    if (!t || !part) return std::nullopt;
    on.push_back({anchorPoint(*t, *part), anchorCurve(*t, *part)});
  }
  return followedPoints(e, on);
}

std::optional<Points> followedPoints(const Entity& e, const std::vector<Measured>& as) {
  const Points& old = std::get<Points>(e.props.at("points"));
  if (as.empty()) return std::nullopt;
  for (const Measured& m : as) {
    if (!m.point && !m.curve) return std::nullopt;
  }
  const auto line = [&](size_t i) -> const geom2d::Line* {
    return i < as.size() && as[i].curve ? std::get_if<geom2d::Line>(&*as[i].curve) : nullptr;
  };
  const std::string& kind = kindOfDimension(e);

  if (kind == "linear" || kind == "aligned") {
    if (old.size() != 3) return std::nullopt;
    Vec2 a, b;
    if (as.size() == 1) {
      if (!line(0)) return std::nullopt;
      a = line(0)->a, b = line(0)->b;
    } else if (as[0].point && as[1].point) {
      a = *as[0].point, b = *as[1].point;
    } else if ((as[0].point && line(1)) || (line(0) && as[1].point)) {
      const size_t p = as[0].point ? 0 : 1;
      const geom2d::Line& l = *line(1 - p);
      const Vec2 u = geom2d::unit(l.b - l.a), q = *as[p].point, foot = l.a + u * geom2d::dot(q - l.a, u);
      a = p == 0 ? q : foot, b = p == 0 ? foot : q;
    } else if (line(0) && line(1)) {
      // Between two lines: from the end of each that is nearer the dimension line, or straight across.
      const Vec2 dir = kind == "linear" ? geom2d::polar(rotationOf(e)) : geom2d::perp(geom2d::unit(line(0)->b - line(0)->a));
      const Vec2 n = geom2d::perp(dir), to = at(old, 2);
      const auto closer = [&](const geom2d::Line& l) {
        return std::abs(geom2d::dot(l.a - to, n)) <= std::abs(geom2d::dot(l.b - to, n)) ? l.a : l.b;
      };
      a = closer(*line(0)), b = closer(*line(1));
      if (kind == "aligned") {
        const Vec2 u = geom2d::unit(line(1)->b - line(1)->a);
        if (std::abs(geom2d::cross(u, n)) > 1e-6) return std::nullopt;  // not parallel: no one distance
        b = line(1)->a + u * geom2d::dot(a - line(1)->a, u);
      }
    } else {
      return std::nullopt;
    }
    if (a == b) return std::nullopt;
    const Vec2 a0 = at(old, 0), b0 = at(old, 1);
    if (a == a0 && b == b0) return old;
    const bool linear = kind == "linear";
    const Vec2 u1 = linear ? geom2d::polar(rotationOf(e)) : geom2d::unit(b - a);
    const Vec2 u0 = linear ? u1 : geom2d::unit(b0 - a0);
    return Points{pw(a), pw(b), pw(carried(at(old, 2), a0, b0, u0, a, b, u1))};
  }

  if (kind == "angular") {
    double start = 0, sweep = 0;
    bool fromP1 = true;
    if (as.size() != 2 || !line(0) || !line(1) || !angularSector(old, &start, &sweep, &fromP1)) return std::nullopt;
    const Vec2 v0 = at(old, 0);
    // Which way each leg runs along its line, as before.
    Vec2 d[2];
    for (size_t i = 0; i < 2; ++i) {
      d[i] = geom2d::unit(line(i)->b - line(i)->a);
      if (geom2d::dot(at(old, i + 1) - v0, d[i]) < 0) d[i] = -d[i];
    }
    Vec2 v;
    const double x = geom2d::cross(d[0], d[1]);
    if (std::abs(x) > 1e-9) {
      v = line(0)->a + d[0] * (geom2d::cross(line(1)->a - line(0)->a, d[1]) / x);
    } else {
      // Parallel legs meet nowhere: measure from the first line's end nearest to where it was.
      v = geom2d::dist(line(0)->a, v0) <= geom2d::dist(line(0)->b, v0) ? line(0)->a : line(0)->b;
    }
    // The leg points: the far end of each line, or a point on the leg if the line lies behind it.
    Vec2 legs[2];
    for (size_t i = 0; i < 2; ++i) {
      const double reach = std::max(geom2d::dot(line(i)->a - v, d[i]), geom2d::dot(line(i)->b - v, d[i]));
      legs[i] = v + d[i] * (reach > 1e-9 ? reach : geom2d::dist(line(i)->a, line(i)->b));
    }
    const double r = geom2d::dist(at(old, 3), v0);
    const double part = geom2d::sweep(start, geom2d::angleOf(at(old, 3) - v0)) / sweep;
    const double a0 = geom2d::angleOf(d[fromP1 ? 0 : 1]);
    const double s1 = geom2d::sweep(a0, geom2d::angleOf(d[fromP1 ? 1 : 0]));
    const double f = r > 0 && part > 0 && part < 1 ? part : 0.5;
    return Points{pw(v), pw(legs[0]), pw(legs[1]), pw(v + geom2d::polar(a0 + s1 * f, r > 0 ? r : 10))};
  }

  if (kind == "ordinate") {
    // The text keeps its place beside the point.
    if (old.size() != 3 || as.size() != 2 || !as[0].point || !as[1].point) return std::nullopt;
    return Points{pw(*as[0].point), pw(*as[1].point), pw(at(old, 2) + (*as[1].point - at(old, 1)))};
  }

  // Radial and diameter: the text keeps its direction from the centre, and its distance beyond the
  // circle (or its share of the radius, inside).
  if (old.size() != 3 || !as[0].curve) return std::nullopt;
  Vec2 c;
  double r = 0;
  if (const auto* k = std::get_if<geom2d::Circle>(&*as[0].curve)) c = k->c, r = k->r;
  if (const auto* k = std::get_if<geom2d::Arc>(&*as[0].curve)) c = k->c, r = k->r;
  if (!(r > 0)) return std::nullopt;
  const bool radial = kind == "radial";
  const Vec2 c0 = radial ? at(old, 0) : (at(old, 0) + at(old, 1)) / 2;
  const double r0 = radial ? geom2d::dist(at(old, 0), at(old, 1)) : geom2d::dist(at(old, 0), at(old, 1)) / 2;
  Vec2 dir = geom2d::unit(at(old, 2) - c0);
  if (dir == Vec2{}) dir = geom2d::unit(at(old, 1) - at(old, 0));
  const double t0 = geom2d::dist(at(old, 2), c0);
  const double t = t0 > r0 ? r + (t0 - r0) : (r0 > 0 ? t0 * r / r0 : 0);
  const Vec2 rim = dir * r;
  return Points{pw(radial ? c : c - rim), pw(c + rim), pw(c + dir * t)};
}

}  // namespace aiocad::doc
