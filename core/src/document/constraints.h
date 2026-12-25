// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints in a document (ADR-020): from entities to a solver sketch and back.
//
// The rules of a document are its constraints and driving dimensions. Entities joined by rules,
// directly or through others, form a group; groups are solved one at a time.
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "document/anchors.h"
#include "document/value.h"
#include "error.h"
#include "solver/sketch.h"

namespace aiocad::doc {

// The largest group that is solved, in values (two per point, one per radius).
constexpr size_t kMaxGroupValues = 3000;

// Constraints prevent an edit (Conflict) or already say what a new one does (Redundant).
class RuleError : public Error {
 public:
  RuleError(ErrorKind kind, const std::string& message, std::vector<EntityId> rules)
      : Error(kind, message), rules_(std::move(rules)) {}
  const std::vector<EntityId>& rules() const { return rules_; }

 private:
  std::vector<EntityId> rules_;
};

// A state of the document: committed, or with an open transaction applied.
struct RuleView {
  FindEntity find;
  std::function<std::set<EntityId>(EntityId)> holders;  // what is attached to an entity
};

// A constraint, or a dimension that drives.
bool isRule(const Entity& e);
// "horizontal (line #12)", "dimension 120 (#31)"
std::string ruleTitle(const Entity& rule);

// Does the geometry satisfy a rule as it is? (Nothing moves, so `fixed` always does.)
bool ruleHolds(const RuleView& view, EntityId rule);

// Every rule joined to `seed` (a rule or geometry), ascending. Stops at `limit`.
std::vector<EntityId> connectedRules(const RuleView& view, EntityId seed, size_t limit = 100'000);

// The sketch of some rules and the geometry they use.
class RuleSketch {
 public:
  // The geometry as in `now`; or, with `before`, as it was there, with the values that differ in
  // `now` as targets. `last`: rules placed after the others, so that they are the ones reported
  // as redundant. `rigid`: entities wanted exactly as they are in `now`, unchanged values included.
  RuleSketch(const std::vector<EntityId>& rules, const RuleView& now, const RuleView* before = nullptr,
             const std::set<EntityId>& last = {}, const std::set<EntityId>& rigid = {});

  // Adds the parts of the entities that no rule uses (a line's other end, a polyline's other
  // vertices), to count what is free.
  void complete();
  const solver::Sketch& sketch() const { return sketch_; }
  // What was edited. `shape` adds what is kept if it can be: the rest of an edited entity, and the
  // centres and radii that follow from its points (a moved polyline's arcs).
  solver::Targets targets(bool shape) const;
  // The rule each sketch rule comes from; kNoEntity for ones that only hold a shape together.
  const std::vector<EntityId>& owners() const { return owners_; }
  size_t valueCount() const;

  // Where the sketch has an entity's parts (-1: it doesn't).
  struct Placed {
    int a = -1, b = -1, centre = -1, focus = -1, mid = -1, curve = -1;
    std::map<size_t, int> vertices;                 // polyline vertex -> point
    struct Segment { int curve; int centre; bool reversed; };
    std::map<size_t, Segment> segments;             // polyline segment -> curve; a sketch's axes: 0, 1
  };
  const std::map<EntityId, Placed>& placed() const { return placed_; }

  // The entities whose geometry `s` changes, from their state in `now`. Values that only differ by
  // rounding stay as they are, unless `exact` (what expressions set stays in any case). Throws RuleError if it
  // would change a value bound to an expression.
  std::map<EntityId, Entity> apply(const solver::Solution& s, bool exact = false) const;

 private:
  struct Source {
    Entity start;      // the geometry to start from
    const Entity* now;
    bool fixed;        // on a locked layer
    bool edited;
    bool rigid;
  };
  const Source& source(EntityId id);
  int addPoint(const Source& s, geom2d::Vec2 at, geom2d::Vec2 wanted, bool derived = false);
  int addCurve(const Source& s, solver::SketchCurve c, double wanted, bool bound, bool derived = false);
  int endPoint(EntityId id, bool first);
  int centre(EntityId id);
  int vertex(EntityId id, size_t i);
  int curve(EntityId id, const Part& part);  // line, circle, arc, ellipse or segment
  int point(const Anchor& a);
  int curve(const Anchor& a);
  int origin(EntityId sketch, size_t i);  // of a sketch: its origin (0), a point on its x (1) or y axis (2)
  int centreOf(const Anchor& curve);
  void rule(EntityId owner, solver::SketchRule r);
  void addRule(const Entity& e);
  void turn(const Anchor& line, bool horizontal);
  void resize(const Entity& dimension, const solver::SketchRule& r);
  void fix(const Entity& e, const Anchor& a);

  const RuleView& now_;
  const RuleView* before_;
  const std::set<EntityId>& last_;  // like rigid_, only used while constructing
  const std::set<EntityId>& rigid_;
  solver::Sketch sketch_;
  solver::Targets hard_, soft_;
  std::vector<EntityId> owners_;
  std::map<EntityId, Source> sources_;
  std::map<EntityId, Placed> placed_;
};

// Solves what an edit changed. `touched`: entities created, changed or removed since `before`.
// `created`: rules that are new or attached differently; with `strict`, ones that say nothing new
// are refused. `rigid`: see RuleSketch. Returns the entities to change;
// throws RuleError if the rules can't be kept.
std::map<EntityId, Entity> solveRules(const RuleView& before, const RuleView& now, const std::set<EntityId>& touched,
                                      const std::set<EntityId>& created, const std::set<EntityId>& rigid, bool strict,
                                      const solver::CancelFn& cancelled = {});

}  // namespace aiocad::doc
