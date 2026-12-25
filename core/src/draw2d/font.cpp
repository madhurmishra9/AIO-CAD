// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/font.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <memory>

#include "error.h"

namespace aiocad::draw2d {

namespace embedded {
extern const unsigned char k_standard[];
extern const std::size_t k_standard_size;
extern const unsigned char k_simplex[];
extern const std::size_t k_simplex_size;
}  // namespace embedded

namespace {

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::Format, "stroke font: " + what); }

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

double number(std::string_view s) {
  s = trim(s);
  // std::from_chars for double isn't on every target's libc++ yet; strtod on a copy is.
  const std::string copy(s);
  char* end = nullptr;
  const double v = std::strtod(copy.c_str(), &end);
  if (copy.empty() || end != copy.c_str() + copy.size()) bad("bad number '" + copy + "'");
  return v;
}

char32_t hexCode(std::string_view s) {
  unsigned v = 0;
  auto r = std::from_chars(s.data(), s.data() + s.size(), v, 16);
  if (r.ec != std::errc() || r.ptr != s.data() + s.size()) bad("bad code point '" + std::string(s) + "'");
  return static_cast<char32_t>(v);
}

// "x,y;x,y,A0.5;..." → a polyline whose vertex bulges belong to the segment *ending* at a point
// (LibreCAD's convention); our Vertex bulge is for the segment *starting* there.
geom2d::Polyline strokeLine(std::string_view line) {
  geom2d::Polyline pl;
  size_t pos = 0;
  while (pos <= line.size()) {
    size_t end = line.find(';', pos);
    if (end == std::string_view::npos) end = line.size();
    std::string_view pt = trim(line.substr(pos, end - pos));
    pos = end + 1;
    if (pt.empty()) continue;
    double bulge = 0;
    const size_t a = pt.find(",A");
    if (a != std::string_view::npos) {
      bulge = number(pt.substr(a + 2));
      pt = pt.substr(0, a);
    }
    const size_t comma = pt.find(',');
    if (comma == std::string_view::npos) bad("point without a comma");
    const geom2d::Vec2 p{number(pt.substr(0, comma)), number(pt.substr(comma + 1))};
    if (!pl.vertices.empty()) pl.vertices.back().bulge = bulge;
    pl.vertices.push_back({p, 0});
  }
  return pl;
}

}  // namespace

std::u32string utf32(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t n;
    char32_t cp;
    if (c < 0x80) {
      out.push_back(c);
      ++i;
      continue;
    } else if ((c >> 5) == 0x6) {
      n = 1, cp = c & 0x1F;
    } else if ((c >> 4) == 0xE) {
      n = 2, cp = c & 0x0F;
    } else if ((c >> 3) == 0x1E) {
      n = 3, cp = c & 0x07;
    } else {
      out.push_back(0xFFFD);
      ++i;
      continue;
    }
    bool ok = i + n < s.size();
    for (size_t k = 1; ok && k <= n; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      ok = (cc >> 6) == 0x2;
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (!ok || cp > 0x10FFFF) {
      out.push_back(0xFFFD);
      ++i;
      continue;
    }
    out.push_back(cp);
    i += n + 1;
  }
  return out;
}

StrokeFont::StrokeFont(std::string_view lff) {
  Glyph* current = nullptr;
  char32_t code = 0;
  size_t pos = 0;
  while (pos < lff.size()) {
    size_t end = lff.find('\n', pos);
    if (end == std::string_view::npos) end = lff.size();
    const std::string_view line = trim(lff.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty()) {
      current = nullptr;
      continue;
    }
    if (line.front() == '#') {
      auto header = [&](std::string_view key, double& v) {
        if (line.find(key) == 1 || line.find(key) == 2) {
          const size_t colon = line.find(':');
          if (colon != std::string_view::npos) v = number(line.substr(colon + 1));
        }
      };
      header("LetterSpacing", letterSpacing_);
      header("WordSpacing", wordSpacing_);
      header("LineSpacingFactor", lineSpacingFactor_);
      continue;
    }
    if (line.front() == '[') {
      const size_t close = line.find(']');
      if (close == std::string_view::npos) bad("unterminated glyph header");
      code = hexCode(line.substr(1, close - 1));
      current = &glyphs_[code];
      continue;
    }
    if (!current) bad("glyph data outside a glyph");
    if (line.front() == 'C') {
      current->parts.push_back(hexCode(line.substr(1)));
      continue;
    }
    geom2d::Polyline pl = strokeLine(line);
    if (pl.vertices.empty()) continue;
    for (const auto& v : pl.vertices) current->width = std::max(current->width, v.p.x);
    current->strokes.push_back(std::move(pl));
  }
}

