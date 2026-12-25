// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/png.h"

#include <miniz.h>

#include <cmath>

#include "error.h"

namespace aiocad::io {

std::vector<uint8_t> encodePng(const uint8_t* pixels, int w, int h, int channels, double dpi) {
  size_t len = 0;
  void* png = tdefl_write_image_to_png_file_in_memory_ex(pixels, w, h, channels, &len, MZ_DEFAULT_LEVEL, MZ_FALSE);
  if (!png) throw Error(ErrorKind::Internal, "PNG encoding failed");
  std::vector<uint8_t> out(static_cast<uint8_t*>(png), static_cast<uint8_t*>(png) + len);
  mz_free(png);
  if (dpi > 0) {
    // Its size on paper: a pHYs chunk after the header (8 bytes of signature, 25 of IHDR).
    const auto perMetre = uint32_t(std::lround(dpi / 0.0254));
    std::vector<uint8_t> chunk{0, 0, 0, 9, 'p', 'H', 'Y', 's'};
    const auto put = [&](uint32_t v) {
      for (int shift : {24, 16, 8, 0}) chunk.push_back(uint8_t(v >> shift));
    };
    put(perMetre), put(perMetre);
    chunk.push_back(1);
    put(uint32_t(mz_crc32(MZ_CRC32_INIT, chunk.data() + 4, chunk.size() - 4)));
    out.insert(out.begin() + 33, chunk.begin(), chunk.end());
  }
  return out;
}

}  // namespace aiocad::io
