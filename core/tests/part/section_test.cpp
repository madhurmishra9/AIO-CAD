// SPDX-License-Identifier: GPL-3.0-or-later
// Cutting the 3D view open.
#include <gtest/gtest.h>

#include "enclosure.h"
#include "part/describe.h"
#include "part/engine.h"
#include "part/import.h"
#include "part/measure.h"
#include "part/pick.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
PartPtr when(Engine& e) {
  e.waitIdle(std::chrono::milliseconds(60000));
  return e.state();
}
}  // namespace

TEST(Section, OpensTheEnclosure) {
  Enclosure e;
  Engine engine(e.d);
  EXPECT_FALSE(when(engine)->section);
  engine.setSection(SectionPlane{{0, 40, 0}, {0, -5, 0}});  // its front half goes
  PartPtr p = when(engine);
  ASSERT_TRUE(p->section);
  EXPECT_EQ(p->section->message, "");
  const BodyMeshPtr cut = p->section->meshes.at(e.body), whole = p->meshes.at(e.body);
  EXPECT_NEAR(cut->mesh.boundsMin[1], 40, 1e-3);
  EXPECT_NEAR(whole->mesh.boundsMin[1], 0, 1e-3);
  // Where it is cut: through the floor beside the fan's hole, and both end walls.
  double area = 0;
  size_t pieces = 0;
  for (size_t i = 0; i < cut->faces.size(); ++i) {
    if (!cut->cut.at(i)) continue;
    ++pieces;
    const Measurement m = measure(*p, {cut->faces[i]});
    area = std::max(area, *m.area);
    EXPECT_EQ(describe(*p, cut->faces[i]).type, "plane");
  }
  EXPECT_EQ(pieces, 2u);
  EXPECT_NEAR(area, 2 * 40 + 43 * 2, 1);  // a wall and the floor up to the hole, both sides are alike
  // Its other faces are still those of the body.
  for (size_t i = 0; i < cut->faces.size(); ++i) {
    if (!cut->cut[i]) EXPECT_GE(indexOf(*whole, cut->faces[i]), 0) << cut->faces[i].name;
  }

  // Moved to where nothing is left; the body changed; and closed again.
  engine.setSection(SectionPlane{{0, 0, -1}, {0, 0, 1}});
  EXPECT_TRUE(when(engine)->section->meshes.empty());
  engine.setSection(SectionPlane{{0, 0, 20}, {0, 0, 1}});
  const BodyMeshPtr at20 = when(engine)->section->meshes.at(e.body);
  e.d->begin("wall");
  e.d->set(e.wall, "expression", std::string("4 mm"));
  e.d->commit();
  p = when(engine);
  EXPECT_NE(p->section->meshes.at(e.body), at20);
  EXPECT_NEAR(p->section->meshes.at(e.body)->mesh.boundsMax[2], 20, 1e-3);
  engine.setSection({});
  EXPECT_FALSE(when(engine)->section);
  EXPECT_THROW(engine.setSection(SectionPlane{{0, 0, 0}, {0, 0, 0}}), Error);
}

TEST(Section, OpensMeshesToo) {
  const auto d = std::make_shared<doc::Document>();
  Engine engine(d);
  engine.setSection(SectionPlane{{0, 0, 1}, {0, 0, 1}});
  const Model m = readModel("v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nv 1 1 2\nf 4 3 2 1\nf 1 2 5\nf 2 3 5\nf 3 4 5\nf 4 1 5\n", "obj", "tent.obj");
  const auto id = addModel(*d, m, {}).at(0);
  const PartPtr p = when(engine);
  const BodyMeshPtr cut = p->section->meshes.at(id);
  EXPECT_EQ(cut->cut, (std::vector<bool>{false, true}));
  EXPECT_NEAR(cut->mesh.boundsMax[2], 1, 1e-6);
}
