// SPDX-License-Identifier: GPL-3.0-or-later
// The .aiocad document format (ADR-013). A zip archive holding:
//   manifest.json   {"format": "aiocad", "schema": 1, "app": "<version>"}
//   document.json   {"next_id": N, "entities": [{"id", "type", "name", "props": {name: {kind: value}},
//                                                  "exprs": {name: "expression"} (optional)}]}
//   media/<id>      the pictures as they are (PNG, JPEG), named by their SHA-256 (schema 7);
//                   files that parts and meshes were imported from (schema 8)
// Also thumb.png (io/thumbnail.h), which loading ignores. Solids aren't stored
// (ADR-021).
// Files are untrusted input: sizes are bounded, everything is validated, and unknown or newer
// formats are rejected with a readable error.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "document/document.h"
#include "io/shaded_image.h"
#include "progress.h"

namespace aiocad::io {

// 2: M2 drawing entities; 3: M3 plan objects, hatches; 4: M4 constraints; 5: M5 parts;
// 6: M6 sheets; 7: M6b buildings (ADR-013)
constexpr int kSchemaVersion = 9;

struct LoadLimits {
  size_t maxFileBytes = size_t(512) << 20;   // whole archive
  size_t maxEntryBytes = size_t(512) << 20;  // any one uncompressed member
  size_t maxEntries = 10'000;                // zip members
  size_t maxPictureBytes = size_t(1) << 30;  // all pictures together; one more is left out
  size_t maxImportedBytes = size_t(1) << 29;  // the same for imported files
  size_t maxEntities = 5'000'000;
  int maxJsonDepth = 32;
};

// Serialises a snapshot to the bytes of a .aiocad file.
// `solids`: for the thumbnail; without them it shows the drawing, if there is one.
std::vector<uint8_t> serialize(const doc::SaveSnapshot& snap, Progress* progress = nullptr,
                               const std::vector<ShadedBody>& solids = {});
// Parses .aiocad bytes. Throws Error(Format) for anything malformed, unsupported or newer.
std::unique_ptr<doc::Document> deserialize(const uint8_t* data, size_t size, const LoadLimits& limits = {},
                                           Progress* progress = nullptr);

// A zip archive of these files: names (UTF-8) and what is in them.
std::vector<uint8_t> zipOf(const std::vector<std::pair<std::string, std::string>>& files);

// document.json alone (used by deserialize; exposed for tests and the JSON fuzzer).
std::string documentJson(const doc::SaveSnapshot& snap, Progress* progress = nullptr);
std::unique_ptr<doc::Document> documentFromJson(std::string_view json, int schema, const LoadLimits& limits = {},
                                                Progress* progress = nullptr);

// Crash-safe save (atomic_file.h); marks the document saved at the snapshot's position.
// Cancellation is honoured until the file is written; after that the save completes.
void saveFile(doc::Document& doc, const std::string& path, Progress* progress = nullptr,
              const std::vector<ShadedBody>& solids = {});
std::unique_ptr<doc::Document> loadFile(const std::string& path, const LoadLimits& limits = {},
                                        Progress* progress = nullptr);

}  // namespace aiocad::io
