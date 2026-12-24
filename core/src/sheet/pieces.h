// SPDX-License-Identifier: GPL-3.0-or-later
// What sheets are drawn from, shared by the drawing (drawing.cpp: strokes) and the conversion to
// drawing entities (to_drawing.cpp: lines, texts). Internal to core/src/sheet.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "document/value.h"
#include "draw2d/drawing.h"
#include "sheet/part_view.h"

namespace aiocad::sheet {

// Line widths on paper, mm (ISO 128: the 0.35 group).
constexpr float kThick = 0.35f, kThin = 0.18f, kFrame = 0.5f;
constexpr uint32_t kBlack = 0x000000FF;

// What a window shows of a stroke or an area, added to `out`.
void clipStroke(const draw2d::Stroke& s, const geom2d::Box2& window, std::vector<draw2d::Stroke>& out);
void clipFill(const draw2d::Polygon& f, const geom2d::Box2& window, std::vector<draw2d::Polygon>& out);

// Lines, areas and texts of one style, in mm of paper.
struct Mark {
  uint32_t rgba = kBlack;
  float weight = 0;  // mm
  uint8_t lineType = 0;
  std::vector<draw2d::Stroke> strokes = {};
  std::vector<draw2d::Polygon> fills = {};
  std::vector<doc::Entity> texts = {};
};
// "A-A  1:5" under a view; nothing if it has no caption.
std::vector<Mark> captionOf(const doc::Entity& view, const geom2d::Box2& area, double height);
// Where a section is cut, on the view it is cut from.
std::vector<Mark> cutMarks(const doc::Entity& section, const doc::Entity& parent, double height);

// Cut faces are hatched: the direction (degrees) and distance (mm) of the lines, by body.
std::map<doc::EntityId, size_t> bodiesCut(const PartView& part);
std::pair<double, double> hatchOf(size_t body, const geom2d::Box2& area);

// A dimension, leader or centre mark where it is on paper, a dimension's text with the size it
// measures, and that of a hole's note. Other things as they are.
struct Placed {
  doc::Entity entity;
  bool lost = false;  // what it measured is gone
};
Placed placedOnSheet(const draw2d::Scene& scene, const doc::Entity& sheet, const doc::Entity& given, const PartViews* parts);
// "4 × ⌀5.5 THRU", and what its head is on a line below. `times`: how many of them there are.
std::string holeNote(const doc::Entity& hole, int times, const draw2d::DimStyle& style);
// A table that fills itself from the document, with its cells; nothing for one that doesn't.
std::optional<doc::Entity> filledIn(const draw2d::Scene& scene, const doc::Entity& table, const PartViews* parts);
bool drawnThin(const draw2d::Scene& scene, const doc::Entity& e);

}  // namespace aiocad::sheet
