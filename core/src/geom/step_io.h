// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

#include <TopoDS_Shape.hxx>

namespace aiocad::geom {

// STEP AP214 export/import of a single shape. Throws aiocad::Error(Io) on failure.
void writeStep(const TopoDS_Shape& shape, const std::string& path);
TopoDS_Shape readStep(const std::string& path);

}  // namespace aiocad::geom
