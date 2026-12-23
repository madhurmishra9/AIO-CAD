// SPDX-License-Identifier: GPL-3.0-or-later
// The state of a document's constraints, for showing it (ADR-020): degrees of freedom, what can
// still move, and where to draw each constraint's glyph.
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "document/document.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {

struct RuleState {
  uint64_t revision = 0;  // the document may be newer
  int dof = 0;            // over every group that was analysed
  size_t groups = 0;
  size_t skipped = 0;     // groups too large to analyse
  // Geometry with constraints: can still move, can't, or doesn't satisfy its constraints (a file
  // made elsewhere; an edit never leaves that).
  std::set<EntityId> free, full, conflict;
  std::vector<EntityId> broken;  // the constraints that don't hold
  struct Redundant {
    EntityId rule;
    std::vector<EntityId> impliedBy;
  };
  std::vector<Redundant> redundant;
  struct Glyph {
    EntityId rule;
    std::string kind;
    geom2d::Vec2 at;
  };
  // Constraints, the locks of driving dimensions, and "open" for hatches whose boundary no
  // longer closes (`rule` is the hatch).
  std::vector<Glyph> glyphs;
};

std::string toJson(const RuleState& s);

// Works the state out, reusing what it found last time for groups that haven't changed. Any
// thread; calls take turns.
class RuleStates {
 public:
  // `space`: only what is on this sketch, or with kNoEntity in the drawing. None: everywhere.
  RuleState analyse(const Document& d, const std::function<bool()>& cancelled = {},
                    std::optional<EntityId> space = {});

 private:
  struct Group {
    std::vector<Entity> parts;  // rules, geometry and its layers: what the result depends on
    RuleState state;
  };
  std::mutex mutex_;
  std::map<EntityId, Group> groups_;  // by their lowest rule
};

}  // namespace aiocad::doc
