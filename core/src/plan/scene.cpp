// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/scene.h"

#include <memory>

#include "draw2d/drawing.h"
#include "plan/building.h"
#include "plan/mesh.h"
#include "plan/plan.h"

namespace aiocad::plan {

namespace {

const char* nameOf(Surface s) {
  switch (s) {
    case Surface::Wall: return "Walls";
    case Surface::Column: return "Columns";
    case Surface::Slab: return "Slabs";
    case Surface::Door: return "Doors";
    case Surface::Frame: return "Frames";
    case Surface::Glass: return "Glass";
    case Surface::Furniture: return "Furniture";
    case Surface::Stair: return "Stairs";
    case Surface::Beam: return "Beams";
    case Surface::Roof: return "Roofs";
    case Surface::Fabric: return "Fabric";
    case Surface::Ceramic: return "Ceramic";
    case Surface::Metal: return "Metal";
  }
  return "Other";
}

}  // namespace

void addTo(geom::SceneFile& scene, const std::vector<doc::Entity>& entities) {
  draw2d::Scene drawn;
  std::vector<doc::Entity> input;
  Hidden hidden;
  for (const doc::Entity& e : entities) {
    drawn.put(e);
    if (isPlanInput(e.type)) input.push_back(e);
    if (e.type != "layer") continue;
    const auto shows = e.props.find("visible");
    if (const bool* v = shows == e.props.end() ? nullptr : std::get_if<bool>(&shows->second); v && !*v) hidden.insert(e.id);
  }
  Floors floors;
  for (const FloorPtr& f : floors.build(input)) {
    Model3D model = model3d(*f, furnitureOf(drawn, f->in.floor), hidden);
    int group = -1;
    for (int k = 0; k < kSurfaceCount; ++k) {
      if (model.parts[k].indices.empty()) continue;
      if (group < 0) {
        const doc::Entity* level = drawn.find(f->in.floor);
        group = int(scene.groups.size());
        scene.groups.push_back(level && !level->name.empty() ? level->name : "Floor");
      }
      const auto surface = Surface(k);
      const uint32_t rgba = surfaceColour(surface);
      scene.shapes.push_back({std::make_shared<geom::Mesh>(std::move(model.parts[k])), rgba, false});
      scene.objects.push_back({nameOf(surface), int(scene.shapes.size() - 1), group, {0, 0, f->storey.floor}, {0, 0, 0, 1}});
    }
  }
}

}  // namespace aiocad::plan
