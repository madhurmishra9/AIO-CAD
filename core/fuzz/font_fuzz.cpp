// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes fonts and text (draw2d/text). An input starting with "T" is UTF-8 text, laid out in the
// app's own fonts; any other is a font file, which is refused or draws a line in every script.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include "draw2d/text.h"
#include "error.h"
#include "media/picture.h"

using namespace aiocad;

namespace {

void layOut(const std::string& font, const std::u32string& line) {
  draw2d::Marks m;
  const double w = draw2d::layoutLine(font, line, 0.5, &m);
  if (!(w >= 0) || !std::isfinite(w)) __builtin_trap();
  for (const auto& f : m.fills) {
    if (f.empty()) __builtin_trap();
    for (const auto& ring : f) {
      if (ring.size() < 3) __builtin_trap();
      for (const auto& p : ring) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) __builtin_trap();
      }
    }
  }
  if (draw2d::lineWidth(font, line) != w) __builtin_trap();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size && data[0] == 'T') {
    const std::u32string line = draw2d::utf32({reinterpret_cast<const char*>(data) + 1, std::min<size_t>(size - 1, 300)});
    for (const char* font : {"standard", "sans", "sans-bold"}) layOut(font, line);
    return 0;
  }
  try {
    const std::string bytes(reinterpret_cast<const char*>(data), size);
    draw2d::readFontName(bytes);
    const auto kept = media::keepFile(bytes);
    layOut(kept->id, U"Ab 12 \u0915\u094D\u0937\u093F \u0628\u0633\u0645 \u05D0\u05D1 fi \u00E9e\u0301");
  } catch (const Error&) {
  }
  return 0;
}
