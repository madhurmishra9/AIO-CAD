// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the handle remapping of DXF export (M3: content preserved in full). Whatever a file
// holds, the export of its import must give every record its own handle and every reference a
// record of the file (or none): anything else aborts.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "error.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_tokens.h"

namespace dxf = aiocad::io::dxf;

namespace {

[[noreturn]] void fail(const std::string& what) {
  std::fprintf(stderr, "dxf_refs_fuzz: %s\n", what.c_str());
  std::abort();
}

void check(const std::string& path) {
  const std::vector<uint8_t> bytes = aiocad::io::readFile(path, 1u << 30);
  const dxf::Tokens t = dxf::tokenize(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  std::set<uint32_t> handles;
  for (const auto& r : t.records) {
    bool own = true;
    for (const auto& g : r.groups) {
      if (g.code == 0) own = true;
      if (own && (g.code == 5 || (g.code == 105 && r.type == "DIMSTYLE"))) {
        own = false;
        if (!handles.insert(dxf::parseHandle(dxf::trimmed(g.value))).second) fail("duplicate handle " + g.value);
      }
    }
  }
  for (const auto& r : t.records) {
    for (const auto& g : r.groups) {
      if (dxf::valueType(g.code) != dxf::ValueType::Handle || (g.code == 105 && r.type == "DIMSTYLE")) continue;
      const std::string v = dxf::trimmed(g.value);
      if (v != "0" && !handles.count(dxf::parseHandle(v))) fail(r.type + " " + std::to_string(g.code) + " " + v);
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const std::string out = "/tmp/aiocad_dxf_refs_fuzz_" + std::to_string(getpid()) + ".dxf";
  std::unique_ptr<aiocad::doc::Document> doc;
  std::string version;
  try {
    auto r = aiocad::io::importDxf(std::string_view(reinterpret_cast<const char*>(data), size));
    doc = std::move(r.document);
    version = r.report.version;
  } catch (const aiocad::Error&) {
    return 0;
  }
  // In the file's own version (where kept data is written) and the latest.
  for (const std::string v : {version, std::string("AC1027")}) {
    if (v != "AC1015" && v != "AC1018" && v != "AC1021" && v != "AC1024" && v != "AC1027" && v != "AC1032") continue;
    try {
      aiocad::io::exportDxf(*doc, out, v);
    } catch (const aiocad::Error&) {
      continue;
    }
    check(out);
  }
  return 0;
}
