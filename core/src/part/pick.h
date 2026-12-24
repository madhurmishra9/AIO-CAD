// SPDX-License-Identifier: GPL-3.0-or-later
// What lies under a point of the 3D view: faces, edges and bodies, nearest first.
#pragma once

#include <map>
#include <set>
#include <vector>

#include "part/build.h"
#include "part/camera.h"

namespace aiocad::part {

struct Pick {
  EntityId body = 0;
  bool edge = false;
  size_t index = 0;           // into BodyMesh::faces or edges
  double point[3] = {0, 0, 0};  // where on it
  double depth = 0;             // mm from the eye, along the view
  double pixels = 0;            // beside the point (edges)
};

// Everything at (x, y), pixels from the top left: first the edges in sight within `tolerance` pixels
// (it is easier to tap beside an edge than on it), then faces, and edges behind them, front to
// back. A face counts once, where it is nearest. `skip`: bodies that aren't shown.
std::vector<Pick> pick(const std::map<EntityId, BodyMeshPtr>& bodies, const Camera& camera, double x, double y,
                       double tolerance, const std::set<EntityId>& skip = {});

// Which face or edge of a mesh a reference means, by its name and, where several share it, by which
// is closest to the hint. -1: none. For highlights: Solid::find() is what features go by.
int indexOf(const BodyMesh& mesh, const ShapeRef& ref);

}  // namespace aiocad::part
