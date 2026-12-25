// SPDX-License-Identifier: GPL-3.0-or-later
// Meshes with names and colours for renderers and other 3D programs (M8): glTF and OBJ. No OCCT here.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "geom/mesh_data.h"
#include "progress.h"

namespace aiocad::geom {

// Millimetres, z up.
struct SceneFile {
  struct Shape {
    std::shared_ptr<const Mesh> mesh;  // its edges aren't written
    uint32_t rgba = 0x808080FF;        // sRGB, as it is shown
    bool open = false;                 // seen from both sides
  };
  // A shape in its place. Several may show the same one.
  struct Object {
    std::string name;
    int shape = 0;
    int group = -1;  // in `groups`: a floor, or an assembly
    std::array<double, 3> at{};
    std::array<double, 4> turn{0, 0, 0, 1};  // a unit quaternion: x, y, z, w
  };
  std::string title;
  std::vector<Shape> shapes;
  std::vector<std::string> groups;
  std::vector<Object> objects;

  size_t triangles() const;  // of all objects
};

// glTF 2.0 in one file (.glb): in metres and y up, as glTF wants it. Throws Error(Geometry), Error(Cancelled).
std::vector<uint8_t> toGlb(const SceneFile& scene, Progress* progress = nullptr);

struct ObjFiles {
  std::string obj, mtl;
};
// Wavefront OBJ, in mm and z up, and the colours it asks for under `mtlName`.
ObjFiles toObj(const SceneFile& scene, const std::string& mtlName, Progress* progress = nullptr);

}  // namespace aiocad::geom
