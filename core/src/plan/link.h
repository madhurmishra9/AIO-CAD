// SPDX-License-Identifier: GPL-3.0-or-later
// Linked drawings (M6b): what another file draws, as one block that isn't edited here. The block's
// `source` is "link:<path>" and its `stamp` the checksum of that file as it was read; reading the
// file again replaces what is in the block, and every insert of it shows that.
#pragma once

#include <string>
#include <string_view>

#include "document/document.h"

namespace aiocad::plan {

using doc::EntityId;

inline constexpr std::string_view kLink = "link:";
// The source of the blocks inside a linked drawing, which come and go with its block.
inline constexpr std::string_view kPartOfLink = "linked:";
inline std::string partOfLink(EntityId block) { return std::string(kPartOfLink) + std::to_string(block); }

// In the open transaction: makes `block` (0: a new one called `name`) show the drawing `from`, or
// the ground floor of its plan, in the same coordinates. Sheets and parts aren't taken. Its layers
// come along as "<block's name> - <layer>", except layer 0, which is the insert's own; ones that
// are here already keep how they are shown. Dimensions become lines and texts, as they look there.
// Throws Error(InvalidArgument) if there is nothing to show, or `block` isn't a linked drawing.
EntityId link(doc::Document& d, EntityId block, const std::string& name, const std::string& path,
              const std::string& stamp, const doc::Document& from);

// In the open transaction: it no longer follows its file, and is a block like any other.
void unlink(doc::Document& d, EntityId block);

}  // namespace aiocad::plan
