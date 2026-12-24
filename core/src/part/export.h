// SPDX-License-Identifier: GPL-3.0-or-later
// Solids for other programs: STL for printing, STEP for other CAD.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "geom/scene_file.h"
#include "part/build.h"

namespace aiocad::part {

struct ExportBody {
  EntityId id = 0;
  std::string name;
  uint32_t rgba = 0;  // what it is shown in: its own colour or its layer's
  SolidPtr solid;
  FileMeshPtr mesh;  // instead of the solid: a mesh from a file. STEP files leave it out
  EntityId body = 0;    // of an assembly's part: what it is one of, and where it is
  std::string bodyName;
  solver::Place place;
};

// The bodies and meshes that show (they and their layers are visible), or only those listed, shown or not.
std::vector<ExportBody> exportBodies(const std::vector<doc::Entity>& entities, const PartState& state,
                                     const std::vector<EntityId>& only = {});

// The parts of an assembly that show. toStep() writes them as one assembly, with each body once.
std::vector<ExportBody> exportAssembly(const std::vector<doc::Entity>& entities, const PartState& state, EntityId assembly);

// Copies of their own, so that the originals can be rebuilt and meshed meanwhile. Call this where
// nothing else uses the originals (Engine::exclusively); the rest works on the copies.
std::vector<ExportBody> copies(std::vector<ExportBody> bodies);

struct StlResult {
  std::vector<uint8_t> bytes;
  size_t triangles = 0;
  bool closed = true;  // each edge of each triangle has exactly one neighbour the other way round
};
// Binary STL in mm. `deviation`: the furthest a triangle is from the surface, in mm; `angle`: the
// largest turn between neighbours, in radians. Throws Error(Geometry), Error(Cancelled).
StlResult toStl(const std::vector<ExportBody>& bodies, double deviation, double angle, Progress* progress = nullptr);

// The same for renderers: triangles as fine as for STL, each body's once.
void addTo(geom::SceneFile& scene, const std::vector<ExportBody>& bodies, double deviation, double angle, Progress* progress = nullptr);

// IGES in mm, as faces, each body with its name and colour, an assembly's parts where they are.
// Throws Error(Geometry), Error(Cancelled).
std::string toIges(const std::vector<ExportBody>& bodies, Progress* progress = nullptr);

// STEP AP214 in mm, each body with its name and colour. Throws Error(Geometry), Error(Cancelled).
std::string toStep(const std::vector<ExportBody>& bodies, const std::string& title, Progress* progress = nullptr);

}  // namespace aiocad::part
