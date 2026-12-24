// SPDX-License-Identifier: GPL-3.0-or-later
// Dimensions: what they measure, their text, and their drawn geometry (extension lines,
// dimension line or arc, arrowheads, text), all from definition points and a style: the document's,
// or one of its own (schema 9). An attached dimension's points follow its geometry (document/measure.h).
//
// Definition points (the `points` property) by kind:
//   linear:   p0, p1 the measured points; p2 on the dimension line. `rotation` is the direction
//             of the dimension line (0 horizontal, 90 vertical); the projection of p0→p1 onto it
//             is measured.
//   aligned:  p0, p1 the measured points; p2 on the dimension line, which is parallel to p0→p1.
//   angular:  p0 the vertex; p1, p2 on the two legs; p3 on the arc. The angle measured is the
//             sector between the legs that holds p3.
//   radial:   p0 the centre; p1 on the circle; p2 where the text goes.
//   diameter: p0, p1 opposite ends of a diameter; p2 where the text goes.
#pragma once

#include <string>
#include <vector>

#include "document/value.h"
#include "draw2d/font.h"

namespace aiocad::draw2d {

struct DimStyle {
  double textHeight = 2.5, arrow = 2.5, extOffset = 0.625, extBeyond = 1.25, textGap = 0.625;  // mm
  int precision = 2;
  std::string units = "mm";  // the document's units: how lengths are written
  std::string tip = "arrow", suffix, font = "standard";
  double rounding = 0, factor = 1;  // of lengths: to multiples of this many mm; times this

  // The document entity's dim_* settings and units (defaults if null), or those of a dim_style.
  static DimStyle of(const doc::Entity* document, const doc::Entity* style = nullptr);
};

// How a dimension looks: as its own style says, or else as `usual` does.
template <class Find>
DimStyle dimStyleOf(const doc::Entity& dim, const DimStyle& usual, Find&& find) {
  const auto it = dim.props.find(std::string_view("style"));
  const doc::Ref* r = it == dim.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  const doc::Entity* style = r && r->id ? find(r->id) : nullptr;
  if (!style || style->type != "dim_style") return usual;
  DimStyle s = DimStyle::of(nullptr, style);
  s.units = usual.units;
  return s;
}

// What a dimension measures: a length in mm, or an angle in degrees. NaN if its points are
// degenerate.
double dimensionValue(const doc::Entity& dim);

// A length (mm) in `units` at `precision` decimals, trailing zeros dropped, as AutoCAD's DIMZIN 8:
// "1250.5", or 12'-6.25" in ft-in, 3.5" in inches.
std::string formatLength(double mm, const std::string& units, int precision);
std::string formatAngle(double degrees, int precision);

// The dimension's text: the measured value with its prefix (R, Ø), or the override, in which
// "<>" stands for the measured value.
std::string dimensionText(const doc::Entity& dim, const DimStyle& style);

// Rows of text above a dimension line are this many text heights apart.
inline constexpr double kDimTextRow = 1.6;
// How far off the line the text of row 1, 2... goes, before the gap: `above` it, where its
// baseline is this side, or below it, where its top is.
double dimTextOffset(double row, bool above, double height);

// The drawn geometry, world mm, arcs tessellated to `tolerance`. Arrowheads are filled with
// strokes spaced for that tolerance. With `texts`, the text isn't stroked: it is added there as
// text entities (position, height, rotation, text, alignment) instead. The text of a linear or
// aligned dimension that is wider than the dimension goes off the line with a leader, away from
// what is measured: in the first row, or the automatic dimensions' "text_row".
std::vector<Stroke> dimensionStrokes(const doc::Entity& dim, const DimStyle& style, double tolerance,
                                     std::vector<doc::Entity>* texts = nullptr);

}  // namespace aiocad::draw2d
