// SPDX-License-Identifier: GPL-3.0-or-later
// A sketch as a drawing of its own (M8), e.g. for a laser cutter: what is on it in its own
// coordinates, without construction lines, dimensions and constraints.
#pragma once

#include <memory>

#include "document/document.h"

namespace aiocad::doc {

// With the layers, line types and fonts of the document. Throws Error(NotFound) if it isn't a sketch,
// Error(InvalidArgument) if nothing is drawn on it.
std::unique_ptr<Document> sketchAsDrawing(const Document& d, EntityId sketch);

}  // namespace aiocad::doc
