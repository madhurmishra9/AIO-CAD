// SPDX-License-Identifier: GPL-3.0-or-later
// Dragging geometry that has constraints (ADR-020): prepared once, then solved for each place of
// the pointer. What is dragged goes as near the pointer as its constraints let it. Only geometry
// that is constrained (Document::constrained) needs this.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "document/constraints.h"
#include "document/document.h"

namespace aiocad::doc {

class RuleDrag {
 public:
  // `grip`: a point as in anchors ("start", "centre", "v3"; "" for a point entity), where "mid"
  // of a line and "centre" of a curve move all of it; or "radius" of a circle or arc. Throws
  // Error(InvalidArgument) for other grips and Error(Conflict) if the group is too large.
  RuleDrag(const Document& d, EntityId id, const std::string& grip, const solver::CancelFn& cancelled = {});
  RuleDrag(const RuleDrag&) = delete;
  RuleDrag& operator=(const RuleDrag&) = delete;

  // The entities that differ from the document with the pointer at `to`, attached dimensions
  // included. Valid until the next call.
  const std::map<EntityId, Entity>& move(geom2d::Vec2 to);
  // The document's revision that the drag started from.
  uint64_t revision() const { return revision_; }

 private:
  // What is dragged; with `whole`, also what should stay as it is meanwhile (a circle's centre
  // while its radius is dragged).
  solver::Targets targets(geom2d::Vec2 to, bool whole) const;
  void follow(std::map<EntityId, Entity>& changed) const;

  uint64_t revision_ = 0;
  std::map<EntityId, Entity> entities_;  // the group: rules, geometry, its layers and dimensions
  std::map<EntityId, std::set<EntityId>> holders_;
  RuleView view_;
  EntityId id_;
  Part grip_;
  bool radius_ = false;
  std::unique_ptr<RuleSketch> sketch_;
  std::unique_ptr<solver::Drag> whole_, drag_;  // whole_ only if it has more targets
  std::map<EntityId, Entity> changed_;
};

}  // namespace aiocad::doc
