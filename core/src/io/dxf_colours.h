// SPDX-License-Identifier: GPL-3.0-or-later
// DXF colours: the AutoCAD Color Index (ACI) and AIO-CAD's RGBA colours.
#pragma once

#include <cstdint>

namespace aiocad::io::dxf {

extern const uint32_t kAciRgb[256];  // 0xRRGGBB; [0] unused

// The ACI colour with exactly this RGB (0xRRGGBB), or 0 if there is none.
int aciOf(uint32_t rgb);

}  // namespace aiocad::io::dxf
