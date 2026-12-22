// SPDX-License-Identifier: GPL-3.0-or-later
// Definitions of the opaque C ABI handle types, shared by the capi translation units.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "document/document.h"

struct ac_document {
  std::shared_ptr<aiocad::doc::Document> impl;
};

struct ac_bytes {
  std::vector<uint8_t> data;
};
