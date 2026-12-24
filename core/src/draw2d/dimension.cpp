// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/dimension.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "document/document.h"
#include "document/geometry.h"
#include "document/measure.h"
#include "draw2d/drawing.h"

namespace aiocad::draw2d {

using geom2d::Vec2;

namespace {

constexpr double kPi = geom2d::kPi;

double numOr(const doc::Entity* e, const char* name, double fallback) {
  if (!e) return fallback;
  auto it = e->props.find(std::string_view(name));
  if (it == e->props.end()) return fallback;
  if (const double* d = std::get_if<double>(&it->second)) return *d;
  if (const int64_t* i = std::get_if<int64_t>(&it->second)) return static_cast<double>(*i);
  return fallback;
}

std::string strOr(const doc::Entity& e, const char* name, const char* fallback) {
  auto it = e.props.find(std::string_view(name));
  if (it != e.props.end()) {
    if (const std::string* s = std::get_if<std::string>(&it->second)) return *s;
  }
  return fallback;
}

const doc::Points* pointsOf(const doc::Entity& e) {
  auto it = e.props.find(std::string_view("points"));
  return it == e.props.end() ? nullptr : std::get_if<doc::Points>(&it->second);
}

Vec2 at(const doc::Points& p, size_t i) { return {p[i].x, p[i].y}; }

std::string fixed(double v, int precision) {
  precision = std::clamp(precision, 0, 8);
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.*f", precision, v);
  std::string s = buf;
  if (s.find('.') != std::string::npos) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  if (s == "-0") s = "0";
  return s;
}

// Text reads left to right, or bottom to top when vertical.
double readable(double angle) {
  const Vec2 d = geom2d::polar(angle);
  if (d.x < -1e-9 || (std::abs(d.x) <= 1e-9 && d.y < 0)) angle += kPi;
  return angle;
}

class Builder {
 public:
  Builder(const DimStyle& s, double tol, std::vector<doc::Entity>* texts)
      : s_(s), tol_(std::max(tol, 1e-6)), texts_(texts) {}

  void line(Vec2 a, Vec2 b) { out_.push_back({a, b}); }

  // What marks the end of a dimension line at `tip`, pointing along `dir`: a closed filled
  // arrowhead, a slanted stroke, a dot or nothing.
  void arrow(Vec2 tip, Vec2 dir) {
    dir = geom2d::unit(dir);
    if (dir == Vec2{} || !(s_.arrow > 0) || s_.tip == "none") return;
    if (s_.tip == "tick") {
      // Rising to the right as one reads along the line, a little bold.
      const Vec2 along = geom2d::polar(readable(geom2d::angleOf(dir)) + kPi / 4), across = geom2d::perp(along);
      const double half = s_.arrow / 2, thick = s_.arrow / 12;
      const int k = std::clamp(static_cast<int>(std::ceil(thick / (4 * tol_))), 1, 12);
      for (int i = 0; i <= k; ++i) {
        const Vec2 on = tip + across * (thick * (double(i) / k - 0.5));
        out_.push_back({on - along * half, on + along * half});
      }
      return;
    }
    if (s_.tip == "dot") {
      const double r = s_.arrow / 5;
      arc(tip, r, 0, 2 * kPi);
      const int k = std::clamp(static_cast<int>(std::ceil(2 * r / (4 * tol_))), 1, 48);
      for (int i = 1; i < k; ++i) {
        const double y = r * (2.0 * i / k - 1), x = std::sqrt(std::max(0.0, r * r - y * y));
        out_.push_back({tip + Vec2{-x, y}, tip + Vec2{x, y}});
      }
      return;
    }
    const Vec2 n = geom2d::perp(dir) * (s_.arrow / 6);
    const Vec2 base = tip - dir * s_.arrow;
    out_.push_back({tip, base + n, base - n, tip});
    // Fill: strokes from the tip, about a pixel apart (the tolerance is ~1/4 pixel).
    const int k = std::clamp(static_cast<int>(std::ceil(s_.arrow / 3 / (4 * tol_))), 1, 48);
    for (int i = 1; i < k; ++i) out_.push_back({tip, base + n - n * (2.0 * i / k)});
  }

