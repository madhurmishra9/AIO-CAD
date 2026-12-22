// SPDX-License-Identifier: GPL-3.0-or-later
// Is Vulkan usable? Filament aborts the process rather than failing when it can't create a
// Vulkan device, so the viewport asks first (ADR-006, KNOWN_GAPS G13).
#pragma once

#include <string>

namespace aiocad::render {

struct VulkanProbe {
  bool usable = false;  // a loader, an instance and a physical device with Vulkan >= 1.1
  std::string detail;   // why not, or the device name
};

// Loads the Vulkan loader at run time (no SDK or import library needed) and checks for a
// device. Cached for the process after the first call. Always unusable on Apple (Metal).
const VulkanProbe& probeVulkan();

}  // namespace aiocad::render
