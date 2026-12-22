// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <cstdio>
#include <string>

#include <BRepCheck_Analyzer.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include "error.h"
#include "geom/mesh.h"
#include "geom/step_io.h"

using namespace aiocad;

TEST(Geom, BoxVolumeMatchesDimensions) {
  const TopoDS_Shape box = geom::makeBox(120, 80, 40);
  EXPECT_NEAR(geom::volume(box), 120.0 * 80.0 * 40.0, 1e-6);
  EXPECT_TRUE(BRepCheck_Analyzer(box).IsValid());
}

TEST(Geom, BoxTopology) {
  const TopoDS_Shape box = geom::makeBox(10, 20, 30);
  TopTools_IndexedMapOfShape faces, edges, verts;
  TopExp::MapShapes(box, TopAbs_FACE, faces);
  TopExp::MapShapes(box, TopAbs_EDGE, edges);
  TopExp::MapShapes(box, TopAbs_VERTEX, verts);
  EXPECT_EQ(faces.Extent(), 6);
  EXPECT_EQ(edges.Extent(), 12);
  EXPECT_EQ(verts.Extent(), 8);
}

TEST(Geom, BoxMeshHasTwelveTrianglesAndEdges) {
  const geom::Mesh m = geom::meshShape(geom::makeBox(40, 30, 20));
  EXPECT_EQ(m.triangleCount(), 12u);
  EXPECT_EQ(m.edgeSegmentCount(), 12u);
  EXPECT_EQ(m.positions.size(), m.normals.size());
  EXPECT_FLOAT_EQ(m.boundsMin[0], -20.f);
  EXPECT_FLOAT_EQ(m.boundsMax[2], 10.f);
}

TEST(Geom, BoxMeshNormalsPointOutwards) {
  const geom::Mesh m = geom::meshShape(geom::makeBox(2, 2, 2));
  // For a box centred at the origin, every vertex normal points away from the centre.
  for (size_t v = 0; v < m.positions.size() / 3; ++v) {
    const float dot = m.positions[3 * v] * m.normals[3 * v] + m.positions[3 * v + 1] * m.normals[3 * v + 1] +
                      m.positions[3 * v + 2] * m.normals[3 * v + 2];
    EXPECT_GT(dot, 0.f) << "vertex " << v;
  }
}

TEST(Geom, InvalidBoxThrows) {
  EXPECT_THROW(geom::makeBox(0, 1, 1), Error);
  EXPECT_THROW(geom::makeBox(1, -1, 1), Error);
}

TEST(Geom, StepRoundTripKeepsVolume) {
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/roundtrip_box.step";
  const TopoDS_Shape box = geom::makeBox(120, 80, 40);
  geom::writeStep(box, path);
  const TopoDS_Shape back = geom::readStep(path);
  EXPECT_NEAR(geom::volume(back), 120.0 * 80.0 * 40.0, 1e-3);
  std::remove(path.c_str());
}

TEST(Geom, StepReadOfGarbageFailsCleanly) {
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/garbage.step";
  FILE* f = std::fopen(path.c_str(), "wb");
  ASSERT_NE(f, nullptr);
  std::fputs("ISO-10303-21;\nHEADER;\nthis is not a step file\n", f);
  std::fclose(f);
  EXPECT_THROW(geom::readStep(path), Error);
  std::remove(path.c_str());
}
