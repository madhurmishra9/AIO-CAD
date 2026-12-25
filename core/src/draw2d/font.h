// SPDX-License-Identifier: GPL-3.0-or-later
// Single-stroke CAD fonts in LibreCAD's .lff format (ADR-007 amendment): glyphs are polylines
// with bulges, so text is drawn through the same wide-line pipeline as the geometry.
//
// Font units: the cap height is 9 (LibreCAD's convention); text of height h scales by h / 9.
#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "geom2d/geom2d.h"

namespace aiocad::draw2d {

using Stroke = std::vector<geom2d::Vec2>;

class StrokeFont {
 public:
  static constexpr double kCapHeight = 9;

  // Parses .lff text. Throws Error(Format) on malformed glyph data.
  explicit StrokeFont(std::string_view lff);

  // The embedded fonts: "standard" (ISO 3098) and "simplex" (Hershey). Unknown names get standard.
  static const StrokeFont& named(std::string_view name);

  // One line of text in font units, from the origin along +X. Appends strokes (arcs tessellated to
  // `tolerance` font units) and returns the advance width.
  double layoutLine(std::u32string_view text, double tolerance, std::vector<Stroke>* out) const;
  double lineWidth(std::u32string_view text) const { return layoutLine(text, 1, nullptr); }
  // Distance between baselines of multi-line text, in font units.
  double lineSpacing() const { return kCapHeight * 5.0 / 3.0 * lineSpacingFactor_; }
  bool has(char32_t c) const { return glyphs_.count(c) != 0; }
  double letterSpacing() const { return letterSpacing_; }
  size_t glyphCount() const { return glyphs_.size(); }

 private:
  struct Glyph {
    std::vector<geom2d::Polyline> strokes;
    std::vector<char32_t> parts;  // composite glyphs ("C0041": include glyph U+0041)
    double width = 0;             // the right edge of the glyph's own strokes
  };
  const Glyph* find(char32_t c) const;
  double advance(char32_t c, int depth = 0) const;
  void emit(char32_t c, geom2d::Vec2 at, double tolerance, std::vector<Stroke>* out, int depth = 0) const;

  std::unordered_map<char32_t, Glyph> glyphs_;
  double letterSpacing_ = 3, wordSpacing_ = 6.75, lineSpacingFactor_ = 1;
};

// UTF-8 to code points; invalid bytes become U+FFFD.
std::u32string utf32(std::string_view utf8);

}  // namespace aiocad::draw2d
