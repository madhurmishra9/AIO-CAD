// SPDX-License-Identifier: GPL-3.0-or-later
// The plan's 3D preview meshes (plan/mesh): closed, outward-facing solids of the right volume.
#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

#include "document/geometry.h"
#include "plan/furniture.h"
#include "plan/mesh.h"
#include "plan/walk.h"

using namespace aiocad;
using namespace aiocad::plan;

namespace {

Wall wall(EntityId id, Vec2 a, Vec2 b, double t = 230, double h = 3000) {
  Wall w;
  w.id = id;
  w.start = a;
  w.end = b;
  w.thickness = t;
  w.height = h;
  return w;
}

struct V3 {
  double x, y, z;
};
V3 at(const geom::Mesh& m, uint32_t i) {
  return {m.positions[3 * i], m.positions[3 * i + 1], m.positions[3 * i + 2]};
}

// The enclosed volume (divergence theorem); every triangle must face the way its normals do.
double volume(const geom::Mesh& m) {
  double v = 0;
  for (size_t k = 0; k + 2 < m.indices.size(); k += 3) {
    const V3 a = at(m, m.indices[k]), b = at(m, m.indices[k + 1]), c = at(m, m.indices[k + 2]);
    const V3 u{b.x - a.x, b.y - a.y, b.z - a.z}, w{c.x - a.x, c.y - a.y, c.z - a.z};
    const V3 n{u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z, u.x * w.y - u.y * w.x};
    const uint32_t i = m.indices[k];
    const double agree = n.x * m.normals[3 * i] + n.y * m.normals[3 * i + 1] + n.z * m.normals[3 * i + 2];
    EXPECT_GE(agree, 0) << "triangle " << k / 3 << " faces against its normal";
    v += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
  }
  return v / 6;
}

}  // namespace

TEST(PlanMesh, WallWithAWindow) {
  Input in;
  in.walls = {wall(1, {0, 0}, {4000, 0})};
  Opening win;
  win.id = 2;
  win.wall = 1;
  win.kind = "window";
  win.offset = 2000;
  win.width = 1200;
  win.sill = 900;
  win.height = 1200;
  in.openings = {win};
  const Plan p = build(in);
  const Model3D m = model3d(in, p, {}, 0);
  // The wall less the opening, plus the blocks below and above it.
  EXPECT_NEAR(volume(m[Surface::Wall]), 4000.0 * 230 * 3000 - 1200.0 * 230 * 1200, 1e3);
  EXPECT_FLOAT_EQ(m[Surface::Wall].boundsMax[2], 3000);
  EXPECT_FLOAT_EQ(m[Surface::Wall].boundsMin[1], -115);
  // A 50 mm frame, 100 mm deep: jambs, head and bottom rail; one 6 mm pane inside it.
  EXPECT_NEAR(volume(m[Surface::Frame]), 2 * 50.0 * 100 * 1200 + 2 * 1100.0 * 100 * 50, 1e3);
  EXPECT_NEAR(volume(m[Surface::Glass]), 1100.0 * 6 * 1100, 1e3);
  EXPECT_FLOAT_EQ(m[Surface::Glass].boundsMin[2], 950);
  EXPECT_FLOAT_EQ(m[Surface::Glass].boundsMax[2], 2050);
  EXPECT_TRUE(m[Surface::Door].indices.empty());
  EXPECT_TRUE(m[Surface::Slab].indices.empty());
  EXPECT_FALSE(m[Surface::Wall].edgePositions.empty());
}

TEST(PlanMesh, DoorLeafOpenAtThirtyDegrees) {
  Input in;
  in.walls = {wall(1, {0, 0}, {4000, 0})};
  Opening door;
  door.id = 2;
  door.wall = 1;
  door.offset = 2000;  // 900 wide: 1550 to 2450, the leaf 800 from the hinge at 1600
  in.openings = {door};
  const Plan p = build(in);
  const Model3D m = model3d(in, p, {}, 0);
  const geom::Mesh& leaf = m[Surface::Door];
  EXPECT_NEAR(volume(leaf), 800.0 * 40 * 2050, 1e3);
  // Hinged at (1600, 115) on the left face, opened 30° into the left side (+y).
  EXPECT_NEAR(leaf.boundsMax[1], 115 + 800 * std::sin(30 * doc::kDegToRad) + 40 * std::cos(30 * doc::kDegToRad), 0.01);
  EXPECT_NEAR(leaf.boundsMin[1], 115, 0.01);
  EXPECT_NEAR(leaf.boundsMax[0], 1600 + 800 * std::cos(30 * doc::kDegToRad), 0.01);
  // Doors have no bottom rail and no glass; the wall above the door is there.
  EXPECT_NEAR(volume(m[Surface::Frame]), 2 * 50.0 * 100 * 2100 + 800.0 * 100 * 50, 1e3);
  EXPECT_TRUE(m[Surface::Glass].indices.empty());
  EXPECT_NEAR(volume(m[Surface::Wall]), 4000.0 * 230 * 3000 - 900.0 * 230 * 2100, 1e3);
}

