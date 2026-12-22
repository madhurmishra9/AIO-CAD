// SPDX-License-Identifier: GPL-3.0-or-later
// Writes valid seed inputs for the fuzzers: aiocad_fuzz_seed <corpus-dir>
#include <cstdio>
#include <fstream>
#include <string>

#include "document/document.h"
#include "io/aiocad_file.h"

using namespace aiocad::doc;

namespace {

void write(const std::string& path, const std::string& bytes) {
  std::ofstream(path, std::ios::binary) << bytes;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <corpus-dir>\n", argv[0]);
    return 2;
  }
  const std::string dir = argv[1];
  Document empty;
  Document full;
  full.begin("seed");
  const EntityId l = full.create("layer", "Walls");
  full.set(l, "colour", Colour{0x112233FF});
  for (int i = 0; i < 3; ++i) {
    const EntityId b = full.create("box");
    full.set(b, "width", 10.0 + i);
    full.set(b, "x", -5.5 * i);
    full.set(b, "layer", Ref{l});
  }
  full.set(kDocumentEntity, "units", std::string("ft-in"));
  full.rename(kDocumentEntity, "Seed ⌂");
  full.commit();
  int n = 0;
  for (const Document* d : {&empty, &full}) {
    const auto snap = d->snapshotForSave();
    const auto bytes = aiocad::io::serialize(snap);
    write(dir + "/load/seed" + std::to_string(n) + ".aiocad", std::string(bytes.begin(), bytes.end()));
    write(dir + "/json/seed" + std::to_string(n) + ".json", aiocad::io::documentJson(snap));
    ++n;
  }
  return 0;
}
