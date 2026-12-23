// SPDX-License-Identifier: GPL-3.0-or-later
// The entities of a document at one revision, for work on another thread.
#pragma once

#include <cstdint>
#include <set>
#include <unordered_map>
#include <variant>
#include <vector>

#include "document/constraints.h"
#include "document/document.h"

namespace aiocad::doc {

class Snapshot {
 public:
  explicit Snapshot(const Document& d) {
    do {  // one state of the document, however often it changes
      revision_ = d.revision();
      entities_ = d.snapshot();
    } while (d.revision() != revision_);
    for (const Entity& e : entities_) {
      byId_[e.id] = &e;
      const auto as = e.props.find("anchors");
      if (as == e.props.end()) continue;
      for (const Anchor& a : std::get<Anchors>(as->second)) holders_[a.id].insert(e.id);
    }
    view_ = {[this](EntityId id) -> const Entity* {
               const auto it = byId_.find(id);
               return it == byId_.end() ? nullptr : it->second;
             },
             [this](EntityId id) {
               const auto it = holders_.find(id);
               return it == holders_.end() ? std::set<EntityId>{} : it->second;
             }};
  }
  Snapshot(const Snapshot&) = delete;
  Snapshot& operator=(const Snapshot&) = delete;

  uint64_t revision() const { return revision_; }
  const std::vector<Entity>& entities() const { return entities_; }
  // Valid as long as the snapshot.
  const RuleView& view() const { return view_; }

 private:
  uint64_t revision_ = 0;
  std::vector<Entity> entities_;
  std::unordered_map<EntityId, const Entity*> byId_;
  std::unordered_map<EntityId, std::set<EntityId>> holders_;
  RuleView view_;
};

}  // namespace aiocad::doc
