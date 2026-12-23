// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes DXF import (the token pre-pass, libdxfrw and the adapter), and export of what was
// imported. Any outcome other than a document or an aiocad::Error is a bug.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "error.h"
#include "io/dxf.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const std::string out = "/tmp/aiocad_dxf_fuzz_" + std::to_string(getpid()) + ".dxf";
  try {
    auto r = aiocad::io::importDxf(std::string_view(reinterpret_cast<const char*>(data), size));
    // What was imported exports, and the export imports again.
    for (const char* v : {"AC1027", "AC1009"}) {
      aiocad::io::exportDxf(*r.document, out, v);
      (void)aiocad::io::importDxfFile(out);
    }
  } catch (const aiocad::Error&) {
  }
  return 0;
}
