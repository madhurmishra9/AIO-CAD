// SPDX-License-Identifier: GPL-3.0-or-later
// The solids in STEP and IGES files (M7). Files are untrusted: exchange_check.h looks at them before
// OCCT does, and only solids that are sound afterwards come out.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <TopoDS_Shape.hxx>

#include "media/picture.h"
#include "progress.h"

namespace aiocad::geom {

struct SolidIn {
  TopoDS_Shape solid;  // in mm, where the file has it. Null: it is damaged
  std::string name;    // may be empty
  uint32_t rgba = 0;   // 0: the file doesn't say
};

struct Exchange {
  std::vector<SolidIn> solids;  // in the file's order, the same each time it is read
  size_t loose = 0;             // surfaces that enclose nothing: not imported
};
using ExchangePtr = std::shared_ptr<const Exchange>;

// Throws Error(Format) if nothing can be read, Error(Cancelled). The last file read is remembered.
// One at a time (OCCT keeps the formats' settings in one place): others wait.
ExchangePtr readExchange(const media::File& file, bool iges, Progress* progress = nullptr);

// A folder for the copy that OCCT's IGES reader wants. By default the system's.
void setScratchFolder(std::string path);

// Held while OCCT reads or writes STEP or IGES.
std::mutex& exchangeMutex();

}  // namespace aiocad::geom
