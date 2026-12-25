// SPDX-License-Identifier: GPL-3.0-or-later
// Assemblies (ADR-024): bodies placed next to each other, and the mates that hold them there. A face
// of a part in one is named as its body names it, with the instance in place of the body.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <gp_Trsf.hxx>

#include "document/document.h"
#include "part/solid.h"
#include "progress.h"
#include "solver/mates.h"

namespace aiocad::part {

struct BodyMesh;
struct PartState;

struct InstanceState {
  EntityId body = 0;
  SolidPtr solid;       // the body's, where that is; null: it has none
  solver::Place place;  // where this one is
  bool fixed = false;
  int freedom = 6;      // in how many ways it can still move; -1: not worked out
};
struct AssemblyState {
  std::map<EntityId, InstanceState> instances;
  std::map<EntityId, std::string> mates;  // why one doesn't hold; "": it does, or is suppressed
};
using AssemblyPtr = std::shared_ptr<const AssemblyState>;

// A part being dragged: `from`, a point on it where the document has it, goes towards `to`.
struct PartPull {
  EntityId instance = 0;
  solver::V3 from{}, to{};
  bool operator==(const PartPull&) const = default;
};

gp_Trsf transformOf(const solver::Place& p);
solver::Place placeIn(const doc::Entity& instance);
doc::Numbers toNumbers(const solver::Place& p);
SolidPtr placed(const SolidPtr& solid, const solver::Place& at);
// The mesh of a body as an instance of it.
std::shared_ptr<const BodyMesh> placed(const BodyMesh& mesh, const solver::Place& at, EntityId instance);

// The box around the parts of an assembly that show, or a body's own; nothing if there is none.
struct Box {
  std::array<double, 3> min{}, max{};
};
std::optional<Box> boxOf(const PartState& state, EntityId assembly, const std::function<bool(EntityId)>& shows);

// Adds a body to an assembly, in the open transaction: the first as the body lies, and fixed, others
// beside those that are there. Named after the body.
EntityId addPart(doc::Document& d, const PartState& state, EntityId assembly, EntityId body);

// One thread at a time. Keeps the last result of each assembly.
class Assembler {
 public:
  std::map<EntityId, AssemblyPtr> solve(const std::vector<doc::Entity>& entities, const std::map<EntityId, SolidPtr>& bodies,
                                        const std::optional<PartPull>& pull, Progress* progress = nullptr);

 private:
  struct Kept {
    std::vector<doc::Entity> entities;  // its instances and mates
    std::vector<SolidPtr> solids;       // of the instances
    AssemblyPtr state;
    std::vector<size_t> hold;  // which of `mates` do
    std::vector<solver::Mate> mates;
    std::vector<solver::MatePart> parts;
    double size = 0;
    std::optional<PartPull> pull;
    AssemblyPtr pulled;
  };
  std::map<EntityId, Kept> kept_;
};

}  // namespace aiocad::part
