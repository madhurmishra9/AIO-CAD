// SPDX-License-Identifier: GPL-3.0-or-later
// Other programs' 3D files, as far as they are read without OCCT: STL, OBJ, and what STEP and IGES
// files are checked for before OCCT gets them. The first byte says which.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "error.h"
#include "geom/exchange_check.h"
#include "geom/mesh_file.h"

using namespace aiocad::geom;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size == 0) return 0;
  const std::string_view rest(reinterpret_cast<const char*>(data) + 1, size - 1);
  try {
    switch (data[0] % 4) {
      case 0:
      case 1: {
        const Triangles t = data[0] % 4 ? readObj(rest) : readStl(rest);
        for (const auto& c : t.corners) {
          for (const uint32_t p : c) {
            if (p >= t.points.size()) std::abort();
          }
        }
        const ShownMesh s = toShow(t, {0, -2, 0, 5, 2, 0, 0, 6, 0, 0, 2, 7});
        for (const uint32_t i : s.mesh.indices) {
          if (3 * size_t(i) + 2 >= s.mesh.positions.size()) std::abort();
        }
        if (s.mesh.normals.size() != s.mesh.positions.size() || s.mesh.indices.size() != 3 * t.corners.size()) std::abort();
        break;
      }
      case 2: checkStep(rest, nullptr); break;
      case 3: checkedIges(rest, nullptr); break;
    }
  } catch (const aiocad::Error&) {
  }
  return 0;
}
