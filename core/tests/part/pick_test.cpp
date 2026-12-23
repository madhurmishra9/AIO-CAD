// SPDX-License-Identifier: GPL-3.0-or-later
// Meshes that know their faces, and picking in 3D.
#include <gtest/gtest.h>

#include <chrono>

#include "geom/mesh.h"
#include "part/pick.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
BodyMeshPtr meshed(const Solid& s, EntityId body) {
  auto m = std::make_shared<BodyMesh>();
  m->mesh = geom::meshShape(s.shape());
  std::tie(m->faces, m->edges) = s.referAll(body);
  return m;
}
// Looking at (0, 0, 0) from `distance` along -forward.
Camera looking(gp_Dir forward, double distance, bool perspective) {
  const gp_Dir right = std::abs(forward.Z()) > 0.99 ? gp_Dir(1, 0, 0) : forward.Crossed(gp_Dir(0, 0, 1));
  const gp_Dir up = right.Crossed(forward);
  Camera c;
  for (int i = 0; i < 3; ++i) {
    c.eye[i] = -distance * forward.Coord(i + 1);
    c.forward[i] = forward.Coord(i + 1), c.right[i] = right.Coord(i + 1), c.up[i] = up.Coord(i + 1);
  }
  c.perspective = perspective;
  c.width = 800, c.height = 600;
  c.pixelsPerUnit = perspective ? 1000 : 10;
  return c;
}
}  // namespace

TEST(BodyMesh, FacesAndEdgesHaveTheirRanges) {
  const Solid s = combine(raise(rect(-20, -20, 20, 20), 0, 10, 1), raise({circle("1", 0, 0, 5)}, 10, 10, 2), Result::Add, 2);
  const auto m = meshed(s, 7);
  ASSERT_EQ(m->mesh.faceEnds.size(), m->faces.size());
  ASSERT_EQ(m->mesh.edgeEnds.size(), m->edges.size());
  EXPECT_EQ(m->mesh.faceEnds.back(), m->mesh.triangleCount());
  EXPECT_EQ(m->mesh.edgeEnds.back(), m->mesh.edgeSegmentCount());
  EXPECT_EQ(m->faces.size(), 8u);
  // Triangles of a face lie on it.
  for (size_t f = 0, t = 0; f < m->faces.size(); ++f) {
    EXPECT_EQ(m->faces[f].of, 7);
    const auto found = s.find(m->faces[f]);
    ASSERT_EQ(found.shapes.size(), 1u);
    ASSERT_LT(t, m->mesh.faceEnds[f]);
    const float* p = &m->mesh.positions[3 * m->mesh.indices[3 * t]];
    const auto at = through(s, TopAbs_FACE, {{p[0], p[1], p[2]}});
    EXPECT_TRUE(std::any_of(at.begin(), at.end(), [&](const auto& x) { return x.IsSame(found.shapes[0]); }));
    t = m->mesh.faceEnds[f];
  }
}

TEST(Pick, FrontToBack) {
  std::map<EntityId, BodyMeshPtr> bodies;
  bodies[1] = meshed(raise(rect(-20, -20, 20, 20), 0, 10, 1), 1);
  bodies[2] = meshed(raise(rect(-5, -5, 5, 5), 30, 10, 2), 2);  // above it
  for (const bool perspective : {true, false}) {
    SCOPED_TRACE(perspective);
    const Camera down = looking(gp_Dir(0, 0, -1), 200, perspective);
    const auto p = pick(bodies, down, 401, 299, 6);  // off the diagonals
    ASSERT_EQ(p.size(), 4u);
    const char* names[] = {"2/end", "2/start", "1/end", "1/start"};
    const double z[] = {40, 30, 10, 0};
    for (size_t i = 0; i < 4; ++i) {
      EXPECT_FALSE(p[i].edge);
      EXPECT_EQ(bodies[p[i].body]->faces[p[i].index].name, names[i]);
      EXPECT_NEAR(p[i].point[2], z[i], 1e-4);
      EXPECT_NEAR(p[i].depth, 200 - z[i], 1e-4);
    }
    EXPECT_EQ(pick(bodies, down, 401, 299, 6, {2}).size(), 2u);
    EXPECT_TRUE(pick(bodies, down, 5, 5, 6).empty());
  }
}

