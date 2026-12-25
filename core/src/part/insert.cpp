// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/insert.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <nlohmann/json.hpp>

#include "document/shapes.h"
#include "document/steps.h"
#include "document/transact.h"
#include "expr/expr.h"

namespace aiocad::part {

namespace {

using doc::Entity;

EntityId refOf(const Entity& e, const char* p) {
  const auto it = e.props.find(std::string_view(p));
  const doc::Ref* r = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  return r ? r->id : 0;
}

// Everything an entity names.
std::set<EntityId> named(const Entity& e) {
  std::set<EntityId> out;
  for (const auto& [_, v] : e.props) {
    if (const auto* r = std::get_if<doc::Ref>(&v)) out.insert(r->id);
    if (const auto* all = std::get_if<doc::Refs>(&v)) out.insert(all->begin(), all->end());
    if (const auto* all = std::get_if<doc::Anchors>(&v)) {
      for (const auto& a : *all) out.insert(a.id);
    }
    if (const auto* all = std::get_if<doc::Shapes>(&v)) {
      for (const auto& s : *all) out.insert(s.of);
    }
  }
  out.erase(0);
  return out;
}

}  // namespace

PartsPtr readParts(std::shared_ptr<const doc::Document> from, Progress* progress) {
  auto out = std::make_shared<Parts>();
  out->entities = from->snapshot();
  Builder builder([&](const std::string& id) { return from->file(id); });
  out->state = builder.build(out->entities, progress);
  out->document = std::move(from);
  for (const Entity& e : out->entities) {
    if (const auto s = out->state->bodies.find(e.id); s != out->state->bodies.end() && s->second) out->bodies.push_back(e.id);
  }
  return out;
}

std::string toJson(const Parts& p) {
  using nlohmann::json;
  std::map<EntityId, const Entity*> all;
  for (const Entity& e : p.entities) all[e.id] = &e;
  json parts = json::array();
  for (const EntityId id : p.bodies) {
    const Solid& s = *p.state->bodies.at(id);
    Bnd_Box box;
    BRepBndLib::AddOptimal(s.shape(), box, false, false);
    json size = {0, 0, 0};
    if (!box.IsVoid()) {
      const gp_Pnt a = box.CornerMin(), b = box.CornerMax();
      size = {b.X() - a.X(), b.Y() - a.Y(), b.Z() - a.Z()};
    }
    parts.push_back({{"name", all.at(id)->name}, {"colour", std::get<doc::Colour>(all.at(id)->props.at("colour")).rgba}, {"damaged", false},
                     {"size", size}, {"volume", s.volume()}, {"faces", 0}});
  }
  return json{{"format", "aiocad"}, {"mesh", false}, {"closed", true}, {"loose", 0}, {"parts", std::move(parts)}}
      .dump(-1, ' ', false, json::error_handler_t::replace);
}

std::vector<EntityId> insertParts(doc::Document& to, const Parts& from, const std::vector<EntityId>& bodies, const std::string& label) {
  std::map<EntityId, const Entity*> all;
  std::multimap<EntityId, const Entity*> on;  // steps of a body, what is drawn on a sketch
  std::multimap<EntityId, const Entity*> rules;  // constraints and projections, by a curve they are on
  std::map<std::string, const Entity*, std::less<>> variables;
  std::string units, ownUnits;
  for (const Entity& e : from.entities) {
    all[e.id] = &e;
    if (e.type == "document") units = std::get<std::string>(e.props.at("units"));
    if (e.type == "variable") variables[e.name] = &e;
    if (doc::steps::isStep(e.type) && refOf(e, "body")) on.emplace(refOf(e, "body"), &e);
    if (refOf(e, "owner")) on.emplace(refOf(e, "owner"), &e);
    if (e.type == "constraint" || e.type == "projection") {
      for (const EntityId id : named(e)) rules.emplace(id, &e);
    }
  }
  // All that they need.
  std::set<EntityId> need;
  std::set<std::string, std::less<>> used;
  std::vector<EntityId> next = bodies;
  for (const EntityId id : bodies) {
    if (!all.contains(id) || all.at(id)->type != "body") throw Error(ErrorKind::NotFound, "that part isn't in the file");
  }
  while (!next.empty()) {
    const EntityId id = next.back();
    next.pop_back();
    const auto e = all.find(id);
    if (e == all.end() || e->second->type == "layer" || !need.insert(id).second) continue;
    for (const EntityId n : named(*e->second)) next.push_back(n);
    for (auto [a, b] = on.equal_range(id); a != b; ++a) next.push_back(a->second->id);
    for (auto [a, b] = rules.equal_range(id); a != b; ++a) {
      // One between a sketch and something else, which there shouldn't be, stays behind.
      const auto with = named(*a->second);
      if (std::all_of(with.begin(), with.end(), [&](EntityId n) { return need.contains(n) || refOf(*all.at(n), "owner") == refOf(*e->second, "owner") || all.at(n)->type == "body"; })) {
        next.push_back(a->second->id);
      }
    }
    for (const auto& [_, text] : e->second->exprs) {
      for (auto& v : expr::variablesIn(text)) used.insert(std::move(v));
    }
  }
  for (std::vector<std::string> more(used.begin(), used.end()); !more.empty();) {
    const std::string name = more.back();
    more.pop_back();
    const auto v = variables.find(name);
    if (v == variables.end()) continue;
    for (auto& n : expr::variablesIn(std::get<std::string>(v->second->props.at("expression")))) {
      if (used.insert(n).second) more.push_back(n);
    }
  }
  for (const auto& id : need) {
    const Entity& e = *all.at(id);
    if (e.type != "imported") continue;
    const std::string& media = std::get<std::string>(e.props.at("media"));
    if (const auto file = from.document->file(media)) to.addFile(file);
  }
  std::vector<Entity> fonts;
  for (const auto& [id, e] : all) {
    if (e->type != "font") continue;
    fonts.push_back(*e);
    if (const auto file = from.document->file(std::get<std::string>(e->props.at("media")))) to.addFile(file);
  }

  return doc::inTransaction(to, label, [&] {
    if (const auto d = to.getPending(doc::kDocumentEntity)) ownUnits = std::get<std::string>(d->props.at("units"));
    // A bare number in an expression is in the document's unit, so that with another one only the
    // sizes themselves can come along.
    const bool bound = units == ownUnits;
    std::map<std::string, std::string, std::less<>> called;  // variables by their new names
    if (bound) {
      std::map<std::string, Entity, std::less<>> have;
      for (const EntityId id : to.listPending("variable")) {
        if (auto e = to.getPending(id)) have[e->name] = std::move(*e);
      }
      for (const auto& name : used) {
        const auto v = variables.find(name);
        if (v == variables.end()) continue;
        std::string now = name;
        for (int k = 2;; ++k) {
          const auto same = have.find(now);
          if (same == have.end()) break;
          const bool own = std::any_of(called.begin(), called.end(), [&](const auto& c) { return c.second == now; });
          if (!own && same->second.props == v->second->props && expr::variablesIn(std::get<std::string>(v->second->props.at("expression"))).empty()) break;
          now = name + "_" + std::to_string(k);
        }
        called[name] = now;
        if (!have.contains(now)) have[now] = *v->second;
      }
    }
    const auto inNew = [&](const std::string& text) {
      return expr::renameVariables(text, [&](std::string_view n) -> std::optional<std::string> {
        const auto c = called.find(n);
        return c == called.end() ? std::nullopt : std::optional(c->second);
      });
    };
    std::set<std::string> there;
    for (const EntityId id : to.listPending("variable")) there.insert(to.getPending(id)->name);
    for (const auto& [name, now] : called) {
      if (there.contains(now)) continue;
      const EntityId v = to.create("variable", now);
      to.set(v, "expression", inNew(std::get<std::string>(variables.find(name)->second->props.at("expression"))));
    }

    // Steps come after those that are there, in their order.
    std::vector<const Entity*> order;
    for (const EntityId id : need) order.push_back(all.at(id));
    const auto rank = [](const Entity& e) { return doc::steps::isStep(e.type) ? std::get<double>(e.props.at("order")) : -HUGE_VAL; };
    std::stable_sort(order.begin(), order.end(), [&](const Entity* a, const Entity* b) { return rank(*a) < rank(*b); });
    std::map<EntityId, EntityId> as;
    for (const Entity* e : order) as[e->id] = to.create(e->type, e->name);
    const auto now = [&](EntityId id) {
      const auto it = as.find(id);
      return it == as.end() ? id : it->second;
    };

    std::map<std::string, EntityId> layers;
    for (const EntityId id : to.listPending("layer")) layers[to.getPending(id)->name] = id;
    const auto layerFor = [&](EntityId id) {
      const Entity& e = *all.at(id);
      if (const auto l = layers.find(e.name); l != layers.end()) return l->second;
      const EntityId l = to.create("layer", e.name);
      for (const auto& [p, v] : e.props) to.set(l, p, v);
      return layers[e.name] = l;
    };

    // A solid by its faces' new names.
    std::map<const Solid*, SolidPtr> again;
    const auto renamedSolid = [&](const SolidPtr& s) {
      SolidPtr& r = again[s.get()];
      if (!r) {
        NamedFaces faces;
        for (int i = 1; i <= s->faces().Extent(); ++i) {
          Names names = s->namesOf(s->faces()(i));
          for (auto& n : names) n = doc::renamed("face", n, now);
          faces.push_back({s->faces()(i), std::move(names)});
        }
        r = std::make_shared<const Solid>(s->shape(), faces);
      }
      return r;
    };
    const auto shapeNow = [&](const Entity& e, const ShapeRef& ref) {
      ShapeRef out = ref;
      out.of = now(ref.of), out.name = doc::renamed(ref.kind, ref.name, now);
      if (ref.around.empty() || ref.kind == "area") return out;
      // Pieces with one name are told apart by a hash of the names around them.
      const StepState* st = from.state->step(e.id);
      SolidPtr solid;
      if (st && st->body == ref.of) solid = st->before;
      else if (const auto b = st ? st->bodies.find(ref.of) : decltype(st->bodies.end()){}; st && b != st->bodies.end()) solid = b->second;
      else if (const auto last = from.state->bodies.find(ref.of); last != from.state->bodies.end()) solid = last->second;
      const auto found = solid ? solid->find(ref) : Solid::Found{};
      if (found.shapes.size() == 1 && !found.unsure) return renamedSolid(solid)->refer(found.shapes[0], out.of);
      return out;
    };
    for (const Entity* e : order) {
      const EntityId id = as.at(e->id);
      for (const auto& [p, v] : e->props) {
        if (p == "order" && doc::steps::isStep(e->type)) continue;
        doc::Value value = v;
        if (auto* r = std::get_if<doc::Ref>(&value)) {
          if (r->id) r->id = p == "layer" ? layerFor(r->id) : now(r->id);
        } else if (auto* refs = std::get_if<doc::Refs>(&value)) {
          for (EntityId& r2 : *refs) r2 = now(r2);
        } else if (auto* anchors = std::get_if<doc::Anchors>(&value)) {
          for (auto& a : *anchors) a.id = now(a.id);
        } else if (auto* shapes = std::get_if<doc::Shapes>(&value)) {
          for (ShapeRef& s : *shapes) s = shapeNow(*e, s);
        }
        to.set(id, p, std::move(value));
      }
      if (bound) {
        for (const auto& [p, text] : e->exprs) to.setExpression(id, p, inNew(text));
      }
    }
    to.takeFonts(fonts);
    std::vector<EntityId> out;
    for (const EntityId id : bodies) out.push_back(as.at(id));
    return out;
  });
}

}  // namespace aiocad::part
