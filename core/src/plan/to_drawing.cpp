// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/to_drawing.h"

#include <cctype>
#include <map>
#include <string>

#include "document/schema.h"
#include "draw2d/drawing.h"
#include "plan/dimensions.h"
#include "plan/drawing.h"
#include "plan/plan.h"

namespace aiocad::plan {

namespace {

bool isPlan(const doc::Entity& e) {
  const doc::TypeSpec* t = doc::findType(e.type);
  return t && t->plan;
}

std::string upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

}  // namespace

bool hasPlanObjects(const std::vector<doc::Entity>& entities) {
  for (const auto& e : entities) {
    if (isPlan(e)) return true;
  }
  return false;
}

DrawingExport asDrawing(const doc::Document& d) { return asDrawing(d.snapshot(), d.nextId()); }

DrawingExport asDrawing(std::vector<doc::Entity> all, EntityId nextId) {
  DrawingExport out;
  draw2d::Scene scene;
  for (const auto& e : all) scene.put(e);
  const Input in = inputFrom(all);
  const Plan built = build(in);
  std::vector<Converted> conv;
  DrawOptions opt;
  opt.tolerance = 1;  // the strokes aren't kept
  opt.entities = &conv;
  (void)draw(scene, in, built, opt);

  std::vector<doc::Entity> kept;
  std::map<std::string, EntityId> layers;  // upper-case name -> id
  size_t ownDims = 0;
  for (auto& e : all) {
    if (isPlan(e)) {
      ++out.planObjects;
      continue;
    }
    if (e.type == "layer") layers.emplace(upper(e.name), e.id);
    if (e.type == "dimension") {  // those on sheets are sized for the paper
      const auto* owner = std::get_if<doc::Ref>(&e.props.at("owner"));
      const doc::Entity* on = owner ? scene.find(owner->id) : nullptr;
      if (!on || on->type != "sheet") ++ownDims;
    }
    kept.push_back(std::move(e));
  }

  // The automatic dimensions are sized for the plan's 1:100. With no dimensions of its own, the
  // drawing takes that style, so they read as they did; otherwise its own style stays.
  if (ownDims == 0) {
    for (auto& e : kept) {
      if (e.id != doc::kDocumentEntity) continue;
      const draw2d::DimStyle s = planDimStyle(&e);
      e.props["dim_text_height"] = s.textHeight;
      e.props["dim_arrow_size"] = s.arrow;
      e.props["dim_ext_offset"] = s.extOffset;
      e.props["dim_ext_beyond"] = s.extBeyond;
      e.props["dim_text_gap"] = s.textGap;
    }
  }

  // The standard layers, made as needed in the colour of the first object's own layer.
  std::map<EntityId, uint32_t> layerColour;  // standard layer id -> colour
  auto colourOf = [&](EntityId layer) -> uint32_t {
    if (const doc::Entity* l = scene.find(layer)) {
      if (auto it = l->props.find("colour"); it != l->props.end()) {
        if (const auto* c = std::get_if<doc::Colour>(&it->second)) return c->rgba | 0xFF;
      }
    }
    return doc::kLayerColour;
  };
  auto standardLayer = [&](const std::string& name, EntityId from) {
    const std::string key = upper(name);
    if (auto it = layers.find(key); it != layers.end()) {
      if (!layerColour.count(it->second)) layerColour[it->second] = colourOf(it->second);
      return it->second;
    }
    doc::Entity l;
    l.id = nextId++;
    l.type = "layer";
    l.name = name;
    for (const auto& p : doc::findType("layer")->props) l.props[p.name] = p.def;
    l.props["colour"] = doc::Colour{colourOf(from)};
    layers.emplace(key, l.id);
    layerColour[l.id] = colourOf(from);
    kept.push_back(std::move(l));
    return layers.at(key);
  };

  for (auto& c : conv) {
    doc::Entity e = std::move(c.entity);
    const EntityId from = std::get<doc::Ref>(e.props.at("layer")).id;
    const EntityId layer = standardLayer(c.standardLayer, from);
    e.id = nextId++;
    e.props["layer"] = doc::Ref{layer};
    // By layer where it's the layer's colour and line type; weights stay (they differ by role).
    if (std::get<doc::Colour>(e.props.at("colour")).rgba == layerColour.at(layer)) e.props["colour"] = doc::Colour{0};
    if (auto it = e.props.find("linetype"); it != e.props.end() && std::get<std::string>(it->second) == "continuous") {
      it->second = std::string();
    }
    kept.push_back(std::move(e));
    ++out.entities;
  }
  out.document = doc::Document::fromEntities(std::move(kept), nextId);
  return out;
}

}  // namespace aiocad::plan
