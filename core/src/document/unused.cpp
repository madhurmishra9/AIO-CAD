// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/unused.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "document/transact.h"

namespace aiocad::doc {

namespace {

bool definition(const Entity& e) {
  return e.type == "layer" || e.type == "block" || e.type == "dim_style" || e.type == "font";
}

// Names in DXF don't tell capitals from small letters.
std::string capitals(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
  for (char& c : s) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  }
  return s;
}

struct Uses {
  std::map<EntityId, Entity> all;
  std::map<EntityId, std::vector<EntityId>> members;  // of blocks
  std::map<std::string, EntityId> fonts;              // by their files

  explicit Uses(std::vector<Entity> entities) {
    for (Entity& e : entities) {
      const EntityId id = e.id;
      if (e.type == "font") fonts.emplace(std::get<std::string>(e.props.at("media")), id);
      all.emplace(id, std::move(e));
    }
    for (const auto& [id, e] : all) {
      if (const EntityId b = blockOf(e)) members[b].push_back(id);
    }
  }

  EntityId blockOf(const Entity& e) const {
    const auto owner = e.props.find("owner");
    if (owner == e.props.end()) return 0;
    const auto it = all.find(std::get<Ref>(owner->second).id);
    return it != all.end() && it->second.type == "block" ? it->first : 0;
  }

  bool locked(const Entity& e) const {
    const auto layer = e.props.find("layer");
    if (layer == e.props.end()) return false;
    const auto it = all.find(std::get<Ref>(layer->second).id);
    return it != all.end() && std::get<bool>(it->second.props.at("locked"));
  }

  // What is needed by these, themselves included.
  std::set<EntityId> reach(std::vector<EntityId> from) const {
    std::set<EntityId> seen;
    const auto need = [&](EntityId id) {
      if (id && all.count(id) && seen.insert(id).second) from.push_back(id);
    };
    for (EntityId id : std::vector<EntityId>(std::move(from))) need(id);
    while (!from.empty()) {
      const Entity& e = all.at(from.back());
      from.pop_back();
      for (const auto& [name, value] : e.props) {
        if (const auto* r = std::get_if<Ref>(&value)) need(r->id);
        if (const auto* r = std::get_if<Refs>(&value)) {
          for (EntityId id : *r) need(id);
        }
        if (const auto* a = std::get_if<Anchors>(&value)) {
          for (const Anchor& x : *a) need(x.id);
        }
        if (const auto* s = std::get_if<Shapes>(&value)) {
          for (const ShapeRef& x : *s) need(x.of);
        }
        if (name != "font" && name != "dim_font") continue;
        if (const auto f = fonts.find(std::get<std::string>(value)); f != fonts.end()) need(f->second);
      }
      if (const auto m = members.find(e.id); m != members.end()) {
        for (EntityId id : m->second) need(id);
      }
    }
    return seen;
  }

  std::vector<EntityId> find() const {
    // All that is drawn or built. Groups and constraints go with what they hold.
    std::vector<EntityId> roots{kDefaultLayer};
    for (const auto& [id, e] : all) {
      const EntityId block = blockOf(e);
      if (block ? locked(e) : !definition(e) && e.type != "group" && e.type != "constraint") roots.push_back(id);
    }
    // A paper layout from a DXF file is a block without an insert, and kept DXF data says what it uses
    // by name.
    std::set<std::string> said;
    for (const auto& [id, e] : all) {
      if (e.type != "dxf_raw") continue;
      std::istringstream lines(std::get<std::string>(e.props.at("data")));
      for (std::string line; std::getline(lines, line);) said.insert(capitals(line));
    }
    for (const auto& [id, e] : all) {
      if (definition(e) && (said.count(capitals(e.name)) || (e.type == "block" && capitals(e.name).starts_with("*PAPER_SPACE")))) {
        roots.push_back(id);
      }
    }
    const std::set<EntityId> used = reach(std::move(roots));
    std::vector<EntityId> out;
    for (const auto& [id, e] : all) {
      if (definition(e) && !used.count(id)) out.push_back(id);
    }
    return out;
  }
};

std::vector<Entity> pending(const Document& d) {
  std::vector<Entity> out;
  for (EntityId id : d.listPending()) out.push_back(*d.getPending(id));
  return out;
}

}  // namespace

std::vector<EntityId> unused(const Document& d) { return Uses(d.snapshot()).find(); }

size_t purge(Document& d, const std::vector<EntityId>& ids, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Uses uses(pending(d));
    const std::set<EntityId> asked(ids.begin(), ids.end());
    std::vector<EntityId> go;
    for (EntityId id : uses.find()) {
      if (asked.count(id)) go.push_back(id);
    }
    // What unused things that stay need, stays.
    std::vector<EntityId> stay;
    const std::set<EntityId> going(go.begin(), go.end());
    for (const auto& [id, e] : uses.all) {
      if (definition(e) && !going.count(id)) stay.push_back(id);
    }
    const std::set<EntityId> needed = uses.reach(std::move(stay));
    std::erase_if(go, [&](EntityId id) { return needed.count(id) > 0; });
    std::set<EntityId> gone;
    for (EntityId id : go) {
      if (const auto m = uses.members.find(id); m != uses.members.end()) gone.insert(m->second.begin(), m->second.end());
    }
    for (EntityId id : gone) {
      if (d.getPending(id)) d.remove(id);
    }
    for (EntityId id : go) d.remove(id);
    return go.size();
  });
}

}  // namespace aiocad::doc
