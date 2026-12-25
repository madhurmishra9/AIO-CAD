// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace aiocad::io {

// A PNG file of w x h pixels, top row first, `channels` bytes each (1, 3 or 4). `dpi`: the resolution
// said in the file; 0: none.
std::vector<uint8_t> encodePng(const uint8_t* pixels, int w, int h, int channels, double dpi = 0);

}  // namespace aiocad::io
