// SPDX-License-Identifier: GPL-3.0-or-later
// Sizes of faces, edges and bodies, and how two of them lie to each other.
#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "part/build.h"

namespace aiocad::part {

struct Measurement {
  // Of all that is measured together, where it applies to each: edges, faces, bodies.
  std::optional<double> length, area, volume;
  std::optional<double> radius;                 // of one round face or edge
  std::optional<std::array<double, 3>> size;    // of one or more bodies, along X, Y and Z
  std::optional<double> mass;                   // kg, if it is known what all of them are made of
  std::optional<std::array<double, 3>> centre;  // of their mass, or of their volume if none is known
  // Between two:
  std::optional<double> distance;               // the shortest
  std::array<double, 3> from{}, to{};           // where that is
  std::optional<double> angle;                  // degrees: of flat faces, inside; of lines, at most 90
  std::optional<double> axes;                   // between the axes or centres of round ones
};

// `shapes`: "face", "edge" and "body" references. Throws Error(NotFound) for one that isn't there.
// `densities`: of bodies, in kg/m³, where they are known.
Measurement measure(const PartState& state, const std::vector<ShapeRef>& shapes, const std::map<EntityId, double>& densities = {});
double volumeOf(const Solid& solid);  // mm³
// {"length": 120, "from": [x, y, z], ...}: only what there is.
std::string toJson(const Measurement& m);

}  // namespace aiocad::part
