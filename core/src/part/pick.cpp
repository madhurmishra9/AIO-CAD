// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/pick.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace aiocad::part {

namespace {

using V = std::array<double, 3>;
V sub(const V& a, const V& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V along(const V& a, const V& d, double t) { return {a[0] + d[0] * t, a[1] + d[1] * t, a[2] + d[2] * t}; }
double dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V cross(const V& a, const V& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
V vec(const double* p) { return {p[0], p[1], p[2]}; }
V vec(const float* p) { return {p[0], p[1], p[2]}; }

struct Ray {
  V from, dir;  // `t` along it is the depth along the view
};
Ray rayAt(const Camera& c, double x, double y) {
  const double sx = (x - c.width / 2) / c.pixelsPerUnit, sy = (c.height / 2 - y) / c.pixelsPerUnit;
  Ray r{vec(c.eye), vec(c.forward)};
  V& moved = c.perspective ? r.dir : r.from;
  moved = along(along(moved, vec(c.right), sx), vec(c.up), sy);
  return r;
}
constexpr double kNear = 1e-6;

// Could the ray come within `slack` of the mesh? By its bounds, as a sphere.
bool meets(const Ray& r, const geom::Mesh& m, double slack) {
  V middle{}, half{};
  for (size_t i = 0; i < 3; ++i) {
    middle[i] = (double(m.boundsMin[i]) + m.boundsMax[i]) / 2;
    half[i] = (double(m.boundsMax[i]) - m.boundsMin[i]) / 2;
  }
  const V off = cross(sub(middle, r.from), r.dir);
  return std::sqrt(dot(off, off) / dot(r.dir, r.dir)) <= std::sqrt(dot(half, half)) + slack;
}

// Where the ray meets a triangle; HUGE_VAL if it doesn't.
double meets(const Ray& r, const geom::Mesh& m, size_t t) {
  const V a = vec(&m.positions[3 * m.indices[3 * t]]), b = vec(&m.positions[3 * m.indices[3 * t + 1]]),
          d = vec(&m.positions[3 * m.indices[3 * t + 2]]);
  const V e1 = sub(b, a), e2 = sub(d, a), p = cross(r.dir, e2);
  const double det = dot(e1, p);
  if (det == 0) return HUGE_VAL;
  const V s = sub(r.from, a);
  const double u = dot(s, p) / det;
  if (!(u >= -1e-9 && u <= 1 + 1e-9)) return HUGE_VAL;
  const V q = cross(s, e1);
  const double v = dot(r.dir, q) / det, depth = dot(e2, q) / det;
  return v >= -1e-9 && u + v <= 1 + 1e-9 && depth > kNear ? depth : HUGE_VAL;
}

}  // namespace

std::vector<Pick> pick(const std::map<EntityId, BodyMeshPtr>& bodies, const Camera& c, double x, double y, double tolerance,
                       const std::set<EntityId>& skip) {
  const V eye = vec(c.eye), fwd = vec(c.forward), right = vec(c.right), up = vec(c.up);
  const Ray ray = rayAt(c, x, y);
  std::vector<Pick> faces, edges;
  for (const auto& [body, mesh] : bodies) {
    if (!mesh || skip.contains(body)) continue;
    const geom::Mesh& m = mesh->mesh;
    double reach = 0;
    for (int k = 0; k < 8; ++k) {
      reach = std::max(reach, dot(sub(V{k & 1 ? m.boundsMax[0] : m.boundsMin[0], k & 2 ? m.boundsMax[1] : m.boundsMin[1],
                                    k & 4 ? m.boundsMax[2] : m.boundsMin[2]}, eye), fwd));
    }
    if (!meets(ray, m, tolerance / c.pixelsPerUnit * (c.perspective ? reach : 1) + 1e-6)) continue;

    size_t t = 0;
    for (size_t f = 0; f < m.faceEnds.size(); ++f) {
      double best = HUGE_VAL;
      for (; t < m.faceEnds[f]; ++t) best = std::min(best, meets(ray, m, t));
      if (best == HUGE_VAL) continue;
      Pick p{body, false, f, {}, best, 0};
      const V at = along(ray.from, ray.dir, best);
      std::copy(at.begin(), at.end(), p.point);
      faces.push_back(p);
    }

    // Edges, by how far beside the point they show.
    size_t k = 0;
    for (size_t e = 0; e < m.edgeEnds.size(); ++e) {
      Pick best{body, true, e, {}, HUGE_VAL, HUGE_VAL};
      for (; k < m.edgeEnds[e]; ++k) {
        V a = vec(&m.edgePositions[6 * k]), b = vec(&m.edgePositions[6 * k + 3]);
        double za = dot(sub(a, eye), fwd), zb = dot(sub(b, eye), fwd);
        if (za <= kNear && zb <= kNear) continue;
        if (c.perspective && (za <= kNear || zb <= kNear)) {  // cut off what is behind the eye
          const double s = (kNear - za) / (zb - za);
          (za <= kNear ? a : b) = along(a, sub(b, a), s);
          (za <= kNear ? za : zb) = kNear;
        }
        const auto show = [&](const V& p, double z) {
          const V d = sub(p, eye);
          const double w = c.pixelsPerUnit / (c.perspective ? z : 1);
          return std::array<double, 2>{dot(d, right) * w - (x - c.width / 2), dot(d, up) * w - (c.height / 2 - y)};
        };
        const auto pa = show(a, za), pb = show(b, zb);
        const double dx = pb[0] - pa[0], dy = pb[1] - pa[1], len2 = dx * dx + dy * dy;
        const double s = len2 > 0 ? std::clamp(-(pa[0] * dx + pa[1] * dy) / len2, 0.0, 1.0) : 0;
        const double beside = std::hypot(pa[0] + s * dx, pa[1] + s * dy);
        if (beside > tolerance || beside >= best.pixels) continue;
        // The place on screen back to the place on the edge.
        const double r = c.perspective ? s * za / (zb + s * (za - zb)) : s;
        const V at = along(a, sub(b, a), r);
        std::copy(at.begin(), at.end(), best.point);
        best.pixels = beside;
        best.depth = za + r * (zb - za);
      }
      if (best.pixels < HUGE_VAL) edges.push_back(best);
    }
  }
  // Edges that can be seen come first, nearest to the point first. The others are where they are:
  // behind what hides them.
  const auto hidden = [&](const Pick& e) {
    const V d = sub(vec(e.point), eye);
    const double w = c.pixelsPerUnit / (c.perspective ? e.depth : 1);
    const Ray to = rayAt(c, c.width / 2 + dot(d, right) * w, c.height / 2 - dot(d, up) * w);
    // The faces an edge borders may come forward a little, as meshes only approach round ones.
    const double before = e.depth - std::max(0.15, 1e-4 * e.depth);
    for (const auto& [body, mesh] : bodies) {
      if (!mesh || skip.contains(body) || !meets(to, mesh->mesh, 1e-6)) continue;
      for (size_t t = 0; t < mesh->mesh.triangleCount(); ++t) {
        if (meets(to, mesh->mesh, t) < before) return true;
      }
    }
    return false;
  };
  std::vector<Pick> out;
  std::sort(edges.begin(), edges.end(), [](const Pick& a, const Pick& b) { return a.pixels < b.pixels; });
  for (const Pick& e : edges) (hidden(e) ? faces : out).push_back(e);
  std::stable_sort(faces.begin(), faces.end(), [](const Pick& a, const Pick& b) { return a.depth < b.depth; });
  out.insert(out.end(), faces.begin(), faces.end());
  return out;
}

int indexOf(const BodyMesh& mesh, const ShapeRef& ref) {
  const auto& all = ref.kind == "edge" || ref.kind == "curve" ? mesh.edges : mesh.faces;
  int best = -1;
  double bestOff = HUGE_VAL;
  for (size_t i = 0; i < all.size(); ++i) {
    const ShapeRef& r = all[i];
    if (r.kind != ref.kind || r.of != ref.of || r.name != ref.name) continue;
    double off = r.around == ref.around ? 0 : 1e9;
    for (size_t k = 0; k < std::min(r.hint.size(), ref.hint.size()); ++k) off += std::abs(r.hint[k] - ref.hint[k]);
    if (off < bestOff) best = int(i), bestOff = off;
  }
  return best;
}

}  // namespace aiocad::part
