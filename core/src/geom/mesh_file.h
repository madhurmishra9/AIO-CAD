// SPDX-License-Identifier: GPL-3.0-or-later
// STL and OBJ files (M7): meshes to look at, measure and export. Files are untrusted. No OCCT here.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "geom/mesh_data.h"
#include "progress.h"

namespace aiocad::geom {

constexpr size_t kMaxFileTriangles = 2'000'000;

struct Triangles {
  std::vector<std::array<double, 3>> points;      // each once
  std::vector<std::array<uint32_t, 3>> corners;   // counter-clockwise seen from outside; none is degenerate
};

// Throw Error(Format) with what is wrong, for the user to read; Error(Cancelled).
Triangles readStl(std::string_view bytes, Progress* progress = nullptr);  // binary or text
Triangles readObj(std::string_view text, Progress* progress = nullptr);   // its shapes as one; no materials

// 3 rows of 4: what a point is turned, scaled and moved by.
using Matrix34 = std::array<double, 12>;

struct ShownMesh {
  Mesh mesh;        // smooth where faces meet at less than 35 degrees, with the edges where they don't
  double area = 0;
  double volume = 0;    // if it is closed
  std::array<double, 3> centre{};  // of the volume, if it is closed
  bool closed = false;  // every edge has two sides that agree which way is out
};
ShownMesh toShow(const Triangles& t, const Matrix34& by, Progress* progress = nullptr);

// What of a mesh is left behind a plane, seen from its front, where its normal points (its length is
// 1). If the mesh is closed there, a second face closes the cut: faceEnds then has two.
Mesh behindPlane(const Mesh& m, const std::array<double, 3>& point, const std::array<double, 3>& normal);

}  // namespace aiocad::geom
