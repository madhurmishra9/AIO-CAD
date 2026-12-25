// SPDX-License-Identifier: GPL-3.0-or-later
// STL and OBJ files, and what STEP and IGES files are checked for before OCCT sees them.
#include <numbers>
#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <string>

#include "decimal.h"
#include "error.h"
#include "geom/exchange_check.h"
#include "geom/mesh_file.h"

namespace aiocad::geom {
namespace {

constexpr Matrix34 kAsIs{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};

const char kCube[] =
    "# a cube\nmtllib x.mtl\no cube\nv 0 0 0\nv 10 0 0\nv 10 10 0\nv 0 10 0\nv 0 0 10\nv 10 0 10\nv 10 10 10\nv 0 10 10\n"
    "vn 0 0 1\ng sides\nf 4 3 2 1\nf 5//1 6//1 7//1 8//1\nf 1 2 6 5\nf 2/1 3/1 7/1 6/1\nf -6 -5 -1 \\\n -2\nf 4 1 5 8\n";

std::string problem(const std::string& bytes, bool obj) {
  try {
    obj ? readObj(bytes) : readStl(bytes);
  } catch (const Error& e) {
    EXPECT_EQ(e.kind(), ErrorKind::Format);
    return e.what();
  }
  return "";
}

std::string binary(const Triangles& t) {
  std::string out(80, 's');  // a header may well begin with "solid"
  std::memcpy(out.data(), "solid of something", 18);
  const auto put = [&](uint32_t v) {
    for (int k = 0; k < 4; ++k) out += char(v >> (8 * k));
  };
  put(uint32_t(t.corners.size()));
  for (const auto& c : t.corners) {
    for (int k = 0; k < 3; ++k) put(0);
    for (const uint32_t p : c) {
      for (const double v : t.points[p]) {
        const float f = float(v);
        uint32_t u;
        std::memcpy(&u, &f, 4);
        put(u);
      }
    }
    out += '\0', out += '\0';
  }
  return out;
}

TEST(MeshFile, ACubeIsClosedAndSharp) {
  const Triangles t = readObj(kCube);
  EXPECT_EQ(t.corners.size(), 12u);
  const ShownMesh s = toShow(t, kAsIs);
  EXPECT_TRUE(s.closed);
  EXPECT_NEAR(s.volume, 1000, 1e-9);
  EXPECT_NEAR(s.area, 600, 1e-9);
  EXPECT_EQ(s.mesh.edgePositions.size(), 12u * 6);  // not the diagonals
  EXPECT_EQ(s.mesh.positions.size(), 24u * 3);      // four corners of each side, with its normal
  EXPECT_EQ(s.mesh.boundsMax[2], 10);
}

TEST(MeshFile, PlacedTwiceAsLargeAndMoved) {
  const ShownMesh s = toShow(readObj(kCube), {2, 0, 0, 100, 0, 2, 0, 0, 0, 0, 2, -5});
  EXPECT_NEAR(s.volume, 8000, 1e-9);
  EXPECT_EQ(s.mesh.boundsMin[0], 100);
  EXPECT_EQ(s.mesh.boundsMax[2], 15);
}

TEST(MeshFile, BinaryStlWeldsItsCorners) {
  const std::string file = binary(readObj(kCube));
  const Triangles t = readStl(file);
  EXPECT_EQ(t.points.size(), 8u);
  EXPECT_EQ(t.corners.size(), 12u);
  EXPECT_TRUE(toShow(t, kAsIs).closed);
  EXPECT_NE(problem(file.substr(0, file.size() - 1), false), "");
  EXPECT_NE(problem("hello", false), "");
  std::string nan = file;
  for (int k = 0; k < 4; ++k) nan[size_t(96 + k)] = char(0xFF);
  EXPECT_NE(problem(nan, false), "");
}

TEST(MeshFile, TextStl) {
  const std::string head = "SOLID x\r\n";
  const std::string facet =
      " facet normal 0 0 1\r\n  outer loop\r\n   vertex 0 0 0\r\n   vertex 1e1 0 0\r\n   vertex 0 +10.0 0\r\n  endloop\r\n endfacet\r\n";
  const Triangles t = readStl(head + facet + "endsolid x\r\n");
  ASSERT_EQ(t.corners.size(), 1u);
  EXPECT_EQ(t.points[1][0], 10);
  const ShownMesh s = toShow(t, kAsIs);
  EXPECT_FALSE(s.closed);
  EXPECT_EQ(s.volume, 0);
  EXPECT_EQ(s.mesh.edgePositions.size(), 3u * 6);  // its open border
  EXPECT_NE(problem(head + "endsolid", false), "");
  EXPECT_NE(problem(head + facet.substr(0, 60), false), "");
  EXPECT_NE(problem(head + " vertex 1 2 nan\n", false), "");
}

TEST(MeshFile, RoundThingsAreSmooth) {
  std::string pipe;
  const int n = 48;
  for (int i = 0; i < n; ++i) {
    const double a = 2 * std::numbers::pi * i / n;
    for (const char* z : {"0", "30"}) pipe += "v " + std::to_string(10 * std::cos(a)) + " " + std::to_string(10 * std::sin(a)) + " " + z + "\n";
  }
  for (int i = 0; i < n; ++i) {
    const int a = 2 * i + 1, b = 2 * ((i + 1) % n) + 1;
    pipe += "f " + std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(b + 1) + " " + std::to_string(a + 1) + "\n";
  }
  const ShownMesh s = toShow(readObj(pipe), kAsIs);
  EXPECT_EQ(s.mesh.positions.size(), 2u * n * 3);
  EXPECT_EQ(s.mesh.edgePositions.size(), 2u * n * 6);  // only its two ends
}

TEST(MeshFile, HollowFacesStayHollow) {
  // An L: a fan from its first corner would cover the notch.
  const ShownMesh s = toShow(readObj("v 0 0 0\nv 20 0 0\nv 20 10 0\nv 10 10 0\nv 10 20 0\nv 0 20 0\nf 2 3 4 5 6 1\n"), kAsIs);
  EXPECT_NEAR(s.area, 300, 1e-9);
  for (size_t i = 2; i < s.mesh.normals.size(); i += 3) EXPECT_EQ(s.mesh.normals[i], 1);
}

TEST(MeshFile, DamagedObj) {
  for (const char* bad : {"", "hello world\n", "v 0 0\n", "v 1 2 1e30\n", "v 0 0 0\nf 1 2 3\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\n",
                          "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 x\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\n",
                          "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -4 2 3\n"}) {
    EXPECT_NE(problem(bad, true), "") << bad;
  }
}

TEST(MeshFile, CutOpen) {
  // A cube with a cube in it, inside out: a hollow.
  std::string hollow = kCube;
  const auto cube = readObj(kCube);
  for (const auto& p : cube.points) {
    for (const double& v : p) hollow += (&v == &p[0] ? "v " : " ") + std::to_string(2.5 + 0.5 * v);
    hollow += "\n";
  }
  for (const auto& c : cube.corners) {
    hollow += "f " + std::to_string(c[0] + 9) + " " + std::to_string(c[2] + 9) + " " + std::to_string(c[1] + 9) + "\n";
  }
  const ShownMesh s = toShow(readObj(hollow), kAsIs);
  ASSERT_TRUE(s.closed);
  EXPECT_NEAR(s.volume, 875, 1e-6);
  const auto areaOf = [](const Mesh& m, size_t face) {
    double sum = 0;
    for (size_t t = face ? m.faceEnds[face - 1] : 0; t < m.faceEnds[face]; ++t) {
      double p[3][3], n[3];
      for (int k = 0; k < 9; ++k) p[k / 3][k % 3] = m.positions[3 * size_t(m.indices[3 * t + size_t(k / 3)]) + size_t(k % 3)];
      for (int k = 0; k < 3; ++k) {
        const int a = (k + 1) % 3, b = (k + 2) % 3;
        n[k] = (p[1][a] - p[0][a]) * (p[2][b] - p[0][b]) - (p[1][b] - p[0][b]) * (p[2][a] - p[0][a]);
      }
      sum += std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) / 2;
    }
    return sum;
  };
  const Mesh half = behindPlane(s.mesh, {0, 0, 4}, {0, 0, 1});
  ASSERT_EQ(half.faceEnds.size(), 2u);
  EXPECT_NEAR(areaOf(half, 1), 100 - 25, 1e-3);
  EXPECT_NEAR(areaOf(half, 0), 100 + 160 + 25 + 30, 1e-3);
  EXPECT_NEAR(half.boundsMax[2], 4, 1e-6);
  const double d = std::sqrt(3);
  const Mesh corner = behindPlane(s.mesh, {5, 5, 5}, {1 / d, 1 / d, 1 / d});  // a hexagon, less a hexagon
  ASSERT_EQ(corner.faceEnds.size(), 2u);
  EXPECT_NEAR(areaOf(corner, 1), 0.75 * 75 * d, 0.01);
  EXPECT_TRUE(behindPlane(s.mesh, {0, 0, -1}, {0, 0, 1}).indices.empty());
  EXPECT_EQ(behindPlane(s.mesh, {0, 0, 11}, {0, 0, 1}).indices.size(), s.mesh.indices.size());
  // One with a hole in its surface is cut, but not closed.
  const ShownMesh open = toShow(readObj("v 0 0 0\nv 10 0 0\nv 0 10 10\nf 1 2 3\n"), kAsIs);
  EXPECT_EQ(behindPlane(open.mesh, {0, 0, 5}, {0, 0, 1}).faceEnds.size(), 1u);
}

TEST(Decimal, NumbersOfFiles) {
  const auto read = [](std::string_view s, bool d = false) { return takeDecimal(s, d); };
  EXPECT_EQ(read("12.5"), 12.5);
  EXPECT_EQ(read("-.5e-3"), -0.0005);
  EXPECT_EQ(read("1.D2", true), 100);
  EXPECT_EQ(read("+7,"), 7);
  EXPECT_TRUE(std::isnan(read("x")));
  EXPECT_TRUE(std::isnan(read("nan")));
}

TEST(ExchangeCheck, RefusesWhatIsNoStepFile) {
  for (const char* bad : {"", "hello", "ISO-10303-21;\nHEADER;\nENDSEC;\nDATA;\n#1=CARTESIAN_POINT('',(1E99,0.,0.));\nENDSEC;\nEND-ISO-10303-21;\n",
                          "ISO-10303-21;\nHEADER;\nFILE_NAME('open"}) {
    EXPECT_THROW(checkStep(bad, nullptr), Error) << bad;
  }
  EXPECT_THROW(checkedIges("", nullptr), Error);
  EXPECT_THROW(checkedIges("hello world\n", nullptr), Error);
}

}  // namespace
}  // namespace aiocad::geom