TEST(Pick, EdgesAreEasyToHitButNotThroughASolid) {
  std::map<EntityId, BodyMeshPtr> bodies;
  bodies[1] = meshed(raise(rect(-20, -20, 20, 20), -20, 40, 1), 1);
  for (const bool perspective : {true, false}) {
    SCOPED_TRACE(perspective);
    const Camera c = looking(gp_Dir(-1, -1, -1), 300, perspective);
    const auto onScreen = [&](gp_Pnt p) {
      const gp_Vec d(gp_Pnt(c.eye[0], c.eye[1], c.eye[2]), p);
      const auto along = [&](const double* a) { return d.X() * a[0] + d.Y() * a[1] + d.Z() * a[2]; };
      const double w = c.pixelsPerUnit / (perspective ? along(c.forward) : 1);
      return std::pair(400 + along(c.right) * w, 300 - along(c.up) * w);
    };
    // Five pixels off the near vertical edge.
    const auto [x, y] = onScreen({20, 20, -5});
    auto p = pick(bodies, c, x + 5, y, 8);
    ASSERT_FALSE(p.empty());
    EXPECT_TRUE(p[0].edge);
    EXPECT_EQ(bodies[1]->edges[p[0].index].name, "1/2&1/3");
    EXPECT_NEAR(p[0].pixels, 5, 0.1);
    EXPECT_NEAR(gp_Pnt(p[0].point[0], p[0].point[1], p[0].point[2]).Distance({20, 20, -5}), 0, 0.1);
    // Too far from it: the face.
    p = pick(bodies, c, x + 12, y, 8);
    EXPECT_FALSE(p[0].edge);
    // The hidden edge at the back is behind the faces in front of it.
    const auto [hx, hy] = onScreen({-20, -20, -12});
    p = pick(bodies, c, hx, hy + 1, 3);
    ASSERT_GE(p.size(), 2u);
    EXPECT_FALSE(p[0].edge);
    EXPECT_TRUE(std::any_of(p.begin(), p.end(), [&](const Pick& k) { return k.edge && bodies[1]->edges[k.index].name == "1/1&1/4"; }));
  }
}

TEST(Pick, AThinWallHidesTheEdgeBehindIt) {
  // Walls of 2 mm: an edge just behind one mustn't win over it, however small it shows.
  Solid s = raise(rect(-60, -40, 60, 40), 0, 40, 1);
  s = shell(s, through(s, TopAbs_FACE, {{0, 0, 40}}), 2, 2);
  std::map<EntityId, BodyMeshPtr> bodies{{1, meshed(s, 1)}};
  for (const double distance : {300.0, 3000.0}) {
    Camera c = looking(gp_Dir(0, 1, 0), distance, true);
    c.eye[2] = 20;
    const double w = c.pixelsPerUnit / (distance - 38);  // of the inner front face
    const auto p = pick(bodies, c, 400 + 10, 300 + 18 * w, 8);  // the edge between it and the floor
    ASSERT_GE(p.size(), 2u);
    if (distance < 1000) {
      EXPECT_FALSE(p[0].edge);
    } else {
      EXPECT_EQ(bodies[1]->edges[p[0].index].name, "1/1&1/start");  // 6 px away, and in sight
    }
    EXPECT_TRUE(std::any_of(p.begin() + 1, p.end(), [](const Pick& k) { return k.edge; }));
  }
}

TEST(Pick, InsideAndBehindTheEye) {
  std::map<EntityId, BodyMeshPtr> bodies;
  bodies[1] = meshed(raise(rect(-20, -20, 20, 20), -20, 40, 1), 1);
  Camera c = looking(gp_Dir(0, 1, 0), 0, true);  // from its middle
  const auto p = pick(bodies, c, 401, 299, 6);
  ASSERT_EQ(p.size(), 1u);
  EXPECT_EQ(bodies[1]->faces[p[0].index].name, "1/3");
}

TEST(Pick, IsQuick) {
  // 200,000 triangles, the size the brief wants to orbit smoothly.
  auto big = std::make_shared<BodyMesh>();
  geom::Mesh& m = big->mesh;
  const int n = 317;
  for (int i = 0; i <= n; ++i) {
    for (int k = 0; k <= n; ++k) m.positions.insert(m.positions.end(), {float(i), float(k), float((i * k) % 7)});
  }
  for (uint32_t i = 0; i < n; ++i) {
    for (uint32_t k = 0; k < n; ++k) {
      const uint32_t a = i * (n + 1) + k, b = a + n + 1;
      m.indices.insert(m.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
    }
  }
  m.faceEnds = {uint32_t(m.triangleCount())};
  for (int i = 0; i < 3; ++i) m.boundsMax[i] = float(i < 2 ? n : 7);
  big->faces.resize(1);
  Camera c = looking(gp_Dir(0, 0, -1), 500, true);
  c.eye[0] = c.eye[1] = 150;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(pick({{1, big}}, c, 400, 300, 8).size(), 1u);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  RecordProperty("ms", int(ms));
  std::printf("[ pick     ] %zu triangles in %.1f ms\n", m.triangleCount(), ms);
}
