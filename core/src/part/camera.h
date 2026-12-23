// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace aiocad::part {

// A camera: how a point of space (mm) shows in the view.
struct Camera {
  double eye[3] = {0, 0, 0};
  double forward[3] = {0, 1, 0}, right[3] = {1, 0, 0}, up[3] = {0, 0, 1};  // unit, square to each other
  double pixelsPerUnit = 1;  // perspective: pixels per tangent; else pixels per mm
  bool perspective = true;
  double width = 0, height = 0;  // pixels
  uint32_t seq = 0;              // changes whenever the camera does
};

}  // namespace aiocad::part
