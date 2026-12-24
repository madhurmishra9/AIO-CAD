// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures in a document (M6b): PNG and JPEG files as they are, named by their checksum, so each is
// kept once however often it is placed. Untrusted input: their size is bounded before anything is
// decoded.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aiocad::media {

constexpr size_t kMaxPictureBytes = size_t(32) << 20;
constexpr int64_t kMaxPicturePixels = 40'000'000;

struct Picture {
  std::string id;              // the SHA-256 of `bytes`, 64 hexadecimal digits
  std::vector<uint8_t> bytes;  // the file
  bool jpeg = false;           // else PNG
  int width = 0, height = 0;   // as it is seen: a photo the right way up
  int turn = 1;                // how a photo is stored: its EXIF orientation, 1-8
  int components = 0;          // of a JPEG: 1 (grey), 3 (colour) or 4 (inks)
};
using PicturePtr = std::shared_ptr<const Picture>;

// Where in a picture, 0-1 from the left and from the top. A photo stored with an EXIF orientation is
// seen turned: seenAt takes a place in it as stored to where that is seen, storedAt back.
struct Spot {
  double x = 0, y = 0;
};
Spot seenAt(int turn, Spot stored);
Spot storedAt(int turn, Spot seen);

// Throws Error(Format) if the bytes aren't a PNG or JPEG within the limits.
PicturePtr readPicture(std::vector<uint8_t> bytes);

// sRGB with straight alpha, the top row first.
struct Pixels {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
};
// Decoded, the right way up. `most` > 0: shrunk by a whole number until neither side is longer.
// Throws Error(Format) if the picture is damaged.
Pixels decode(const Picture& p, int most = 0);

// Colours multiplied by their alpha, in linear light, as drawing them needs.
void multiplyAlpha(Pixels& p);

// A file that parts or meshes were imported from, as it is. Whoever reads it checks what is in it.
constexpr size_t kMaxFileBytes = size_t(64) << 20;
struct File {
  std::string id;  // as a picture's
  std::string bytes;
};
using FilePtr = std::shared_ptr<const File>;
FilePtr keepFile(std::string bytes);  // throws Error(Format) if it is empty or too large
// A file someone still keeps, by its name; null if nobody does. (For fonts: a text knows only the
// name of its font, and the same name is the same file in every document.)
FilePtr findFile(const std::string& id);

std::string sha256(const uint8_t* data, size_t size);  // hexadecimal

}  // namespace aiocad::media
