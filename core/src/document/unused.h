// SPDX-License-Identifier: GPL-3.0-or-later
// Layers, blocks, dimension styles and fonts that nothing in a document uses (M8).
#pragma once

#include <vector>

#include "document/document.h"

namespace aiocad::doc {

// Ascending ids. What only an unused block uses is unused too. Layer "0" and the current layer never
// are, nor is a block with something on a locked layer.
std::vector<EntityId> unused(const Document& d);

// Removes those of `ids` that are unused, blocks with what is in them, in the open transaction or one of
// its own. A layer that a block uses which stays, stays too. How many went.
size_t purge(Document& d, const std::vector<EntityId>& ids, const std::string& label);

}  // namespace aiocad::doc
