// SPDX-License-Identifier: GPL-3.0-or-later
// Dimensions a view of a part starts with (M6): its overall size, and its holes with their diameters
// and places. A start to be edited, not a finished drawing.
#pragma once

#include <vector>

#include "document/document.h"
#include "sheet/part_view.h"

namespace aiocad::sheet {

// Puts them on `view`, leaving out what is there already; what was made. One transaction, or part of
// the open one. Throws Error(InvalidArgument) if the view shows lengths shortened.
std::vector<doc::EntityId> autoDimensions(doc::Document& d, doc::EntityId view, const PartView& part);

}  // namespace aiocad::sheet
