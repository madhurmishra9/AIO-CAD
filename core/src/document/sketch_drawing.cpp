// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/sketch_drawing.h"

#include <algorithm>
#include <set>
#include <string>

#include "document/anchors.h"
#include "error.h"

namespace aiocad::doc {

std::unique_ptr<Document> sketchAsDrawing(const Document& d, EntityId sketch) {
  std::vector<Entity> kept, all = d.snapshot();
  EntityId last = 0;
  bool found = false, drawn = false;
  // Blocks, for inserts on the sketch, with what is in them.
  std::set<EntityId> blocks;
  for (const Entity& e : all) {
    last = std::max(last, e.id);
    found = found || (e.id == sketch && e.type == "sketch");
    if (e.type == "block") blocks.insert(e.id);
  }
  if (!found) throw Error(ErrorKind::NotFound, "entity " + std::to_string(sketch) + " isn't a sketch");
  for (Entity& e : all) {
    if (e.type == "document") {
      e.props["rollback"] = Ref{};
      e.exprs.clear();
      kept.push_back(std::move(e));
      continue;
    }
    // Kept DXF tables: line types and text styles.
    const bool table = e.type == "dxf_raw" && std::get<std::string>(e.props.at("section")) == "TABLES";
    if (e.type == "layer" || e.type == "block" || e.type == "font" || e.type == "dim_style" || table) {
      e.exprs.clear();
      kept.push_back(std::move(e));
      continue;
    }
    const EntityId space = spaceOf(e);
    if (space != sketch && !blocks.count(space)) continue;
    const auto construction = e.props.find("construction");
    const bool guide = construction != e.props.end() && std::get<bool>(construction->second);
    if (!e.props.count("layer") || (space == sketch && (guide || e.type == "dimension"))) {
      continue;
    }
    e.exprs.clear();
    // Nothing here is attached to anything: it is as it is on the sketch.
    if (const auto a = e.props.find("anchors"); a != e.props.end()) a->second = Anchors{};
    if (const auto t = e.props.find("driving"); t != e.props.end()) t->second = false;
    if (space == sketch) {
      e.props["owner"] = Ref{};
      drawn = true;
    }
    kept.push_back(std::move(e));
  }
  if (!drawn) throw Error(ErrorKind::InvalidArgument, "Nothing is drawn on the sketch but construction lines and dimensions");
  std::unique_ptr<Document> out = Document::fromEntities(std::move(kept), last + 1);
  out->takePictures(d);
  return out;
}

}  // namespace aiocad::doc
