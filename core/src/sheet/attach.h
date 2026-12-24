// SPDX-License-Identifier: GPL-3.0-or-later
// Dimensions, leaders and centre marks on a view of a part (ADR-022): where they are, from what
// their references are now.
#pragma once

#include <optional>
#include <vector>

#include "document/value.h"
#include "sheet/part_view.h"

namespace aiocad::sheet {

// The points of `e` (its own coordinates: the view's) for what it refers to. Nothing if a target is
// missing, or can't be measured that way.
std::optional<doc::Points> attachedPoints(const doc::Entity& e, const std::vector<std::optional<Target>>& on);

}  // namespace aiocad::sheet
