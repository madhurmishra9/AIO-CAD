// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/linetypes.h"

#include <cmath>

namespace aiocad::draw2d {

float LineType::length() const {
  float l = 0;
  for (float x : pattern) l += std::abs(x);
  return l;
}

const std::vector<LineType>& lineTypes() {
  static const std::vector<LineType> t{
      {"continuous", {}},
      {"dashed", {12.7f, -6.35f}},
      {"dotted", {0.0f, -6.35f}},
      {"dashdot", {12.7f, -6.35f, 0.0f, -6.35f}},
      {"center", {31.75f, -6.35f, 6.35f, -6.35f}},
      {"hidden", {6.35f, -3.175f}},
      {"phantom", {31.75f, -6.35f, 6.35f, -6.35f, 6.35f, -6.35f}},
      {"construction", {3.0f, -3.0f}},
  };
  return t;
}

uint8_t lineTypeIndex(std::string_view name) {
  const auto& t = lineTypes();
  for (size_t i = 0; i + 1 < t.size(); ++i) {  // not "construction": that's a flag, not a name
    if (t[i].name == name) return static_cast<uint8_t>(i);
  }
  return 0;
}

uint8_t constructionLineType() { return static_cast<uint8_t>(lineTypes().size() - 1); }

}  // namespace aiocad::draw2d
