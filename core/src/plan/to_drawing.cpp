// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/to_drawing.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <string>

#include "document/building.h"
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
    if (isPlan(e) || e.type == "level") return true;
  }
  return false;
}

DrawingExport asDrawing(const doc::Document& d) { return asDrawing(d.snapshot(), d.nextId()); }

DrawingExport asDrawing(std::vector<doc::Entity> all, EntityId nextId, std::optional<EntityId> only) {
  DrawingExport out;
  draw2d::Scene scene;
  for (const auto& e : all) scene.put(e);
  const auto ownerOf = [](const doc::Entity& e) {
    const auto it = e.props.find("owner");
    const auto* r = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
    return r ? r->id : doc::kNoEntity;
  };
  const auto typeOf = [&](EntityId id) -> std::string_view {
    const doc::Entity* e = id ? scene.find(id) : nullptr;
    return e ? std::string_view(e->type) : "";
  };
  if (only) {
    // Neither other floors nor sheets, nor what is on them.
    std::set<EntityId> gone;
    const auto goes = [&](const doc::Entity& e) {
      const EntityId on = ownerOf(e);
      const std::string_view t = typeOf(on);
      if (e.type == "sheet" || t == "sheet") return true;
      return on != *only && ((on == 0 && (isPlan(e) || (e.props.count("owner") != 0 && e.type != "sketch"))) || t == "level");
    };
    for (const auto& e : all) {
      if (goes(e)) gone.insert(e.id);
    }
    std::erase_if(all, [&](const doc::Entity& e) {
      if (gone.count(e.id)) return true;
      const auto view = e.props.find("view");
      const auto* v = view == e.props.end() ? nullptr : std::get_if<doc::Ref>(&view->second);
      return v && gone.count(v->id);
    });
  }

  // The floors, the ground floor first, then up, then down: each with what it is drawn with.
  struct Home {
    EntityId floor = 0, block = 0;
    std::vector<Converted> objects;
    geom2d::Box2 box;
  };
  std::vector<Home> homes(1);
  if (only) {
    homes[0].floor = *only;
  } else {
    std::vector<const doc::Entity*> levels;
    scene.forEach([&](const doc::Entity& e) {
      if (e.type == "document" || e.type == "level") levels.push_back(&e);
    });
    std::vector<doc::Storey> storeys = doc::storeysOf(levels);
    std::stable_sort(storeys.begin(), storeys.end(), [](const auto& a, const auto& b) { return std::pair(a.order < 0, std::abs(a.order)) < std::pair(b.order < 0, std::abs(b.order)); });
    for (const auto& s : storeys) {
      if (s.id) homes.push_back({s.id, 0, {}, {}});
    }
  }
  std::map<EntityId, EntityId> moves;  // floor -> the block it becomes
  std::set<std::string> names;
  for (const auto& e : all) {
    if (e.type == "block") names.insert(upper(e.name));
  }
  double right = -HUGE_VAL, width = 0;
  std::vector<doc::Entity> made;
  for (Home& h : homes) {
    const Input in = inputFrom(all, h.floor);
    DrawOptions opt;
    opt.tolerance = 1;  // the strokes aren't kept
    opt.entities = &h.objects;
    for (const auto& dr : draw(scene, in, build(in), opt)) h.box.add(dr.item.bounds);
    if (homes.size() == 1) break;
    draw2d::DrawOptions coarse;
    coarse.tolerance = 1;
    bool any = !h.objects.empty();
    for (const auto& e : all) {
      const doc::TypeSpec* t = doc::findType(e.type);
      if (!t || !t->drawable2d || ownerOf(e) != h.floor) continue;
      h.box.add(draw2d::draw(scene, e, coarse).bounds);
      any = true;
    }
    if (h.floor && any) {
      const doc::Entity& level = *scene.find(h.floor);
      doc::Entity block;
      block.id = h.block = nextId++;
      block.type = "block";
      const std::string base = level.name.empty() ? "Floor" : level.name;
      block.name = base;
      for (int n = 2; !names.insert(upper(block.name)).second; ++n) block.name = base + " " + std::to_string(n);
      for (const auto& p : doc::findType("block")->props) block.props[p.name] = p.def;
      doc::Entity insert;
      insert.id = nextId++;
      insert.type = "insert";
      for (const auto& p : doc::findType("insert")->props) insert.props[p.name] = p.def;
      insert.props["block"] = doc::Ref{block.id};
      insert.props["layer"] = doc::Ref{doc::kDefaultLayer};
      geom2d::Vec2 at;
      if (!h.box.empty() && std::isfinite(right)) at.x = right + std::max(5000.0, width / 4) - h.box.min.x;
      insert.props["position"] = doc::Point{at.x, at.y};
      out.floors[h.floor] = at;
      made.push_back(std::move(block));
      made.push_back(std::move(insert));
      moves[h.floor] = h.block;
      if (!h.box.empty()) h.box = {h.box.min + at, h.box.max + at};
    }
    if (!h.box.empty()) {
      right = std::max(right, h.box.max.x);
      width = std::max(width, h.box.max.x - h.box.min.x);
    }
  }

  // What was on a floor that becomes a block has no rules or anchors there.
  std::set<EntityId> inBlock;
  for (const auto& e : all) {
    if (moves.count(ownerOf(e))) inBlock.insert(e.id);
  }
  std::vector<doc::Entity> kept;
  std::map<std::string, EntityId> layers;  // upper-case name -> id
  size_t ownDims = 0;
  for (auto& e : all) {
    if (isPlan(e)) {
      ++out.planObjects;
      continue;
    }
    if (e.type == "level") continue;
    if (e.type == "layer") layers.emplace(upper(e.name), e.id);
    const EntityId on = ownerOf(e);
    if (e.type == "dimension" && typeOf(on) != "sheet") ++ownDims;  // those on sheets are sized for the paper
    if (auto it = e.props.find("anchors"); it != e.props.end()) {
      if (auto* a = std::get_if<doc::Anchors>(&it->second);
          a && (inBlock.count(e.id) || std::any_of(a->begin(), a->end(), [&](const doc::Anchor& x) { return inBlock.count(x.id) != 0; }))) {
        if (e.type == "constraint") continue;
        a->clear();
      }
    }
    if (only && on == *only) {
      if (e.props.count("owner")) e.props["owner"] = doc::Ref{};
    } else if (const auto to = moves.find(on); to != moves.end()) {
      e.props["owner"] = doc::Ref{to->second};
    } else if (typeOf(on) == "level") {
      continue;
    }
    if (e.type == "view") {
      if (const auto f = out.floors.find(std::get<doc::Ref>(e.props.at("floor")).id); f != out.floors.end()) {
        auto& target = std::get<doc::Point>(e.props.at("target"));
        target = {target.x + f->second.x, target.y + f->second.y};
      }
      e.props["floor"] = doc::Ref{};
    }
    kept.push_back(std::move(e));
  }
  for (auto& e : made) kept.push_back(std::move(e));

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

  for (Home& h : homes) for (auto& c : h.objects) {
    doc::Entity e = std::move(c.entity);
    const EntityId from = std::get<doc::Ref>(e.props.at("layer")).id;
    const EntityId layer = standardLayer(c.standardLayer, from);
    e.id = nextId++;
    e.props["layer"] = doc::Ref{layer};
    if (h.block) e.props["owner"] = doc::Ref{h.block};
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
