// SPDX-License-Identifier: GPL-3.0-or-later
// What a STEP or IGES file may hold before OCCT gets to read it. OCCT sizes its lists by counts
// found in the file and works with any coordinate, so damaged ones end in crashes or never. No OCCT here.
#pragma once

#include <string>
#include <string_view>

#include "progress.h"

namespace aiocad::geom {

// Throw Error(Format) with what is wrong, for the user to read.
void checkStep(std::string_view text, const Progress* progress = nullptr);
// The file as OCCT shall read it: without the drawing's notes and views, of which nothing is imported.
std::string checkedIges(std::string_view text, const Progress* progress = nullptr);

}  // namespace aiocad::geom
