// SPDX-License-Identifier: GPL-3.0-or-later
// A small shaded picture of solids, drawn on the CPU, for file thumbnails: saving works without a
// GPU and off the render thread.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "geom/mesh_data.h"

namespace aiocad::io {

struct ShadedBody {
  std::shared_ptr<const geom::Mesh> mesh;
  uint32_t rgba = 0;
};

// `size` x `size` RGB on white, from the direction the 3D view starts with, framed. Empty if there
// are no triangles.
std::vector<uint8_t> shadedRgb(const std::vector<ShadedBody>& bodies, int size);

}  // namespace aiocad::io
