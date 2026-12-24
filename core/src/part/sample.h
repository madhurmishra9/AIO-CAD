// SPDX-License-Identifier: GPL-3.0-or-later
// Parts to measure with (the performance budgets of the brief): the same on every device.
#pragma once

#include "document/document.h"

namespace aiocad::part {

// An enclosure of 30 features: walls, bosses with holes, ribs, vents and rounded edges. Its variable
// `wall` changes nearly all of it. In the open transaction. Returns its body.
doc::EntityId addFeatureSample(doc::Document& d);

// A body of about 200,000 triangles made in one feature. In the open transaction. Returns its body.
doc::EntityId addTriangleSample(doc::Document& d);

}  // namespace aiocad::part
