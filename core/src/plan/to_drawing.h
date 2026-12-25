// SPDX-License-Identifier: GPL-3.0-or-later
// Plan to Draft (M3): a plan as ordinary drawing entities. Every plan object becomes what its
// symbol is drawn with: walls their cut faces (lines) and poché (hatches), openings their
// leaves, swings, sills and glass (lines and arcs), columns their outline and fill, rooms their
// name and area (text), plots and setbacks (lines, polylines), north arrows (a circle, an arrow
// and an N), and the automatic dimensions (linear dimensions). They go on the usual layers:
// A-WALL, A-WALL-PATT, A-DOOR, A-GLAZ, A-COLS, A-AREA-IDEN, C-PROP, A-ANNO-SYMB, A-ANNO-DIMS.
// Everything else (Draft entities, library blocks and inserts, variables) is copied as it is.
// *Export as drawing* opens the result; DXF and PDF export of a plan go through it.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "document/document.h"
#include "plan/plan.h"

namespace aiocad::plan {

struct DrawingExport {
  std::unique_ptr<doc::Document> document;  // not dirty, no history
  size_t planObjects = 0;                    // plan objects converted
  size_t entities = 0;                       // drawing entities made from them
  std::map<EntityId, geom2d::Vec2> floors;   // how far each floor above or below lies from its place
};

// Or floors: anything that other programs can't have as it is.
bool hasPlanObjects(const std::vector<doc::Entity>& entities);
// Every floor above or below the ground floor becomes a block with its name, placed to the right of
// what is there. With `only`, that floor alone is the drawing (0: the ground floor), without sheets.
DrawingExport asDrawing(const doc::Document& d);
DrawingExport asDrawing(std::vector<doc::Entity> entities, EntityId nextId, std::optional<EntityId> only = {});

}  // namespace aiocad::plan