  void arc(Vec2 c, double r, double start, double sweep) {
    if (!(r > 0) || !(sweep > 0)) return;
    const double step = 2 * std::acos(std::clamp(1 - tol_ / r, -1.0, 1.0));
    const int n = std::clamp(static_cast<int>(std::ceil(sweep / std::max(step, 1e-3))), 1, 1024);
    Stroke st;
    for (int i = 0; i <= n; ++i) st.push_back(c + geom2d::polar(start + sweep * i / n, r));
    out_.push_back(std::move(st));
  }

  // An extension line from the measured point p towards the foot d on the dimension line.
  void extension(Vec2 p, Vec2 d) {
    const Vec2 v = d - p;
    const double len = geom2d::norm(v);
    if (len <= s_.extOffset) return;
    const Vec2 e = v / len;
    line(p + e * s_.extOffset, d + e * s_.extBeyond);
  }

  // Text centred on `on`, along `angle`, set off the line by the gap on the side `side`
  // (default: above, in the text's own frame).
  void text(const std::string& t, Vec2 on, double angle, Vec2 side = {}) {
    if (t.empty() || !(s_.textHeight > 0)) return;
    const double a = readable(angle);
    const Vec2 up = geom2d::perp(geom2d::polar(a));
    const bool below = side != Vec2{} && geom2d::dot(up, side) < 0;
    doc::Entity e;
    e.type = "text";
    e.props["height"] = s_.textHeight;
    e.props["rotation"] = a / doc::kDegToRad;
    e.props["text"] = t;
    e.props["multiline"] = false;
    e.props["halign"] = std::string("center");
    e.props["valign"] = std::string(below ? "top" : "bottom");
    e.props["font"] = s_.font;
    e.props["width"] = 0.0;
    const Vec2 off = up * (below ? -s_.textGap : s_.textGap);
    e.props["position"] = doc::Point{on.x + off.x, on.y + off.y};
    if (texts_) {
      texts_->push_back(std::move(e));
      return;
    }
    for (auto& st : textStrokes(e, tol_)) out_.push_back(std::move(st));
  }

  // Text that goes on from the end of a line, along it.
  void beyond(const std::string& t, Vec2 end, Vec2 dir) {
    if (t.empty() || !(s_.textHeight > 0)) return;
    const double a = readable(geom2d::angleOf(dir));
    const bool left = geom2d::dot(geom2d::polar(a), dir) > 0;
    doc::Entity e;
    e.type = "text";
    e.props = {{"height", s_.textHeight}, {"rotation", a / doc::kDegToRad}, {"text", t}, {"multiline", false},
               {"halign", std::string(left ? "left" : "right")}, {"valign", std::string("middle")},
               {"font", s_.font}, {"width", 0.0}};
    const Vec2 on = end + geom2d::unit(dir) * s_.textGap;
    e.props["position"] = doc::Point{on.x, on.y};
    if (texts_) {
      texts_->push_back(std::move(e));
      return;
    }
    for (auto& st : textStrokes(e, tol_)) out_.push_back(std::move(st));
  }

  double widthOf(const std::string& t) const {
    return StrokeFont::named(s_.font).lineWidth(utf32(t)) * s_.textHeight / StrokeFont::kCapHeight;
  }

  std::vector<Stroke> take() { return std::move(out_); }

