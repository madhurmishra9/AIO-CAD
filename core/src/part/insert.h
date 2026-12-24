// SPDX-License-Identifier: GPL-3.0-or-later
// Parts of another document (ADR-024), copied into this one with their steps, sketches, variables
// and the files they were imported from. They don't follow the file they came from.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "document/document.h"
#include "part/build.h"
#include "progress.h"

namespace aiocad::part {

struct Parts {
  std::shared_ptr<const doc::Document> document;
  std::vector<doc::Entity> entities;
  PartPtr state;  // its solids: they tell which faces its steps mean
  std::vector<EntityId> bodies;  // those that have one
};
using PartsPtr = std::shared_ptr<const Parts>;

// Builds its solids. Throws Error(Cancelled).
PartsPtr readParts(std::shared_ptr<const doc::Document> from, Progress* progress = nullptr);
// As that of a Model (part/import.h): its bodies are the parts.
std::string toJson(const Parts& p);

// Copies bodies with all they are made with, which may be other bodies. One transaction, or part of
// the open one. Returns the copies of `bodies` in their order. Throws Error(NotFound).
std::vector<EntityId> insertParts(doc::Document& to, const Parts& from, const std::vector<EntityId>& bodies,
                                  const std::string& label = "Insert part");

}  // namespace aiocad::part
