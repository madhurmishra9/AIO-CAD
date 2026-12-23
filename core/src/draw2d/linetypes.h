// SPDX-License-Identifier: GPL-3.0-or-later
// Line types (dash patterns) for drawings. Lengths are mm at a line type scale of 1, as in
// AutoCAD's acadiso.lin: > 0 a dash, < 0 a gap, 0 a dot.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace aiocad::draw2d {

struct LineType {
  std::string_view name;
  std::vector<float> pattern;  // empty: continuous
  float length() const;        // one repeat
};

constexpr int kMaxPatternEntries = 6;

// Index 0 is "continuous"; the named types follow doc::lineTypes(); the last is the pattern for
// construction geometry.
const std::vector<LineType>& lineTypes();
uint8_t lineTypeIndex(std::string_view name);  // unknown names: 0 (continuous)
uint8_t constructionLineType();

}  // namespace aiocad::draw2d