// The signs of hole notes, which neither font has: depth, counterbore and countersink.
constexpr std::string_view kHoleSigns = R"(
[21A7]
0,9;7,9
3.5,9;3.5,0
1.5,3.5;3.5,0;5.5,3.5

[2334]
0,7;0,1;11,1;11,7

[2335]
0,7.5;6,1.5;12,7.5
)";
constexpr std::string_view kTimes = "\n[00D7]\n0,1.5;6,7.5\n0,7.5;6,1.5\n";  // standard has its own

const StrokeFont& StrokeFont::named(std::string_view name) {
  const auto font = [](const unsigned char* data, size_t size, std::string_view more = "") {
    std::string lff(reinterpret_cast<const char*>(data), size);
    return std::make_unique<StrokeFont>(lff.append(kHoleSigns).append(more));
  };
  static const auto standard = font(embedded::k_standard, embedded::k_standard_size);
  static const auto simplex = font(embedded::k_simplex, embedded::k_simplex_size, kTimes);
  return name == "simplex" ? *simplex : *standard;
}

const StrokeFont::Glyph* StrokeFont::find(char32_t c) const {
  auto it = glyphs_.find(c);
  return it == glyphs_.end() ? nullptr : &it->second;
}

double StrokeFont::advance(char32_t c, int depth) const {
  if (c == U' ') return wordSpacing_;
  const Glyph* g = find(c);
  if (!g) g = find(U'?');
  if (!g) return wordSpacing_;
  double w = g->width;
  if (depth < 4) {
    for (char32_t p : g->parts) w = std::max(w, advance(p, depth + 1) - letterSpacing_);
  }
  return w + letterSpacing_;
}

void StrokeFont::emit(char32_t c, geom2d::Vec2 at, double tol, std::vector<Stroke>* out, int depth) const {
  const Glyph* g = find(c);
  if (!g) g = find(U'?');
  if (!g || depth > 4) return;
  for (char32_t p : g->parts) emit(p, at, tol, out, depth + 1);
  for (const auto& pl : g->strokes) {
    Stroke s;
    if (pl.vertices.size() == 1) {  // a dot
      s = {at + pl.vertices[0].p, at + pl.vertices[0].p};
      out->push_back(std::move(s));
      continue;
    }
    s.push_back(at + pl.vertices[0].p);
    for (const auto& seg : geom2d::segments(pl)) {
      if (std::holds_alternative<geom2d::Line>(seg.curve)) {
        s.push_back(at + geom2d::end(seg.curve));
        continue;
      }
      auto pts = geom2d::tessellate(seg.curve, tol, 512);
      if (seg.reversed) std::reverse(pts.begin(), pts.end());
      for (size_t i = 1; i < pts.size(); ++i) s.push_back(at + pts[i]);
    }
    out->push_back(std::move(s));
  }
}

double StrokeFont::layoutLine(std::u32string_view text, double tol, std::vector<Stroke>* out) const {
  double x = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char32_t c = text[i];
    if (out && c != U' ') emit(c, {x, 0}, tol, out);
    x += advance(c);
  }
  // No spacing after the last character.
  if (!text.empty() && text.back() != U' ') x -= letterSpacing_;
  return std::max(0.0, x);
}

}  // namespace aiocad::draw2d
