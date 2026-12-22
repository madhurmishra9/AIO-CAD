// SPDX-License-Identifier: GPL-3.0-or-later
// Edits on drawings (M2 step 5): transforms and copies, trim, extend, offset and fillet.
//
// Each function works inside the open transaction if there is one; otherwise it opens one with
// `label` and commits it, so an edit is one undo step. Picks and points are in document mm.
// Entities on locked layers can't be edited (Document::commit refuses).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "document/document.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc::edit {

// Moves, rotates, scales or mirrors the entities (a similarity: circles stay circles), or copies
// of them when `copy` is set. Returns the ids of the transformed entities (the copies, in order).
// Throws Error(InvalidArgument) for non-similarities and for entities that aren't drawings.
std::vector<EntityId> transform(Document& d, const std::vector<EntityId>& ids, const geom2d::Affine& m, bool copy,
                                const std::string& label = "Transform");

// Cuts away the piece of `target` under `pick`, between its crossings with `cutters` (empty: all
// drawing entities in model space on visible layers). Returns the ids of what remains (`target`
// first if it survives in place); empty if the whole entity went.
std::vector<EntityId> trim(Document& d, EntityId target, const std::vector<EntityId>& cutters, Point pick,
                           const std::string& label = "Trim");

// Lengthens the end of `target` nearest `pick` to the first boundary (empty: all drawing entities
// in model space on visible layers). False if no boundary is in reach (nothing changes).
bool extend(Document& d, EntityId target, const std::vector<EntityId>& boundaries, Point pick,
            const std::string& label = "Extend");

// A new entity offset from `source` by `distance` (> 0) towards `side`. Returns its id.
EntityId offset(Document& d, EntityId source, double distance, Point side, const std::string& label = "Offset");

// Fillets two lines, arcs or circles with radius r >= 0. Returns the new arc's id (kNoEntity for
// radius 0).
EntityId fillet(Document& d, EntityId a, Point pickA, EntityId b, Point pickB, double r,
                const std::string& label = "Fillet");

// The kernel curves of entities, for cutting edges and boundaries: `ids`, or (empty) every
// drawing entity in model space on a visible layer, except `exclude`.
std::vector<geom2d::Curve> edges(const Document& d, const std::vector<EntityId>& ids, EntityId exclude);

}  // namespace aiocad::doc::edit
