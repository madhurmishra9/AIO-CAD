// SPDX-License-Identifier: GPL-3.0-or-later
// Triangle + edge mesh produced from B-rep shapes for rendering.
#pragma once

#include <cstdint>
#include <vector>

#include <TopoDS_Shape.hxx>

#include "progress.h"

namespace aiocad::geom {

struct Mesh {
  std::vector<float> positions;      // xyz per vertex
  std::vector<float> normals;        // xyz per vertex, unit length
  std::vector<uint32_t> indices;     // 3 per triangle, counter-clockwise seen from outside
  std::vector<float> edgePositions;  // xyz pairs: one line segment per 2 vertices
  float boundsMin[3] = {0, 0, 0};
  float boundsMax[3] = {0, 0, 0};

  size_t triangleCount() const { return indices.size() / 3; }
  size_t edgeSegmentCount() const { return edgePositions.size() / 6; }
};

struct MeshParams {
  double linearDeflection = 0.1;   // mm
  double angularDeflection = 0.5;  // rad
};

// Triangulates every face and polygonises every edge of the shape. Reports progress and honours
// cancellation (Error(Cancelled)) through `progress`, also inside OCCT's mesher.
// Throws aiocad::Error on failure.
Mesh meshShape(const TopoDS_Shape& shape, const MeshParams& params = {}, Progress* progress = nullptr);

// A box of size w*h*d (mm) centred at the origin.
TopoDS_Shape makeBox(double w, double h, double d);
// A box with its minimum corner at (x, y, z): width along X, depth along Y, height along Z.
TopoDS_Shape makeBoxAt(double x, double y, double z, double width, double depth, double height);

double volume(const TopoDS_Shape& shape);

}  // namespace aiocad::geom
