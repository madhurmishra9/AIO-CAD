// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints found in geometry: what a drawing (from a DXF, say) nearly keeps already.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "document/anchors.h"
#include "document/constraints.h"
#include "document/document.h"

namespace aiocad::doc {

struct NewRule {
  std::string kind;  // a constraint kind
  Anchors anchors;
  bool operator==(const NewRule&) const = default;
};

struct InferOptions {
  double distance = 0.5;       // mm: ends this near touch, lengths and radii this near are equal
  double angle = 1;            // degrees: directions this near are the same
  std::set<std::string> skip;  // constraint kinds not to look for
};

// Those of `candidates` that can be added together to what `view` has: each says something new,
// and they can hold with nothing moving further than `reach` (mm). Earlier ones win.
std::vector<NewRule> fittingRules(const RuleView& view, const std::vector<NewRule>& candidates, double reach,
                                  const std::function<bool()>& cancelled = {});

// The constraints that `ids` nearly keep. Entities that can't have constraints are left out.
// Throws Error(Cancelled), and Error(InvalidArgument) for tolerances out of range.
std::vector<NewRule> inferRules(const Document& d, const std::vector<EntityId>& ids, const InferOptions& options,
                                const std::function<bool()>& cancelled = {});

// A line per kind: the kind and the anchors of each constraint, separated by tabs.
std::string rulesText(const std::vector<NewRule>& rules);
std::vector<NewRule> parseRules(std::string_view text);  // throws Error(InvalidArgument)

}  // namespace aiocad::doc
