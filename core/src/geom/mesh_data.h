// SPDX-License-Identifier: GPL-3.0-or-later
// A triangle + edge mesh for the 3D viewport. No OCCT here: the plan engine builds these too
// (its 3D preview), in builds without OCCT.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aiocad::geom {

struct Mesh {
  std::vector<float> positions;      // xyz per vertex
  std::vector<float> normals;        // xyz per vertex, unit length
  std::vector<uint32_t> indices;     // 3 per triangle, counter-clockwise seen from outside
  std::vector<float> edgePositions;  // xyz pairs: one line segment per 2 vertices
  // Meshes of solids: where each face's triangles and each edge's segments end, in the order of
  // part::Solid::faces() and edges(). Empty for other meshes.
  std::vector<uint32_t> faceEnds, edgeEnds;
  float boundsMin[3] = {0, 0, 0};
  float boundsMax[3] = {0, 0, 0};

  size_t triangleCount() const { return indices.size() / 3; }
  size_t edgeSegmentCount() const { return edgePositions.size() / 6; }
};

}  // namespace aiocad::geom
