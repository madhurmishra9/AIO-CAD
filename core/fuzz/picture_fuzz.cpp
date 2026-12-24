// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes reading pictures (media/picture): a damaged or hostile PNG or JPEG is refused or decoded,
// within its limits, and what is decoded has the size it says.
#include <cstddef>
#include <cstdint>

#include "error.h"
#include "media/picture.h"

using namespace aiocad;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  try {
    const auto p = media::readPicture({data, data + size});
    if (int64_t(p->width) * p->height > media::kMaxPicturePixels) __builtin_trap();
    if (int64_t(p->width) * p->height > 1'000'000) return 0;  // only slow
    for (const int most : {0, 40}) {
      media::Pixels px = media::decode(*p, most);
      if (px.rgba.size() != size_t(px.width) * size_t(px.height) * 4) __builtin_trap();
      if (most ? px.width > most || px.height > most : px.width != p->width || px.height != p->height) __builtin_trap();
      media::multiplyAlpha(px);
    }
  } catch (const Error&) {
  }
  return 0;
}
