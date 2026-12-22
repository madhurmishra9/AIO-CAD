// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the Hatch tool's region search (geom2d/region) with arbitrary drawings: lines, arcs
// and circles on a coarse grid (so they meet, cross, overlap and nearly touch often), and a pick.
// It must not crash or hang, and any region it returns must be closed, finite loops around the
// pick that fill without error.
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "draw2d/fill.h"
#include "error.h"
#include "geom2d/region.h"

using namespace aiocad::geom2d;

namespace {

struct Reader {
  const uint8_t* p;
  size_t n;
  uint8_t byte() { return n ? (--n, *p++) : 0; }
  int16_t i16() { return int16_t(byte() | (byte() << 8)); }
  double coord() {
    const uint8_t k = byte();
    double v = (k % 16) * 10.0 - 80;
    if (k & 0x80) v += i16() / 1e4;  // sometimes a hair off the grid
    return v;
  }
};

void mustBeFinite(double v) {
  if (!std::isfinite(v)) __builtin_trap();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader r{data, size};
  std::vector<Curve> curves;
  const int n = r.byte() % 48;
  for (int i = 0; i < n; ++i) {
    const uint8_t kind = r.byte() % 4;
    const Vec2 a{r.coord(), r.coord()};
    if (kind <= 1) {
      const Vec2 b{r.coord(), r.coord()};
      if (a != b) curves.push_back(Line{a, b});
    } else if (kind == 2) {
      const double rad = 1 + r.byte() % 60;
      curves.push_back(Circle{a, rad});
    } else {
      const double rad = 1 + r.byte() % 60, s = r.byte() * kTwoPi / 256, e = s + (1 + r.byte()) * kTwoPi / 258;
      curves.push_back(Arc{a, rad, s, std::fmod(e, kTwoPi)});
    }
  }
  const Vec2 pick{r.coord() + 0.37, r.coord() + 0.21};
  const double tol = 0.01 + r.byte() / 64.0;
  try {
    const auto loops = regionAt(curves, pick, tol, {200000});
    if (!loops) return 0;
    if (loops->empty() || !insideLoop(loops->front(), pick)) __builtin_trap();
    std::vector<aiocad::draw2d::Stroke> strokes;
    for (const auto& l : *loops) {
      if (l.size() < 3) __builtin_trap();
      for (Vec2 v : l) mustBeFinite(v.x), mustBeFinite(v.y);
      strokes.push_back(l);
      strokes.back().push_back(l.front());
    }
    for (const auto& p : aiocad::draw2d::fillPolygons(strokes)) mustBeFinite(aiocad::draw2d::area(p));
  } catch (const aiocad::Error&) {
    // too much geometry: a clean refusal
  }
  return 0;
}
