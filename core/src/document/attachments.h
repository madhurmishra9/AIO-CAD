// SPDX-License-Identifier: GPL-3.0-or-later
// What editing tools do with constraints and attached dimensions (ADR-020; the table in
// docs/plans/M4.md). Everything here works inside the open transaction.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "document/anchors.h"
#include "document/document.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc::edit {

// Is anything that constrains it attached to `id`?
bool constrained(const Document& d, EntityId id);

// Adds a constraint unless the same one is there already.
void addRule(Document& d, const char* kind, Anchors anchors);

// Copies of `originals` were made (original -> copy) and moved by `m`: constraints whose geometry
// was all copied are copied too, and copied dimensions and hatches are attached to the copies.
// Horizontal and vertical swap on a quarter turn, and are left out at other angles.
// `attached` is what attachmentsOf(d, the originals) found, before there were any copies.
using Attached = std::map<EntityId, Entity>;
Attached attachmentsOf(const Document& d, const std::set<EntityId>& originals);
void copyAttachments(Document& d, const Attached& attached, const std::map<EntityId, EntityId>& copies,
                     const geom2d::Affine& m);

// `ids` are being scaled by `s`: driving lengths between them scale too. Throws RuleError if one
// is computed from an expression.
void scaleDrivers(Document& d, const std::set<EntityId>& ids, double s);

// An edit turned `old` into other geometry. `now` says which part of it an anchor on a part of
// `old` belongs to now (nullopt: none). Constraints that lost their part or no longer hold go;
// a dimension that would no longer be right stops driving and shows what it measures.
using Survivor = std::function<std::optional<Anchor>(const Part&)>;
// `pieces` is all that is left of it: hatches bounded by `old` are bounded by those.
void reattach(Document& d, const Entity& old, const Survivor& now, const std::vector<EntityId>& pieces);
// The same for an edit that left `pieces` (the first one is the main one).
void reattach(Document& d, const Entity& old, const std::vector<EntityId>& pieces);

// `olds` become one object. Constraints that only say that parts of them are the same part of it are true
// now, and go without being counted as lost.
void dropImplied(Document& d, const std::vector<EntityId>& olds,
                 const std::function<std::optional<Anchor>(const Anchor&)>& now);

// `joint` now joins `a` and `b`: it is part of the boundary of hatches that both bound.
void extendBoundaries(Document& d, EntityId a, EntityId b, EntityId joint);

}  // namespace aiocad::doc::edit
