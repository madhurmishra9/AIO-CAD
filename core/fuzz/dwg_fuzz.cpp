// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes DWG import (libdxfrw's DWG reader and the adapter), and DWG export of what was
// imported. Any outcome other than a document or an aiocad::Error is a bug.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "error.h"
#include "io/dxf.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const std::string out = "/tmp/aiocad_dwg_fuzz_" + std::to_string(getpid()) + ".dwg";
  try {
    auto r = aiocad::io::importDwg(std::string_view(reinterpret_cast<const char*>(data), size));
    // What was imported exports, and the export imports again.
    aiocad::io::exportDwg(*r.document, out, "AC1015");
    (void)aiocad::io::importDwgFile(out);
  } catch (const aiocad::Error&) {
  }
  return 0;
}
