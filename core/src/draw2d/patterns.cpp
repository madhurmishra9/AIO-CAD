// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/patterns.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace aiocad::draw2d {

namespace {

struct Raw {
  const char* name;
  int families;
  std::vector<double> numbers;
};

// Suggested scales for millimetre plans: about 3 mm between ANSI lines at 1:100 on paper is
// too fine on screen, so line patterns start coarser; picture patterns keep their tile.
double suggested(std::string_view name) {
  if (name == "ANSI31" || name == "ANSI37") return 20;
  if (name == "SQUARE" || name == "CROSS") return 4;
  return 1;
}

std::vector<HatchPattern> load() {
  static const std::vector<Raw> raw = {
#include "draw2d/hatch_patterns.inc"
  };
  std::vector<HatchPattern> out;
  for (const Raw& r : raw) {
    HatchPattern p;
    p.name = r.name;
    p.families = parsePatternLines(r.numbers);
    p.suggestedScale = suggested(p.name);
    out.push_back(std::move(p));
  }
  return out;
}

}  // namespace

const std::vector<HatchPattern>& hatchPatterns() {
  static const std::vector<HatchPattern> all = load();
  return all;
}

const HatchPattern* hatchPattern(std::string_view name) {
  std::string upper(name);
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  for (const auto& p : hatchPatterns()) {
    if (p.name == upper) return &p;
  }
  return nullptr;
}

std::vector<PatternFamily> placed(const std::vector<PatternFamily>& families, double scale, double angleDeg) {
  const double a = angleDeg * geom2d::kPi / 180, c = std::cos(a), s = std::sin(a);
  auto rot = [&](geom2d::Vec2 v) { return geom2d::Vec2{c * v.x - s * v.y, s * v.x + c * v.y} * scale; };
  std::vector<PatternFamily> out;
  out.reserve(families.size());
  for (const auto& f : families) {
    PatternFamily g;
    g.angle = f.angle + angleDeg;
    g.base = rot(f.base);
    g.offset = rot(f.offset);
    g.dashes = f.dashes;
    for (double& x : g.dashes) x *= scale;
    out.push_back(std::move(g));
  }
  return out;
}

std::vector<double> patternNumbers(const std::vector<PatternFamily>& families) {
  std::vector<double> out;
  for (const auto& f : families) {
    out.insert(out.end(), {f.angle, f.base.x, f.base.y, f.offset.x, f.offset.y, double(f.dashes.size())});
    out.insert(out.end(), f.dashes.begin(), f.dashes.end());
  }
  return out;
}

}  // namespace aiocad::draw2d
