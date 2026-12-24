// SPDX-License-Identifier: GPL-3.0-or-later
// Sheets as drawing entities (M6), for file formats other programs read: views of parts become
// lines, circles and arcs on the paper, dimensions say true sizes in their text, and leaders,
// tables and centre marks become the lines and texts they are drawn with. Views of the drawing or
// plan stay windows onto it.
#pragma once

#include <string>
#include <vector>

#include "document/value.h"
#include "draw2d/dimension.h"
#include "draw2d/drawing.h"
#include "geom2d/geom2d.h"
#include "sheet/drawing.h"

namespace aiocad::sheet {

struct SheetDrawing {
  EntityId sheet = 0;
  std::string name;
  std::string paper;     // "A3"
  geom2d::Vec2 size;     // the paper, mm
  geom2d::Box2 frame;    // inside its margins
  draw2d::DimStyle dims;
  // Owned by the sheet, in mm of paper. What is squeezed into a width has it as "fit_width": these
  // aren't for a document. An insert's fields are the texts it shows.
  std::vector<doc::Entity> entities;
  struct Window {
    EntityId view = 0;
    geom2d::Box2 paper;             // where it is on the sheet
    geom2d::Vec2 centre;            // what of the drawing is in its middle, mm
    double scale = 1;               // 1:scale
    std::vector<EntityId> hidden;   // layers it doesn't show
  };
  std::vector<Window> windows;
};

// All sheets in their order. New entities are numbered from `nextId` on.
std::vector<SheetDrawing> asDrawings(const draw2d::Scene& scene, const Options& opt, EntityId& nextId);

}  // namespace aiocad::sheet
