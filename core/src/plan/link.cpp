// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/link.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "document/schema.h"
#include "draw2d/dimension.h"
#include "error.h"
#include "plan/to_drawing.h"

namespace aiocad::plan {

namespace {

using doc::Entity;
using doc::Ref;

// Blocks inside a linked drawing: they come and go with it.
std::string partOf(EntityId block) { return "linked:" + std::to_string(block); }

std::string upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

const std::string& textOf(const Entity& e, const char* prop) {
  static const std::string none;
  const auto it = e.props.find(prop);
  const auto* s = it == e.props.end() ? nullptr : std::get_if<std::string>(&it->second);
  return s ? *s : none;
}

EntityId refOf(const Entity& e, const char* prop) {
  const auto it = e.props.find(prop);
  const auto* r = it == e.props.end() ? nullptr : std::get_if<Ref>(&it->second);
  return r ? r->id : doc::kNoEntity;
}

bool drawn(const Entity& e) {
  const doc::TypeSpec* t = doc::findType(e.type);
  return e.type == "field" || (t && t->drawable2d);
}

Entity linked(const doc::Document& d, EntityId block) {
  auto e = d.getPending(block);
  if (!e) throw Error(ErrorKind::NotFound, "no such block");
  if (e->type != "block" || !textOf(*e, "source").starts_with(kLink)) {
    throw Error(ErrorKind::InvalidArgument, "this isn't a linked drawing");
  }
  return *std::move(e);
}

}  // namespace

EntityId link(doc::Document& d, EntityId block, const std::string& name, const std::string& path,
              const std::string& stamp, const doc::Document& from) {
  const auto source = asDrawing(from.snapshot(), from.nextId(), doc::kNoEntity).document;
  const std::vector<Entity> all = source->snapshot();
  std::map<EntityId, const Entity*> byId;
  for (const Entity& e : all) byId[e.id] = &e;
  // What is on the drawing itself, and in the blocks it uses.
  std::map<EntityId, std::vector<const Entity*>> members;
  for (const Entity& e : all) {
    if (drawn(e)) members[refOf(e, "owner")].push_back(&e);
  }
  if (members[doc::kNoEntity].empty()) throw Error(ErrorKind::InvalidArgument, "there is nothing drawn in that file");

  std::map<std::string, EntityId> layers;
  std::set<std::string> blocks;
  std::vector<EntityId> old, oldBlocks;
  if (block) {
    linked(d, block);
    for (EntityId id : d.listPending("block")) {
      if (textOf(*d.getPending(id), "source") == partOf(block)) oldBlocks.push_back(id);
    }
  }
  for (EntityId id : d.listPending()) {
    const Entity e = *d.getPending(id);
    if (e.type == "layer") layers.emplace(upper(e.name), id);
    if (e.type == "block" && std::find(oldBlocks.begin(), oldBlocks.end(), id) == oldBlocks.end()) blocks.insert(upper(e.name));
    if (const EntityId on = refOf(e, "owner"); on && (on == block || std::find(oldBlocks.begin(), oldBlocks.end(), on) != oldBlocks.end())) {
      old.push_back(id);
    }
  }
  for (EntityId id : old) d.remove(id);
  for (EntityId id : oldBlocks) d.remove(id);

  const auto blockNamed = [&](const std::string& want) {
    std::string n = want;
    for (int i = 2; !blocks.insert(upper(n)).second; ++i) n = want + " " + std::to_string(i);
    return d.create("block", n);
  };
  if (!block) block = blockNamed(name.empty() ? "Link" : name);
  d.set(block, "source", std::string(kLink) + path);
  d.set(block, "stamp", stamp);
  const std::string prefix = d.getPending(block)->name + " - ";

  std::map<EntityId, EntityId> here;  // a layer or block there -> here
  here[doc::kDefaultLayer] = doc::kDefaultLayer;
  const auto layerOf = [&](EntityId id) {
    const auto it = here.find(id);
    if (it != here.end()) return it->second;
    const Entity& l = *byId.at(id);
    const std::string n = prefix + l.name;
    const auto found = layers.find(upper(n));
    if (found != layers.end()) return here[id] = found->second;
    const EntityId made = d.create("layer", n);
    for (const auto& [k, v] : l.props) d.set(made, k, v);
    layers.emplace(upper(n), made);
    return here[id] = made;
  };

  const draw2d::DimStyle dims = draw2d::DimStyle::of(byId.at(doc::kDocumentEntity));
  const auto put = [&](const Entity& e, EntityId on) {
    const EntityId id = d.create(e.type);
    for (const auto& [k, v] : e.props) {
      if (k == "anchors" || k == "owner") continue;
      if (k == "layer") {
        d.set(id, k, Ref{layerOf(std::get<Ref>(v).id)});
      } else if (k == "block") {
        d.set(id, k, Ref{here.at(std::get<Ref>(v).id)});
      } else {
        d.set(id, k, v);
      }
    }
    d.set(id, "owner", Ref{on});
    return id;
  };
  const auto putDimension = [&](const Entity& e, EntityId on) {
    const draw2d::DimStyle look = draw2d::dimStyleOf(e, dims, [&](EntityId id) {
      const auto it = byId.find(id);
      return it == byId.end() ? nullptr : it->second;
    });
    std::vector<Entity> texts;
    const EntityId layer = layerOf(refOf(e, "layer"));
    const auto style = [&](EntityId id) {
      d.set(id, "owner", Ref{on});
      d.set(id, "layer", Ref{layer});
      d.set(id, "colour", e.props.at("colour"));
      d.set(id, "lineweight", e.props.at("lineweight"));
    };
    for (const auto& s : draw2d::dimensionMarks(e, look, std::max(look.arrow / 20, 1e-3), &texts).strokes) {
      if (s.size() < 2 || (s.size() == 2 && s[0].x == s[1].x && s[0].y == s[1].y)) continue;
      const EntityId id = d.create("polyline");
      doc::Points v;
      for (const auto& p : s) v.push_back({p.x, p.y, 0});
      d.set(id, "vertices", std::move(v));
      style(id);
    }
    for (const Entity& t : texts) {
      const EntityId id = d.create("text");
      for (const char* k : {"position", "height", "rotation", "text", "halign", "valign", "font"}) {
        if (const auto it = t.props.find(k); it != t.props.end()) d.set(id, k, it->second);
      }
      style(id);
    }
  };

  // Blocks in use first: they may hold each other, but never themselves.
  const auto fill = [&](const auto& self, EntityId from, EntityId to) -> void {
    const auto of = members.find(from);
    if (of == members.end()) return;
    for (const Entity* e : of->second) {
      if (const EntityId b = refOf(*e, "block"); e->type == "insert" && !here.count(b)) {
        const Entity& def = *byId.at(b);
        const EntityId made = here[b] = blockNamed(prefix + def.name);
        d.set(made, "base", def.props.at("base"));
        d.set(made, "source", partOf(block));
        self(self, b, made);
      }
      if (e->type == "dimension") {
        putDimension(*e, to);
      } else {
        put(*e, to);
      }
    }
  };
  fill(fill, doc::kNoEntity, block);
  d.takePictures(*source);
  d.takePictures(from);
  d.takeFonts(all);
  return block;
}

void unlink(doc::Document& d, EntityId block) {
  linked(d, block);
  for (EntityId id : d.listPending("block")) {
    if (id != block && textOf(*d.getPending(id), "source") != partOf(block)) continue;
    d.set(id, "source", std::string());
    d.set(id, "stamp", std::string());
  }
}

}  // namespace aiocad::plan
