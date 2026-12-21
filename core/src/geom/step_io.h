#pragma once

#include <string>

#include <TopoDS_Shape.hxx>

namespace omnicad::geom {

// STEP AP214 export/import of a single shape. Throws omnicad::Error(Io) on failure.
void writeStep(const TopoDS_Shape& shape, const std::string& path);
TopoDS_Shape readStep(const std::string& path);

}  // namespace omnicad::geom
