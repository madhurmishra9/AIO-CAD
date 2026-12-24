// SPDX-License-Identifier: GPL-3.0-or-later
// Edits to the list of steps that make a part (ADR-021): order, rollback bar, deletion.
//
// As in document/edit.h, each edit works inside the open transaction if there is one, or makes one
// of its own. Document::create() puts a new step last, or just before the rollback bar.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "document/document.h"

namespace aiocad::doc::steps {

// Is this a type of step?
bool isStep(std::string_view type);

// Every step in the order it is built (the open transaction included).
std::vector<EntityId> inOrder(const Document& d);

// The steps whose results a step uses: its sketch, the one that starts its body, and those that
// made the faces and edges it refers to. Ascending, without itself.
std::vector<EntityId> uses(const Document& d, EntityId step);

// Moves a step to just before another one, or to the end (0). Throws Error(InvalidArgument) if it
// would come before something it uses, or after something that uses it.
void move(Document& d, EntityId step, EntityId before, const std::string& label = "Move step");

// Builds up to (not including) `first`; 0: everything.
void rollTo(Document& d, EntityId first, const std::string& label = "Move rollback bar");

// Which steps can't exist without these: features of a sketch, everything on a body whose first
// step goes. These included, in order. Steps that only refer to a face or edge aren't among them:
// they stay, fail, and can be given another one.
std::vector<EntityId> goWith(const Document& d, const std::vector<EntityId>& steps);
// Deletes goWith(), what is drawn on the sketches among them, and bodies left without a first step.
void remove(Document& d, const std::vector<EntityId>& steps, const std::string& label = "Delete");
// Deletes a body with every step on it, and the sketches that only those used.
void removeBody(Document& d, EntityId body, const std::string& label = "Delete body");

}  // namespace aiocad::doc::steps
