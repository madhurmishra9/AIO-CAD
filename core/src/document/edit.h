// SPDX-License-Identifier: GPL-3.0-or-later
// Edits on drawings (M2 step 5): transforms and copies, trim, extend, offset and fillet.
//
// Each function works inside the open transaction if there is one; otherwise it opens one with
// `label` and commits it, so an edit is one undo step. Picks and points are in document mm.
// Entities on locked layers can't be edited (Document::commit refuses).
#pragma once

#include <optional>
#include <string>
#include <utility>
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

// A new entity offset from `source` by `distance` (> 0) towards `side`. Returns its id. The offset of
// a polyline can come apart into several: the first one's.
EntityId offset(Document& d, EntityId source, double distance, Point side, const std::string& label = "Offset");

// Fillets two lines, arcs or circles with radius r >= 0. Returns the new arc's id (kNoEntity for
// radius 0). With one polyline twice: the corner between the two sides at the picks, within the
// polyline (kNoEntity).
EntityId fillet(Document& d, EntityId a, Point pickA, EntityId b, Point pickB, double r,
                const std::string& label = "Fillet");
// Rounds all sharp corners of a polyline with radius r > 0. Returns how many, and how many it is too
// large for: those stay. Throws if it fits nowhere.
std::pair<size_t, size_t> filletAll(Document& d, EntityId polyline, double r, const std::string& label = "Fillet");

// Breaks polylines into lines and arcs, and inserts into what their block holds. The pieces of a
// polyline that has constraints stay joined by coincident ones. Returns the new entities. Throws
// for anything else, and for inserts stretched more one way than the other.
std::vector<EntityId> explode(Document& d, const std::vector<EntityId>& ids, const std::string& label = "Explode");

// Splits the polyline segment nearest `pick` at that place. Returns the new vertex's index.
size_t insertVertex(Document& d, EntityId polyline, Point pick, const std::string& label = "Add vertex");
// Joins the neighbours of a vertex with a straight segment. Throws if too few would be left.
void removeVertex(Document& d, EntityId polyline, size_t index, const std::string& label = "Remove vertex");

// How a new hatch fills: "SOLID" or a pattern name, with the pattern's scale and angle (degrees).
struct HatchFill {
  std::string pattern = "SOLID";
  double scale = 1;
  double angle = 0;
};

// A hatch on the current layer filling the closed region around `pick`, bounded by `boundaries`
// (empty: every drawing in model space on a visible layer), with the shapes inside it as
// islands. Curves are followed within `tolerance` mm. kNoEntity if no closed region surrounds it.
EntityId hatchAt(Document& d, const std::vector<EntityId>& boundaries, Point pick, double tolerance,
                 const HatchFill& fill, const std::string& label = "Hatch");

// A hatch inside closed objects (closed polylines, circles, whole ellipses and closed splines),
// one loop each: nested ones are islands (the even-odd rule). Throws for anything else.
EntityId hatchObjects(Document& d, const std::vector<EntityId>& ids, double tolerance, const HatchFill& fill,
                      const std::string& label = "Hatch");

// The kernel curves of entities, for cutting edges and boundaries: `ids`, or (empty) every
// curve on a visible layer in the same space (the model, or a sketch) as `exclude`, without it.
std::vector<geom2d::Curve> edges(const Document& d, const std::vector<EntityId>& ids, EntityId exclude);

}  // namespace aiocad::doc::edit
