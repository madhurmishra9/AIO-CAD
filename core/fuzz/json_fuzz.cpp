// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes document.json parsing and validation directly (no zip layer, so mutations reach the
// JSON and schema checks far more often than through load_fuzz).
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "error.h"
#include "io/aiocad_file.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  try {
    auto doc = aiocad::io::documentFromJson(std::string_view(reinterpret_cast<const char*>(data), size), aiocad::io::kSchemaVersion);
    const std::string json = aiocad::io::documentJson(doc->snapshotForSave());
    auto again = aiocad::io::documentFromJson(json, aiocad::io::kSchemaVersion);
    if (again->snapshot() != doc->snapshot()) __builtin_trap();
  } catch (const aiocad::Error&) {
  }
  return 0;
}
