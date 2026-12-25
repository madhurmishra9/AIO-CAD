// SPDX-License-Identifier: GPL-3.0-or-later
// Lines of text in any script (ADR-026): stroke fonts and outline fonts side by side, right-to-left
// text in its order, letters joined and stacked as their script asks.
//
// A font is named "standard" or "simplex" (stroke fonts), "sans" or "sans-bold" (Noto Sans), or by
// the checksum of a font file in the document (media::keepFile). A letter the font lacks is taken
// from the fonts that come with the app. Units are the stroke fonts' (font.h): capitals are 9 high.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "document/document.h"
#include "draw2d/fill.h"
#include "draw2d/font.h"

namespace aiocad::draw2d {

// Appends one line from the origin along +X, curves within `tolerance`, and returns its width.
double layoutLine(std::string_view font, std::u32string_view line, double tolerance, Marks* out);
inline double lineWidth(std::string_view font, std::u32string_view line) { return layoutLine(font, line, 1, nullptr); }

// How far apart the baselines of these lines are.
double lineSpacing(std::string_view font, const std::vector<std::u32string>& lines);

// Whether a font of the document could be read, and the fonts that come with the app by name.
bool isOutlineFont(std::string_view font);

// Whether the stroke fonts have all its letters: other programs' own do not have more.
bool inStrokes(std::string_view utf8);

// Checks a font file, which may be anything, and returns the name it gives itself ("" if none).
// Throws Error(Format) if it isn't a TrueType or OpenType font with outlines.
std::string readFontName(std::string_view bytes);

inline constexpr std::size_t kMaxFontBytes = 32u << 20;
// The `font` entity of a font file, made in the open transaction if the document has none of it.
doc::EntityId addFont(doc::Document& d, std::string bytes, const std::string& file);

}  // namespace aiocad::draw2d
