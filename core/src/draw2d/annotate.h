// SPDX-License-Identifier: GPL-3.0-or-later
// Leaders, centre marks, tables and fields (M6) as strokes and fills, in the coordinates they are
// given in.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "document/value.h"
#include "draw2d/fill.h"
#include "draw2d/font.h"

namespace aiocad::draw2d {

struct Marks {
  std::vector<Stroke> strokes;
  std::vector<Polygon> fills;
};

// With `texts`, the text isn't stroked: it is added there as text entities. One that must be squeezed
// into a width has that as "fit_width".
// Points, a tip and a text beside its end.
Marks leaderMarks(const doc::Entity& e, double tolerance, std::vector<doc::Entity>* texts = nullptr);
// A cross with its arms `beyond` the circle, or a line as far beyond its ends.
std::vector<Stroke> centreStrokes(const doc::Entity& e, double beyond);
// Its lines and texts. A text too long for its cell is squeezed into it; numbers stand on the right.
std::vector<Stroke> tableStrokes(const doc::Entity& e, double tolerance, std::vector<doc::Entity>* texts = nullptr);
// A field of a block. `values`: an insert's (name, text, name, text...), or null. `texts`: what
// "{scale}" and the like stand for, or null: they stay as they are.
std::vector<Stroke> fieldStrokes(const doc::Entity& e, const doc::Strings* values, const std::map<std::string, std::string>* texts,
                                 double tolerance);
// The text a field shows, and a text with what stands in braces filled in. Unknown names stay.
std::string fieldText(const doc::Entity& e, const doc::Strings* values, const std::map<std::string, std::string>* texts);
std::string filled(const std::string& text, const std::map<std::string, std::string>& texts);

// A text entity, with what isn't said as it is by default (no layer, no id).
doc::Entity textEntity(std::string text, geom2d::Vec2 at, double height, double rotation, const char* halign, const char* valign,
                       std::string font = "standard");

// How wide a line of text is, mm.
double textWidth(const std::string& text, double height, const std::string& font = "standard");

}  // namespace aiocad::draw2d
