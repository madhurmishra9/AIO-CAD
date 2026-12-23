// SPDX-License-Identifier: GPL-3.0-or-later
// Document thumbnails (`thumb.png` in .aiocad files, ADR-013): drawn on the CPU when saving, so
// they need no GPU and run in the save job. A drawing shows its 2D geometry from above; a
// document with no 2D geometry shows its boxes as an isometric wireframe.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "document/value.h"
#include "io/shaded_image.h"

namespace aiocad::io {

constexpr int kThumbnailSize = 256;
constexpr size_t kMaxThumbnailBytes = size_t(4) << 20;

// A size x size RGB PNG on white, or empty if nothing visible would be drawn.
// With solids that show, a picture of those instead (io/shaded_image.h).
std::vector<uint8_t> thumbnailPng(const std::vector<doc::Entity>& entities, int size = kThumbnailSize,
                                  const std::vector<ShadedBody>& solids = {});
// The same image as raw RGB rows, top row first (for tests).
std::vector<uint8_t> thumbnailRgb(const std::vector<doc::Entity>& entities, int size = kThumbnailSize);

// The thumbnail stored in a .aiocad file, reading only the zip directory and that member.
// Empty if the file has none (saved before M2 step 12, or an empty document). Throws Error(Io)
// if the file can't be read and Error(Format) if it isn't a zip.
std::vector<uint8_t> readThumbnail(const std::string& path);

}  // namespace aiocad::io
