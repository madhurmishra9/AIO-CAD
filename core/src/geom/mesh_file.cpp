// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/mesh_file.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include <mapbox/earcut.hpp>

#include "decimal.h"
#include "error.h"

namespace aiocad::geom {

namespace {

using P3 = std::array<double, 3>;
constexpr double kMaxNumber = 1e9;

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::Format, m); }
[[noreturn]] void damaged(size_t line, const char* what) {
  bad("the file is damaged: " + std::string(what) + " in line " + std::to_string(line));
}

P3 sub(const P3& a, const P3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
P3 cross(const P3& a, const P3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
double dot(const P3& a, const P3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

struct Same {
  size_t operator()(const std::array<float, 3>& p) const {
    uint64_t h = 1469598103934665603u;
    for (const float v : p) h = (h ^ std::bit_cast<uint32_t>(v)) * 1099511628211u, h ^= h >> 29;
    return size_t(h);
  }
};

// STL says where each corner of each triangle is: corners at the same place are one point.
class Welder {
 public:
  explicit Welder(Triangles& t) : t_(t) {}
  uint32_t operator()(std::array<float, 3> p) {
    for (float& v : p) {
      if (!std::isfinite(v) || std::abs(double(v)) > kMaxNumber) bad("the file is damaged: a place that can't be right");
      if (v == 0) v = 0;  // -0
    }
    const auto [it, fresh] = at_.try_emplace(p, uint32_t(t_.points.size()));
    if (fresh) t_.points.push_back({p[0], p[1], p[2]});
    return it->second;
  }

 private:
  Triangles& t_;
  std::unordered_map<std::array<float, 3>, uint32_t, Same> at_;
};

void add(Triangles& t, uint32_t a, uint32_t b, uint32_t c) {
  if (a == b || b == c || c == a) return;
  if (t.corners.size() >= kMaxFileTriangles) bad("the mesh is too large: it has more than 2 million triangles");
  t.corners.push_back({a, b, c});
}

uint32_t u32(std::string_view s, size_t at) {
  uint32_t v = 0;
  for (size_t k = 0; k < 4; ++k) v |= uint32_t(static_cast<unsigned char>(s[at + k])) << (8 * k);
  return v;
}

bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

// Words of a text file, line by line.
struct Lines {
  std::string_view s;
  size_t line = 0;
  std::string_view now;
  bool next() {
    if (s.empty()) return false;
    const size_t e = s.find('\n');
    now = s.substr(0, e);
    s.remove_prefix(e == std::string_view::npos ? s.size() : e + 1);
    ++line;
    return true;
  }
  std::string_view word() {
    while (!now.empty() && blank(now[0])) now.remove_prefix(1);
    size_t n = 0;
    while (n < now.size() && !blank(now[n])) ++n;
    const std::string_view w = now.substr(0, n);
    now.remove_prefix(n);
    return w;
  }
  double number() {
    std::string_view w = word();
    const double v = takeDecimal(w);
    if (!w.empty() || std::isnan(v)) damaged(line, "a number that isn't one");
    if (std::abs(v) > kMaxNumber) damaged(line, "a place that can't be right");
    return v;
  }
};

bool is(std::string_view word, std::string_view what) {
  return word.size() == what.size() && std::equal(word.begin(), word.end(), what.begin(), [](char a, char b) {
           return (a >= 'A' && a <= 'Z' ? char(a + 32) : a) == b;
         });
}

Triangles textStl(std::string_view s, Progress* progress) {
  Triangles t;
  Welder weld(t);
  const size_t all = s.size();
  Lines l{s};
  std::array<uint32_t, 3> corner{};
  size_t n = 0;
  while (l.next()) {
    if (l.line % 8192 == 0) checkCancel(progress), report(progress, 0.8 * double(all - l.s.size()) / double(all));
    const std::string_view w = l.word();
    if (is(w, "vertex")) {
      if (n == 3) damaged(l.line, "a facet with more than three corners");
      std::array<float, 3> p{};
      for (float& v : p) v = float(l.number());
      corner[n++] = weld(p);
    } else if (is(w, "endloop")) {
      if (n != 3) damaged(l.line, "a facet without three corners");
      add(t, corner[0], corner[1], corner[2]);
      n = 0;
    } else if (!w.empty() && !is(w, "facet") && !is(w, "outer") && !is(w, "endfacet") && !is(w, "solid") && !is(w, "endsolid")) {
      damaged(l.line, "something that doesn't belong in an STL file");
    }
  }
  if (n != 0) bad("the file is damaged: its end is missing");
  return t;
}

}  // namespace

Triangles readStl(std::string_view s, Progress* progress) {
  Triangles t;
  const uint64_t count = s.size() >= 84 ? u32(s, 80) : 0;
  const bool exact = s.size() >= 84 && s.size() - 84 == count * 50;
  std::string_view start = s.substr(0, 100);
  while (!start.empty() && (blank(start[0]) || start[0] == '\n')) start.remove_prefix(1);
  if (!exact && start.size() >= 5 && is(start.substr(0, 5), "solid")) {
    t = textStl(s, progress);
  } else {
    if (s.size() < 84) bad("this isn't an STL file");
    if (s.size() - 84 < count * 50) bad("this isn't an STL file, or its end is missing");
    if (count > kMaxFileTriangles) bad("the mesh is too large: it has more than 2 million triangles");
    Welder weld(t);
    t.corners.reserve(size_t(count));
    for (size_t i = 0; i < count; ++i) {
      if (i % 8192 == 0) checkCancel(progress), report(progress, 0.8 * double(i) / double(count));
      std::array<uint32_t, 3> c{};
      for (size_t k = 0; k < 3; ++k) {
        const size_t at = 84 + 50 * i + 12 * (k + 1);
        c[k] = weld({std::bit_cast<float>(u32(s, at)), std::bit_cast<float>(u32(s, at + 4)), std::bit_cast<float>(u32(s, at + 8))});
      }
      add(t, c[0], c[1], c[2]);
    }
  }
  if (t.corners.empty()) bad("there is nothing in the file");
  return t;
}

Triangles readObj(std::string_view s, Progress* progress) {
  Triangles t;
  const size_t all = s.size();
  Lines l{s};
  bool any = false;  // of what an OBJ file has
  std::vector<uint32_t> face;
  std::string joined;
  while (l.next()) {
    if (l.line % 8192 == 0) checkCancel(progress), report(progress, 0.8 * double(all - l.s.size()) / double(all));
    // A line that ends in "\" goes on.
    const auto goesOn = [](std::string_view x) {
      while (!x.empty() && x.back() == '\r') x.remove_suffix(1);
      return !x.empty() && x.back() == '\\' ? x.substr(0, x.size() - 1) : std::string_view{};
    };
    if (std::string_view part = goesOn(l.now); part.data()) {
      joined.assign(part);
      while (l.next()) {
        joined += ' ';
        part = goesOn(l.now);
        joined.append(part.data() ? part : l.now);
        if (!part.data()) break;
      }
      l.now = joined;
    }
    const std::string_view w = l.word();
    if (w == "v") {
      if (t.points.size() >= 3 * kMaxFileTriangles) bad("the mesh is too large: it has more than 6 million points");
      P3 p{};
      for (double& v : p) v = l.number();
      t.points.push_back(p);
      any = true;
    } else if (w == "f") {
      any = true;
      face.clear();
      for (std::string_view x = l.word(); !x.empty(); x = l.word()) {
        // "7", "7/1", "7/1/3" or "7//3"; negative: counted back from here
        bool minus = false;
        if (x[0] == '-') minus = true, x.remove_prefix(1);
        uint64_t n = 0;
        size_t k = 0;
        for (; k < x.size() && x[k] >= '0' && x[k] <= '9' && n < 1'000'000'000; ++k) n = n * 10 + uint64_t(x[k] - '0');
        if (k == 0 || (k < x.size() && x[k] != '/') || n == 0 || n > t.points.size()) damaged(l.line, "a corner that isn't there");
        if (face.size() >= 10000) damaged(l.line, "a face with too many corners");
        face.push_back(uint32_t(minus ? t.points.size() - n : n - 1));
      }
      if (face.size() < 3) damaged(l.line, "a face without three corners");
      if (face.size() == 3) {
        add(t, face[0], face[1], face[2]);
        continue;
      }
      // Looked at along its normal, so that hollow corners stay hollow.
      P3 n{};
      const P3& o = t.points[face[0]];
      for (size_t i = 0; i < face.size(); ++i) {
        const P3 c = cross(sub(t.points[face[i]], o), sub(t.points[face[(i + 1) % face.size()]], o));
        for (size_t k = 0; k < 3; ++k) n[k] += c[k];
      }
      size_t off = 0;
      for (size_t k = 1; k < 3; ++k) {
        if (std::abs(n[k]) > std::abs(n[off])) off = k;
      }
      if (!(std::abs(n[off]) > 0)) continue;
      std::vector<std::vector<std::array<double, 2>>> outline(1);
      for (const uint32_t i : face) outline[0].push_back({t.points[i][(off + 1) % 3], t.points[i][(off + 2) % 3]});
      const auto cut = mapbox::earcut<uint32_t>(outline);
      const P3 un = n;
      for (size_t i = 0; i + 2 < cut.size(); i += 3) {
        const uint32_t a = face[cut[i]], b = face[cut[i + 1]], c = face[cut[i + 2]];
        const bool right = dot(cross(sub(t.points[b], t.points[a]), sub(t.points[c], t.points[a])), un) >= 0;
        right ? add(t, a, b, c) : add(t, a, c, b);
      }
    } else if (w.empty() || w[0] == '#') {
      continue;
    } else if (l.line == 1 || !any) {
      static constexpr std::string_view known[] = {"o", "g", "s", "vt", "vn", "vp", "mtllib", "usemtl", "l", "p", "mg"};
      if (std::find(std::begin(known), std::end(known), w) == std::end(known)) bad("this isn't an OBJ file");
    }
  }
  if (t.corners.empty()) bad("there is no surface in the file");
  return t;
}

ShownMesh toShow(const Triangles& t, const Matrix34& m, Progress* progress) {
  ShownMesh out;
  std::vector<P3> at(t.points.size());
  for (size_t i = 0; i < at.size(); ++i) {
    const P3& p = t.points[i];
    for (size_t r = 0; r < 3; ++r) at[i][r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
  }
  const size_t n = t.corners.size();
  // Twice the area long.
  std::vector<P3> normal(n);
  std::vector<double> length(n);
  const P3 origin = at[t.corners[0][0]];  // near it, or the volume is inexact
  for (size_t i = 0; i < n; ++i) {
    const auto& c = t.corners[i];
    normal[i] = cross(sub(at[c[1]], at[c[0]]), sub(at[c[2]], at[c[0]]));
    length[i] = std::sqrt(dot(normal[i], normal[i]));
    out.area += length[i] / 2;
    out.volume += dot(sub(at[c[0]], origin), normal[i]) / 6;
  }
  checkCancel(progress);

  // Which triangles meet at each edge.
  struct Side {
    uint64_t edge;  // its points, the lower first
    uint32_t triangle;
    bool back;
  };
  std::vector<Side> sides;
  sides.reserve(3 * n);
  for (size_t i = 0; i < n; ++i) {
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t a = t.corners[i][k], b = t.corners[i][(k + 1) % 3];
      sides.push_back({uint64_t(std::min(a, b)) << 32 | std::max(a, b), uint32_t(i), a > b});
    }
  }
  std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.edge != b.edge ? a.edge < b.edge : a.triangle < b.triangle; });
  checkCancel(progress);
  report(progress, 0.9);
  constexpr double kSmooth = 0.8191520442889918;  // cos 35 degrees
  const auto smooth = [&](uint32_t a, uint32_t b) { return dot(normal[a], normal[b]) >= kSmooth * length[a] * length[b]; };
  out.closed = true;
  Mesh& show = out.mesh;
  for (size_t i = 0; i < sides.size();) {
    size_t e = i;
    int balance = 0;
    while (e < sides.size() && sides[e].edge == sides[i].edge) balance += sides[e++].back ? -1 : 1;
    if (balance != 0) out.closed = false;
    if (e - i != 2 || !smooth(sides[i].triangle, sides[i + 1].triangle)) {
      for (const uint32_t p : {uint32_t(sides[i].edge >> 32), uint32_t(sides[i].edge)}) {
        for (const double v : at[p]) show.edgePositions.push_back(float(v));
      }
    }
    i = e;
  }
  sides = {};
  if (!out.closed) out.volume = 0;
  out.volume = std::abs(out.volume);  // some files have it inside out
  checkCancel(progress);

  // Each corner gets the mean normal of the triangles there that go on smoothly from its own.
  std::vector<uint32_t> first(at.size() + 1, 0), around(3 * n);
  for (const auto& c : t.corners) {
    for (const uint32_t p : c) ++first[p + 1];
  }
  for (size_t i = 1; i < first.size(); ++i) first[i] += first[i - 1];
  std::vector<uint32_t> fill(first.begin(), first.end() - 1);
  for (size_t i = 0; i < n; ++i) {
    for (const uint32_t p : t.corners[i]) around[fill[p]++] = uint32_t(i);
  }
  show.indices.resize(3 * n);
  struct Made {
    std::array<float, 3> normal;
    uint32_t index;
  };
  std::vector<Made> made;
  for (size_t p = 0; p < at.size(); ++p) {
    if (p % 65536 == 0) checkCancel(progress);
    made.clear();
    const uint32_t from = first[p], to = first[p + 1];
    const bool many = to - from > 64;  // a fan of slivers: as it is
    for (uint32_t k = from; k < to; ++k) {
      const uint32_t own = around[k];
      P3 sum = normal[own];
      for (uint32_t j = from; j < to && !many; ++j) {
        if (j == k || !smooth(own, around[j])) continue;
        for (size_t x = 0; x < 3; ++x) sum[x] += normal[around[j]][x];
      }
      const double len = std::sqrt(dot(sum, sum));
      std::array<float, 3> dir{0, 0, 1};
      if (len > 0) dir = {float(sum[0] / len), float(sum[1] / len), float(sum[2] / len)};
      auto same = std::find_if(made.begin(), made.end(), [&](const Made& x) {
        return std::abs(x.normal[0] - dir[0]) + std::abs(x.normal[1] - dir[1]) + std::abs(x.normal[2] - dir[2]) < 1e-4f;
      });
      if (same == made.end()) {
        made.push_back({dir, uint32_t(show.positions.size() / 3)});
        same = made.end() - 1;
        for (size_t x = 0; x < 3; ++x) show.positions.push_back(float(at[p][x])), show.normals.push_back(dir[x]);
      }
      const auto& c = t.corners[own];
      show.indices[3 * size_t(own) + size_t(c[0] == p ? 0 : c[1] == p ? 1 : 2)] = same->index;
    }
  }
  for (size_t x = 0; x < 3; ++x) {
    float lo = show.positions[x], hi = lo;
    for (size_t i = x; i < show.positions.size(); i += 3) lo = std::min(lo, show.positions[i]), hi = std::max(hi, show.positions[i]);
    show.boundsMin[x] = lo, show.boundsMax[x] = hi;
  }
  show.faceEnds = {uint32_t(n)};
  report(progress, 1);
  return out;
}

}  // namespace aiocad::geom