 private:
  const DimStyle& s_;
  double tol_;
  std::vector<doc::Entity>* texts_;
  std::vector<Stroke> out_;
};

}  // namespace

DimStyle DimStyle::of(const doc::Entity* document, const doc::Entity* style) {
  DimStyle s;
  const doc::Entity* d = style ? style : document;
  s.textHeight = numOr(d, "dim_text_height", s.textHeight);
  s.arrow = numOr(d, "dim_arrow_size", s.arrow);
  s.extOffset = numOr(d, "dim_ext_offset", s.extOffset);
  s.extBeyond = numOr(d, "dim_ext_beyond", s.extBeyond);
  s.textGap = numOr(d, "dim_text_gap", s.textGap);
  s.precision = static_cast<int>(numOr(d, "dim_precision", s.precision));
  s.rounding = numOr(d, "dim_rounding", s.rounding);
  s.factor = numOr(d, "dim_factor", s.factor);
  if (d) s.tip = strOr(*d, "dim_tip", "arrow"), s.suffix = strOr(*d, "dim_suffix", ""), s.font = strOr(*d, "dim_font", "standard");
  if (document) s.units = strOr(*document, "units", "mm");
  return s;
}

double dimensionValue(const doc::Entity& e) {
  return pointsOf(e) && e.props.count("kind") && e.props.count("rotation") ? doc::measure(e) : NAN;
}

std::string formatLength(double mm, const std::string& units, int precision) {
  if (!std::isfinite(mm)) return "?";
  if (units == "cm") return fixed(mm / 10, precision);
  if (units == "m") return fixed(mm / 1000, precision);
  if (units == "in") return fixed(mm / 25.4, precision) + "\"";
  if (units == "ft-in") {
    const double scale = std::pow(10.0, std::clamp(precision, 0, 8));
    const double inches = std::round(std::abs(mm) / 25.4 * scale) / scale;
    const double feet = std::floor(inches / 12 + 1e-12);
    const double rest = std::max(0.0, inches - feet * 12);
    return (mm < 0 ? "-" : "") + fixed(feet, 0) + "'-" + fixed(rest, precision) + "\"";
  }
  return fixed(mm, precision);
}

std::string formatAngle(double degrees, int precision) {
  return std::isfinite(degrees) ? fixed(degrees, precision) + "\u00B0" : "?";
}

double dimTextOffset(double row, bool above, double height) {
  return ((above ? row : row - 1) * kDimTextRow + (above ? 0 : 0.6)) * height;
}

std::string dimensionText(const doc::Entity& e, const DimStyle& s) {
  const std::string kind = strOr(e, "kind", "aligned");
  double v = dimensionValue(e);
  std::string measured;
  if (kind == "angular") {
    measured = formatAngle(v, s.precision);
  } else {
    v *= s.factor;
    if (s.rounding > 0) v = std::round(v / s.rounding) * s.rounding;
    measured = formatLength(v, s.units, s.precision) + s.suffix;
  }
  if (kind == "radial") measured = "R" + measured;
  if (kind == "diameter") measured = "\u00D8" + measured;
  const std::string over = strOr(e, "text", "");
  if (over.empty()) return measured;
  std::string out;
  for (size_t i = 0; i < over.size(); ++i) {
    if (over.compare(i, 2, "<>") == 0) {
      out += measured;
      ++i;
    } else {
      out += over[i];
    }
  }
  return out;
}

std::vector<Stroke> dimensionStrokes(const doc::Entity& e, const DimStyle& s, double tolerance,
                                     std::vector<doc::Entity>* texts) {
  const doc::Points* pp = pointsOf(e);
  if (!pp) return {};
  const doc::Points& p = *pp;
  const std::string kind = strOr(e, "kind", "aligned");
  Builder b(s, tolerance, texts);
  const std::string text = dimensionText(e, s);

  if (kind == "linear" || kind == "aligned") {
    if (p.size() < 3) return {};
    const Vec2 p0 = at(p, 0), p1 = at(p, 1), p2 = at(p, 2);
    const Vec2 u = kind == "linear" ? geom2d::polar(numOr(&e, "rotation", 0) * doc::kDegToRad) : geom2d::unit(p1 - p0);
    if (u == Vec2{}) return {};
    const Vec2 n = geom2d::perp(u);
    const Vec2 d0 = p0 + n * geom2d::dot(p2 - p0, n), d1 = p1 + n * geom2d::dot(p2 - p1, n);
    b.extension(p0, d0);
    b.extension(p1, d1);
    const double len = geom2d::dist(d0, d1);
    const Vec2 e01 = len > 0 ? (d1 - d0) / len : u;
    if (len >= 2.4 * s.arrow) {
      b.line(d0, d1);
      b.arrow(d0, -e01);
      b.arrow(d1, e01);
    } else {
      // Too short for arrows inside: they point in from outside, on a longer line.
      b.line(d0 - e01 * (2 * s.arrow), d1 + e01 * (2 * s.arrow));
      b.arrow(d0, e01);
      b.arrow(d1, -e01);
    }
    const Vec2 mid = (d0 + d1) / 2;
    const double angle = geom2d::angleOf(u);
    double row = numOr(&e, "text_row", 0);
    if (row == 0 && b.widthOf(text) > len) row = 1;
    if (row == 0) {
      b.text(text, mid, angle);
      return b.take();
    }
    // Away from what is measured, clear of the extension lines.
    const Vec2 up = geom2d::perp(geom2d::polar(readable(angle)));
    const Vec2 out = geom2d::dot(mid - (p0 + p1) / 2, up) < 0 ? -up : up;
    const Vec2 on = mid + out * dimTextOffset(row, out == up, s.textHeight);
    b.line(mid, on + out * (s.textGap / 2));
    b.text(text, on, angle, out);
    return b.take();
  }

  if (kind == "ordinate") {
    // A line from the point to its text, with a jog where the text stands beside it.
    if (p.size() < 3) return {};
    const Vec2 u = geom2d::polar(numOr(&e, "rotation", 0) * doc::kDegToRad), n = geom2d::perp(u);
    const Vec2 from = at(p, 1), to = at(p, 2);
    const double far = geom2d::dot(to - from, n), off = geom2d::dot(to - from, u), way = far < 0 ? -1 : 1;
    const double lead = std::min(std::abs(far) / 3, 2 * s.arrow);
    const Vec2 start = from + n * (way * std::min(s.extOffset, std::abs(far)));
    if (std::abs(off) < 1e-9) {
      b.line(start, to);
    } else {
      const Vec2 knee = from + n * (far - way * lead), bend = from + n * (far - way * 2 * lead);
      b.line(start, bend);
      b.line(bend, knee + u * off);
      b.line(knee + u * off, to);
    }
    b.beyond(text, to, n * way);
    return b.take();
  }

  if (kind == "angular") {
    double start = 0, sweep = 0;
    bool fromP1 = true;
    if (!doc::angularSector(p, &start, &sweep, &fromP1)) return {};
    const Vec2 v = at(p, 0);
    const double r = geom2d::dist(at(p, 3), v);
    if (!(r > 0)) return {};
    // Extension lines along the legs, out to the arc when it lies beyond the leg points.
    const Vec2 legStart = fromP1 ? at(p, 1) : at(p, 2), legEnd = fromP1 ? at(p, 2) : at(p, 1);
    for (auto [leg, a] : {std::pair{legStart, start}, std::pair{legEnd, start + sweep}}) {
      const double l = geom2d::dist(leg, v);
      if (r > l + s.extOffset) b.line(v + geom2d::polar(a, l + s.extOffset), v + geom2d::polar(a, r + s.extBeyond));
    }
    b.arc(v, r, start, sweep);
    const Vec2 a0 = v + geom2d::polar(start, r), a1 = v + geom2d::polar(start + sweep, r);
    b.arrow(a0, -geom2d::perp(geom2d::polar(start)));
    b.arrow(a1, geom2d::perp(geom2d::polar(start + sweep)));
    const double mid = start + sweep / 2;
    b.text(text, v + geom2d::polar(mid, r), mid - kPi / 2, geom2d::polar(mid));
    return b.take();
  }

  if (kind == "radial" || kind == "diameter") {
    if (p.size() < 3) return {};
    const bool radial = kind == "radial";
    const Vec2 c = radial ? at(p, 0) : (at(p, 0) + at(p, 1)) / 2;
    const double r = radial ? geom2d::dist(at(p, 0), at(p, 1)) : geom2d::dist(at(p, 0), at(p, 1)) / 2;
    if (!(r > 0)) return {};
    Vec2 dir = geom2d::unit(at(p, 2) - c);
    if (dir == Vec2{}) dir = geom2d::unit(at(p, 1) - at(p, 0));
    const Vec2 tip = c + dir * r, far = c - dir * r;
    const Vec2 t = at(p, 2);
    const bool outside = geom2d::dist(t, c) > r;
    if (radial) {
      if (outside) {
        b.line(tip, t);
        b.arrow(tip, -dir);
      } else {
        b.line(c, tip);
        b.arrow(tip, dir);
      }
      b.text(text, outside ? t : (c + tip) / 2, geom2d::angleOf(dir));
    } else {
      b.line(far, outside ? t : tip);
      b.arrow(tip, dir);
      b.arrow(far, -dir);
      b.text(text, outside ? t : c, geom2d::angleOf(dir));
    }
    return b.take();
  }
  return {};
}

}  // namespace aiocad::draw2d
