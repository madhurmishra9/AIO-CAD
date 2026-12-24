// SPDX-License-Identifier: GPL-3.0-or-later
// Other programs' 3D files (M7): what is in one, and putting that into a document. The file goes with
// it and is read again when the document's solids are built.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "document/document.h"
#include "progress.h"

namespace aiocad::part {

struct ModelPart {
  std::string name;   // may be empty
  uint32_t rgba = 0;  // 0: the file doesn't say
  bool damaged = false;  // it can't be used
  std::array<double, 3> low{}, high{};  // what it fills
  double volume = 0;  // 0: a mesh that isn't closed
  size_t faces = 0;   // of a mesh: its triangles
};

struct Model {
  media::FilePtr file;
  std::string format;  // "step", "iges", "stl" or "obj"
  std::string name;    // of the file
  std::vector<ModelPart> parts;  // solids; or one mesh, in the file's unit
  bool mesh = false, closed = true;
  size_t loose = 0;  // surfaces that enclose nothing
};

// Throws Error(Format), Error(Cancelled).
Model readModel(std::string bytes, const std::string& format, const std::string& name, Progress* progress = nullptr);
// {"format", "mesh", "closed", "loose", "parts": [{"name", "colour", "damaged", "size", "volume", "faces"}]}
std::string toJson(const Model& m);

struct ModelOptions {
  std::vector<size_t> parts;  // which, from 0; empty: all that can be used
  double scale = 1;
  bool centre = false;  // over the origin, standing on the ground; else where the file has them
  std::string unnamed = "Part";  // "Part 1", "Part 2"... for those without a name
};
// Adds them as one edit: solids as bodies with a step each, a mesh as one object. Returns the bodies
// or the mesh. Throws Error(InvalidArgument).
std::vector<doc::EntityId> addModel(doc::Document& d, const Model& m, const ModelOptions& o, const std::string& label = "Import");

}  // namespace aiocad::part
