// SPDX-License-Identifier: GPL-3.0-or-later
// The building as it shows in 3D, for renderers (M8).
#pragma once

#include <vector>

#include "document/document.h"
#include "geom/scene_file.h"

namespace aiocad::plan {

// Adds a plan's floors to `scene`, each at its height as a group, with an object for all that is made of
// one thing. Objects on layers that don't show are left out. Nothing, if there is no plan.
void addTo(geom::SceneFile& scene, const std::vector<doc::Entity>& entities);

}  // namespace aiocad::plan
