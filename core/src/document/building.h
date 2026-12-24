// SPDX-License-Identifier: GPL-3.0-or-later
// Floors of a building (ADR-023): which there are, how high they lie, and what is valid on them.
//
// The ground floor is the drawing itself (owner 0), as in every document before there were floors;
// its name and height are the document's. Every other floor is a `level`, which owns what is on it.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "document/value.h"

namespace aiocad::doc {

class Document;

struct Storey {
  EntityId id = kNoEntity;  // the level; 0: the ground floor
  std::string name;
  int64_t order = 0;     // 1, 2... above the ground floor; -1, -2... below it
  double floor = 0;      // where one walks, mm above the ground floor
  double height = 3150;  // to the floor above
  double slab = 150;     // its own floor's thickness, which hangs below `floor`
  bool below = true;     // the plan shows the floor below it, faintly
};
// From the lowest to the highest. `entities`: the document and its levels; others are ignored.
std::vector<Storey> storeysOf(const std::vector<const Entity*>& entities);
std::vector<Storey> storeysOf(const Document& d);
std::vector<Storey> pendingStoreysOf(const Document& d);  // with the open transaction
// The one with this id, or the ground floor.
const Storey& storeyAt(const std::vector<Storey>& all, EntityId id);

// Checks one entity's own properties. Throw Error(InvalidArgument) without its name.
void checkLevel(const Entity& e);
void checkStair(const Entity& e);
void checkBeam(const Entity& e);
void checkSlab(const Entity& e);
void checkRoof(const Entity& e);
void checkImage(const Entity& e);
// An opening is on the floor of its wall.
void checkOnFloor(const Entity& e, const std::function<const Entity*(EntityId)>& find);

}  // namespace aiocad::doc
