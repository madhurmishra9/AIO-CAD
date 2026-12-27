// SPDX-License-Identifier: GPL-3.0-or-later
// Copy and paste (ADR-028). What is copied is a small document of its own, with all that the objects need:
// layers, blocks and what is in them, dimension styles, fonts, pictures and variables. One way of taking
// objects from one document into another serves both directions.
#pragma once

#include <memory>
#include <vector>

#include "document/document.h"
#include "geom2d/geom2d.h"

namespace aiocad::plan {

using doc::EntityId;

struct Copied {
  std::unique_ptr<doc::Document> clip;  // not dirty, no history
  std::vector<EntityId> objects;        // those of `ids` that are in it
  size_t left = 0;                      // how many aren't: views, what is on them, doors without their wall
};
// Drawing entities and plan objects, with the constraints and groups that are wholly among them. A wall
// brings its openings. Throws Error(InvalidArgument) if none of `ids` can be copied.
Copied copyObjects(const doc::Document& d, const std::vector<EntityId>& ids);

struct Pasted {
  std::vector<EntityId> objects;
  size_t left = 0;  // what can't be in `space`: walls on a sheet, texts in a sketch
};
// Puts everything in a clip into `d`, moved by `by`, onto the drawing (kNoEntity), a floor, a sheet or a
// sketch. Layers go by name, and stay as they are in `d`; blocks and dimension styles do if they are the
// same there, else they become new ones ("Name 2"). A size computed from variables stays so if those are
// here with the same values and the units are the same; else it keeps its value. One transaction, or part
// of the open one. Throws Error(InvalidArgument) if nothing of it can be there.
Pasted paste(doc::Document& d, const doc::Document& clip, EntityId space, geom2d::Vec2 by,
             const std::string& label = "Paste");

}  // namespace aiocad::plan
