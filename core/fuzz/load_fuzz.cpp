// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the whole .aiocad loader (zip + manifest + document.json + validation). Any outcome other
// than a document or an aiocad::Error is a bug: crashes, sanitizer reports, other exceptions.
#include <cstddef>
#include <cstdint>

#include "document/document.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "plan/link.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  aiocad::io::LoadLimits limits;
  limits.maxFileBytes = 1 << 20;  // keep iterations fast; the limit checks themselves are unit-tested
  limits.maxEntryBytes = 4 << 20;
  try {
    auto doc = aiocad::io::deserialize(data, size, limits);
    // A loaded document must save again and load back to the same state.
    const auto snap = doc->snapshotForSave();
    const auto bytes = aiocad::io::serialize(snap);
    auto again = aiocad::io::deserialize(bytes.data(), bytes.size());
    if (again->snapshot() != doc->snapshot()) __builtin_trap();
    // As a linked drawing, twice; what has something drawn in it can always be shown.
    aiocad::doc::Document here;
    here.begin("link");
    aiocad::doc::EntityId block = 0;
    try {
      block = aiocad::plan::link(here, 0, "x", "x.aiocad", "", *doc);
    } catch (const aiocad::Error&) {
      here.abort();
      return 0;
    }
    here.commit();
    const auto first = here.snapshot();
    here.begin("again");
    aiocad::plan::link(here, block, "x", "x.aiocad", "", *doc);
    here.commit();
    if (here.snapshot().size() != first.size()) __builtin_trap();
  } catch (const aiocad::Error&) {
  }
  return 0;
}