TEST(PlanMesh, SlabColumnsAndMixedHeights) {
  Input in;
  in.walls = {wall(1, {0, 0}, {4000, 0}), wall(2, {4000, 0}, {4000, 3000}), wall(3, {4000, 3000}, {0, 3000}),
              wall(4, {0, 3000}, {0, 0}, 230, 1000)};  // one low wall
  Column c;
  c.id = 5;
  c.centre = {2000, 1500};
  c.height = 2500;
  in.columns = {c};
  const Plan p = build(in);
  const Model3D m = model3d(in, p, {}, 150);
  // The slab under the outer faces: 4230 x 3230.
  EXPECT_NEAR(volume(m[Surface::Slab]), 4230.0 * 3230 * 150, 1e3);
  EXPECT_FLOAT_EQ(m[Surface::Slab].boundsMin[2], -150);
  EXPECT_NEAR(volume(m[Surface::Column]), 300.0 * 300 * 2500, 1e3);
  // The walls: the mass at 3000 except the low wall's own outline (the corners go to the tall ones).
  const double mass = 4230.0 * 3230 - 3770.0 * 2770;
  const double low = std::abs(area(p.walls[3].outline));
  EXPECT_NEAR(volume(m[Surface::Wall]), (mass - low) * 3000 + low * 1000, 1e4);
}

TEST(PlanMesh, FurnitureFromLibraryBlocks) {
  draw2d::Scene scene;
  doc::Entity block;
  block.id = 10;
  block.type = "block";
  block.props["base"] = doc::Point{0, 0};
  block.props["height"] = 500.0;
  scene.put(block);
  doc::Entity outline;
  outline.id = 11;
  outline.type = "polyline";
  outline.props["owner"] = doc::Ref{10};
  outline.props["vertices"] = doc::Points{{-750, 0, 0}, {750, 0, 0}, {750, 2000, 0}, {-750, 2000, 0}};
  outline.props["closed"] = true;
  scene.put(outline);
  doc::Entity flat = block;  // a symbol: no height, no 3D
  flat.id = 12;
  flat.props["height"] = 0.0;
  scene.put(flat);
  auto insert = [&](EntityId id, EntityId b, double rot) {
    doc::Entity e;
    e.id = id;
    e.type = "insert";
    e.props["block"] = doc::Ref{b};
    e.props["owner"] = doc::Ref{0};
    e.props["position"] = doc::Point{1000, 1000};
    e.props["scale_x"] = 1.0;
    e.props["scale_y"] = 1.0;
    e.props["rotation"] = rot;
    scene.put(e);
  };
  insert(20, 10, 90);
  insert(21, 12, 0);
  const auto f = furnitureOf(scene);
  ASSERT_EQ(f.size(), 1u);
  EXPECT_EQ(f[0].id, 20u);
  const Model3D m = model3d(Input{}, build(Input{}), f, 150);
  const geom::Mesh& bed = m[Surface::Furniture];
  EXPECT_NEAR(volume(bed), 1500.0 * 2000 * 500, 1e3);
  // Turned 90°: its back on x = 1000, its depth along -x.
  EXPECT_NEAR(bed.boundsMin[0], -1000, 1e-3);
  EXPECT_NEAR(bed.boundsMax[0], 1000, 1e-3);
  EXPECT_NEAR(bed.boundsMin[1], 250, 1e-3);
  EXPECT_NEAR(bed.boundsMax[1], 1750, 1e-3);
  EXPECT_TRUE(m[Surface::Slab].indices.empty());  // no walls, no slab
}

