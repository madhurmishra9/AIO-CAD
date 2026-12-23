// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/shaded_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

#include "error.h"

namespace aiocad::io {

namespace {

using V3 = std::array<double, 3>;
double dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

constexpr double kYaw = -55 * std::numbers::pi / 180, kPitch = 28 * std::numbers::pi / 180;
constexpr int kOver = 3;  // samples per pixel each way

}  // namespace

std::vector<uint8_t> shadedRgb(const std::vector<ShadedBody>& bodies, int size) {
  if (size < 16 || size > 2048) throw Error(ErrorKind::InvalidArgument, "picture size out of range");
  // Parallel, from where the camera starts: right, up, and towards the eye.
  const V3 eye{std::cos(kPitch) * std::cos(kYaw), std::cos(kPitch) * std::sin(kYaw), std::sin(kPitch)};
  const V3 right{-std::sin(kYaw), std::cos(kYaw), 0};
  const V3 up{-std::sin(kPitch) * std::cos(kYaw), -std::sin(kPitch) * std::sin(kYaw), std::cos(kPitch)};
  const auto seen = [&](const float* p) {
    const V3 v{p[0], p[1], p[2]};
    return V3{dot(v, right), dot(v, up), dot(v, eye)};
  };

  constexpr double inf = std::numeric_limits<double>::infinity();
  double x0 = inf, y0 = inf, x1 = -inf, y1 = -inf, z0 = inf, z1 = -inf;
  for (const auto& b : bodies) {
    for (uint32_t i : b.mesh->indices) {
      const V3 p = seen(&b.mesh->positions[size_t(i) * 3]);
      x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]), y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
      z0 = std::min(z0, p[2]), z1 = std::max(z1, p[2]);
    }
  }
  if (!std::isfinite(x1 - x0) || !std::isfinite(y1 - y0) || !std::isfinite(z1 - z0)) return {};
  const double span = std::max(x1 - x0, y1 - y0);
  if (!(span > 0)) return {};
  const int n = size * kOver;
  const double scale = n * 0.88 / span, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
  const auto pixel = [&](const V3& p) { return V3{n * 0.5 + (p[0] - cx) * scale, n * 0.5 - (p[1] - cy) * scale, p[2] * scale}; };

  std::vector<float> depth(size_t(n) * n, -std::numeric_limits<float>::infinity());
  std::vector<std::array<float, 3>> colour(size_t(n) * n, {1, 1, 1});
  // Runs f(index, x, y) for the samples of a box that are on the picture.
  const auto within = [&](double ax, double ay, double bx, double by, auto f) {
    const int left = std::max(0, int(std::floor(ax))), low = std::max(0, int(std::floor(ay)));
    const int rightmost = std::min(n - 1, int(std::ceil(bx))), last = std::min(n - 1, int(std::ceil(by)));
    for (int y = low; y <= last; ++y) {
      for (int x = left; x <= rightmost; ++x) f(size_t(y) * n + x, x + 0.5, y + 0.5);
    }
  };

  for (const auto& b : bodies) {
    const geom::Mesh& m = *b.mesh;
    const float base[3] = {float((b.rgba >> 24) & 0xFF) / 255, float((b.rgba >> 16) & 0xFF) / 255, float((b.rgba >> 8) & 0xFF) / 255};
    for (size_t t = 0; t < m.triangleCount(); ++t) {
      V3 p[3];
      double light[3];
      for (int k = 0; k < 3; ++k) {
        const size_t i = m.indices[t * 3 + k];
        p[k] = pixel(seen(&m.positions[i * 3]));
        const V3 s = seen(&m.normals[i * 3]);  // a light over the left shoulder, and some all round
        light[k] = 0.42 + 0.58 * std::max(0.0, (-0.35 * s[0] + 0.6 * s[1] + 0.72 * s[2]) / 1.0);
      }
      const double area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
      if (!(area < 0)) continue;  // it faces away (y runs down here), or is seen from its side
      within(std::min({p[0][0], p[1][0], p[2][0]}), std::min({p[0][1], p[1][1], p[2][1]}),
             std::max({p[0][0], p[1][0], p[2][0]}), std::max({p[0][1], p[1][1], p[2][1]}), [&](size_t at, double x, double y) {
               const double w0 = ((p[1][0] - x) * (p[2][1] - y) - (p[2][0] - x) * (p[1][1] - y)) / area;
               const double w1 = ((p[2][0] - x) * (p[0][1] - y) - (p[0][0] - x) * (p[2][1] - y)) / area;
               const double w2 = 1 - w0 - w1;
               if (w0 < 0 || w1 < 0 || w2 < 0) return;
               const float z = float(w0 * p[0][2] + w1 * p[1][2] + w2 * p[2][2]);
               if (z <= depth[at]) return;
               depth[at] = z;
               const float l = float(w0 * light[0] + w1 * light[1] + w2 * light[2]);
               for (int c = 0; c < 3; ++c) colour[at][c] = std::min(1.0f, (base[c] * 0.9f + 0.06f) * l);
             });
    }
  }
  // The edges over it, where they aren't behind something.
  const double half = 0.45 * kOver, lift = 2.5 * kOver;
  for (const auto& b : bodies) {
    const auto& e = b.mesh->edgePositions;
    for (size_t s = 0; s + 5 < e.size(); s += 6) {
      const V3 p = pixel(seen(&e[s])), q = pixel(seen(&e[s + 3]));
      const double dx = q[0] - p[0], dy = q[1] - p[1], len2 = dx * dx + dy * dy;
      within(std::min(p[0], q[0]) - half, std::min(p[1], q[1]) - half, std::max(p[0], q[0]) + half,
             std::max(p[1], q[1]) + half, [&](size_t at, double x, double y) {
               const double u = len2 > 0 ? std::clamp(((x - p[0]) * dx + (y - p[1]) * dy) / len2, 0.0, 1.0) : 0;
               const double ex = x - p[0] - u * dx, ey = y - p[1] - u * dy;
               if (ex * ex + ey * ey > half * half || p[2] + u * (q[2] - p[2]) + lift < depth[at]) return;
               colour[at] = {0.17f, 0.2f, 0.25f};
             });
    }
  }

  std::vector<uint8_t> out(size_t(size) * size * 3);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      for (int c = 0; c < 3; ++c) {
        float sum = 0;
        for (int i = 0; i < kOver * kOver; ++i) sum += colour[size_t(y * kOver + i / kOver) * n + x * kOver + i % kOver][c];
        out[(size_t(y) * size + x) * 3 + c] = uint8_t(std::lround(sum / (kOver * kOver) * 255));
      }
    }
  }
  return out;
}

}  // namespace aiocad::io
