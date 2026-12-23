// SPDX-License-Identifier: GPL-3.0-or-later
// Automatic dimension strings (M3): along each side of the building, outside it, a chain
// through the wall corners, openings and the walls that meet that side, and the overall length.
// They are linear dimension entities that aren't in the document: the 2D view draws them while
// the document's auto_dimensions is on, and the PDF and Plan-to-Draft export use them too.
#pragma once

#include <vector>

#include "document/value.h"
#include "draw2d/dimension.h"
#include "plan/plan.h"

namespace aiocad::plan {

// The style automatic dimensions are drawn in: the document's, or for a style sized for paper
// (text under 50 mm) the same ×100, the 1:100 a plan prints at (as the room labels).
draw2d::DimStyle planDimStyle(const doc::Entity* document);

// The dimensions for `plan` (built from `in`), spaced for a text height of `textHeight` mm, on
// the first wall's layer. Each has type "dimension", kind "linear", points and rotation.
std::vector<doc::Entity> autoDimensions(const Input& in, const Plan& plan, double textHeight);

}  // namespace aiocad::plan