// Every piece of furniture in the app's library has a look here, as large as its drawing.
TEST(PlanMesh, TheLibrarysFurniture) {
  std::ifstream in(AIOCAD_LIBRARY_JSON);
  const nlohmann::json library = nlohmann::json::parse(in);
  std::set<std::string> known;
  for (std::string_view id : furnitureModels()) known.emplace(id);
  for (const auto& item : library.at("items")) {
    const std::string id = item.at("id");
    SCOPED_TRACE(id);
    const double w = item.at("width"), d = item.at("depth"), h = item.at("height");
    if (h == 0) continue;  // a symbol
    EXPECT_EQ(known.erase(id), 1u);
    geom2d::Box2 box;
    box.add(Vec2{-w / 2, 0});
    box.add(Vec2{w / 2, d});
    const std::vector<Solid> solids = furnitureSolids("library:" + id, box, h);
    ASSERT_GE(solids.size(), 3u);
    geom2d::Box2 all;
    for (const Solid& s : solids) {
      EXPECT_GT(area(s.ring), 0);
      if (!s.hole.empty()) EXPECT_LT(area(s.hole), 0);
      EXPECT_GE(s.bottom, 0);
      EXPECT_GT(s.top, s.bottom);
      for (Vec2 p : s.ring) all.add(p);
    }
    EXPECT_NEAR(all.min.x, box.min.x, 12);
    EXPECT_NEAR(all.max.x, box.max.x, 12);
    EXPECT_NEAR(all.min.y, 0, 12);
    EXPECT_NEAR(all.max.y, d, 12);
  }
  EXPECT_TRUE(known.empty());
  EXPECT_TRUE(furnitureSolids("library:nothing", {}, 500).empty());
  EXPECT_TRUE(furnitureSolids("", {}, 500).empty());
}

TEST(PlanWalk, SlidesAlongWallsAndPassesDoorways) {
  // A 6 m x 4 m room (230 mm walls on centre lines): a door in the west wall at y 1550-2450,
  // a window in the south wall, and a column.
  Input in;
  in.walls = {wall(1, {0, 0}, {6000, 0}), wall(2, {6000, 0}, {6000, 4000}), wall(3, {6000, 4000}, {0, 4000}),
              wall(4, {0, 4000}, {0, 0})};
  Opening door;
  door.id = 5;
  door.wall = 4;
  door.offset = 2000;
  Opening win;
  win.id = 6;
  win.wall = 1;
  win.kind = "window";
  win.offset = 3000;
  win.width = 2000;
  win.sill = 900;
  in.openings = {door, win};
  Column c;
  c.id = 7;
  c.centre = {4500, 3000};
  in.columns = {c};
  const Plan p = build(in);
  const Obstacles o = obstaclesOf(in, p);

  const Vec2 start = walkStart(p);
  EXPECT_NEAR(start.x, 3000, 1e-6);
  EXPECT_NEAR(start.y, 2000, 1e-2);
  // Into the east wall: stops a radius short of its inner face (x 5885).
  Vec2 q = walkStep(o, {3000, 2000}, {5000, 0});
  EXPECT_NEAR(q.x, 5885 - kWalkRadius, 1e-6);
  EXPECT_NEAR(q.y, 2000, 1e-6);
  // At an angle: slides along it.
  q = walkStep(o, {3000, 1000}, {5000, 1000});
  EXPECT_NEAR(q.x, 5685, 1e-6);
  EXPECT_NEAR(q.y, 2000, 1e-6);
  // Out through the door, and on outside.
  q = walkStep(o, {3000, 2000}, {-6000, 0});
  EXPECT_NEAR(q.x, -3000, 1e-6);
  // Not through the window: its sill is a wall.
  q = walkStep(o, {3000, 2000}, {0, -5000});
  EXPECT_NEAR(q.y, 115 + kWalkRadius, 1e-6);
  // The column (300 x 300 at 4500, 3000) is in the way.
  q = walkStep(o, {4500, 1000}, {0, 3000});
  EXPECT_NEAR(q.y, 3000 - 150 - kWalkRadius, 1e-6);
  // Started inside a wall (it was drawn under the walker): free to walk out.
  q = walkStep(o, {6000, 2000}, {-1000, 0});
  EXPECT_NEAR(q.x, 5000, 1e-6);
  // With no plan, the start is the origin and nothing blocks.
  EXPECT_NEAR(walkStart(build(Input{})).x, 0, 1e-9);
  EXPECT_TRUE(obstaclesOf(Input{}, build(Input{})).empty());
}
