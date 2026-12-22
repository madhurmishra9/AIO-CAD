// SPDX-License-Identifier: GPL-3.0-or-later
#include <nlohmann/json.hpp>

#include "io/dxf.h"

namespace aiocad::io {

std::string DxfReport::toJson() const {
  nlohmann::json j;
  j["version"] = version;
  j["converted"] = converted;
  j["kept"] = kept;
  j["left_out"] = leftOut;
  j["notes"] = notes;
  return j.dump();
}

}  // namespace aiocad::io
