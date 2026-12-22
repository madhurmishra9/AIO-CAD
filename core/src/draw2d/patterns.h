// SPDX-License-Identifier: GPL-3.0-or-later
// The named hatch patterns (ADR-007 amendment): line families converted from LibreCAD's pattern
// tiles by tools/gen_hatch_patterns.py (GPL-2.0-or-later data, see third_party/LICENSES.md).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "draw2d/fill.h"

namespace aiocad::draw2d {

struct HatchPattern {
  std::string name;  // upper case, as DXF names them
  std::vector<PatternFamily> families;  // pattern units (LibreCAD tiles are about 100 units)
  double suggestedScale = 1;  // for a millimetre drawing at 1:100
};

// All of them, in display order. SOLID is not a pattern: it fills.
const std::vector<HatchPattern>& hatchPatterns();
// By name, ignoring case; null if unknown.
const HatchPattern* hatchPattern(std::string_view name);
// The families at a hatch's scale and angle (degrees), about the origin as DXF does.
std::vector<PatternFamily> placed(const std::vector<PatternFamily>& families, double scale, double angleDeg);
// As DXF and the `pattern_lines` property store them (see parsePatternLines).
std::vector<double> patternNumbers(const std::vector<PatternFamily>& families);

}  // namespace aiocad::draw2d
