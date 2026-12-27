// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/clipboard.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>

#include "document/anchors.h"
#include "document/edit.h"
#include "document/geometry.h"
#include "document/schema.h"
#include "document/transact.h"
#include "error.h"
#include "expr/expr.h"
#include "plan/link.h"

namespace aiocad::plan {
namespace {

using doc::Entity;
using doc::Ref;

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

std::string upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

EntityId refOf(const Entity& e, std::string_view prop) {
  const auto it = e.props.find(prop);
  const auto* r = it == e.props.end() ? nullptr : std::get_if<Ref>(&it->second);
  return r ? r->id : doc::kNoEntity;
}

template <class T>
const T* propOf(const Entity& e, std::string_view prop) {
  const auto it = e.props.find(prop);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}

// A document as it was at one time, to look things up in.
struct Contents {
  std::map<EntityId, Entity> all;
  std::map<EntityId, std::vector<EntityId>> in;  // what a block holds
  explicit Contents(std::vector<Entity> entities) {
    for (Entity& e : entities) {
      if (const EntityId on = refOf(e, "owner")) in[on].push_back(e.id);
      all.emplace(e.id, std::move(e));
    }
  }
  const Entity* find(EntityId id) const {
    const auto it = all.find(id);
    return it == all.end() ? nullptr : &it->second;
  }
  const Entity& document() const { return all.at(doc::kDocumentEntity); }
};

// Blocks and dimension styles by what they are: two with the same text are the same, whatever their names,
// ids and documents.
class Descriptions {
 public:
  explicit Descriptions(const Contents& c) : c_(c) {}
  const std::string& of(EntityId id) {
    if (const auto it = known_.find(id); it != known_.end()) return it->second;
    known_[id] = "...";  // a block can't hold itself; a damaged one ends here
    std::string s;
    const Entity& e = c_.all.at(id);
    entity(s, e, {});
    if (const auto in = c_.in.find(id); in != c_.in.end()) {
      std::map<EntityId, size_t> order;
      for (EntityId m : in->second) order.emplace(m, order.size());
      for (EntityId m : in->second) entity(s, c_.all.at(m), order);
    }
    return known_[id] = std::move(s);
  }

 private:
  static void text(std::string& s, const std::string& t) { s += std::to_string(t.size()) + ":" + t; }
  static void number(std::string& s, double v) {
    char b[40];
    std::snprintf(b, sizeof b, "%a ", v == 0 ? 0 : v);
    s += b;
  }
  void target(std::string& s, EntityId id, const std::map<EntityId, size_t>& order) {
    const Entity* e = c_.find(id);
    if (!e) {
      s += "- ";
    } else if (e->type == "layer") {
      text(s, upper(e->name));
    } else if (e->type == "block" || e->type == "dim_style") {
      text(s, of(id));
    } else if (const auto it = order.find(id); it != order.end()) {
      s += "#" + std::to_string(it->second) + " ";
    } else {
      s += "? ";
    }
  }
  void entity(std::string& s, const Entity& e, const std::map<EntityId, size_t>& order) {
    s += "{" + e.type + " ";
    for (const auto& [k, v] : e.props) {
      if (k == "owner") continue;
      s += k + "=";
      std::visit(
          [&](const auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, double>) {
              number(s, x);
            } else if constexpr (std::is_same_v<T, int64_t> || std::is_same_v<T, bool>) {
              s += std::to_string(x) + " ";
            } else if constexpr (std::is_same_v<T, std::string>) {
              text(s, k == "source" && x.starts_with(kPartOfLink) ? std::string(kPartOfLink) : x);
            } else if constexpr (std::is_same_v<T, doc::Colour>) {
              s += std::to_string(x.rgba) + " ";
            } else if constexpr (std::is_same_v<T, Ref>) {
              target(s, x.id, order);
            } else if constexpr (std::is_same_v<T, doc::Point>) {
              number(s, x.x), number(s, x.y);
            } else if constexpr (std::is_same_v<T, doc::Points>) {
              for (const auto& p : x) number(s, p.x), number(s, p.y), number(s, p.w);
            } else if constexpr (std::is_same_v<T, doc::Numbers>) {
              for (double n : x) number(s, n);
            } else if constexpr (std::is_same_v<T, doc::Strings>) {
              for (const auto& t : x) text(s, t);
            } else if constexpr (std::is_same_v<T, doc::Refs>) {
              for (EntityId id : x) target(s, id, order);
            } else if constexpr (std::is_same_v<T, doc::Anchors>) {
              for (const auto& a : x) target(s, a.id, order), text(s, a.part);
            } else {
              s += std::to_string(x.size()) + " ";  // nothing in a block is on a solid
            }
          },
          v);
    }
    for (const auto& [k, x] : e.exprs) s += k + "(" + x + ")";
    s += "}";
  }

  const Contents& c_;
  std::map<EntityId, std::string> known_;
};

bool canBeOn(const Entity& e, const Entity* space) {
  const doc::TypeSpec& t = *doc::findType(e.type);
  // These are drawn on paper only.
  const bool paper = e.type == "leader" || e.type == "centre_mark" || e.type == "table";
  if (!space) return !paper;
  const doc::PropSpec* owner = t.prop("owner");
  if (!owner || !owner->accepts(space->type)) return false;
  return space->type == "sketch" ? doc::sketchable(e.type) : !paper || space->type == "sheet";
}

struct Taken {
  std::vector<EntityId> objects, originals;
};

// Takes `ids` of `from` into `to`, in the open transaction. `whole`: `to` is a new clip, which becomes as
// `from` is: its layers, its variables and what the document says about how it is drawn.
Taken take(doc::Document& to, const doc::Document& source, const Contents& from, const std::set<EntityId>& ids, EntityId space, bool whole) {
  // ---- names that are there already
  std::map<std::string, EntityId> layers;  // in capitals
  std::map<std::string, std::map<std::string, EntityId>> named;  // blocks and styles, by type
  std::map<std::string, Entity, std::less<>> variables;
  for (const char* type : {"layer", "block", "dim_style", "variable"}) {
    for (EntityId id : to.listPending(type)) {
      Entity e = *to.getPending(id);
      if (e.type == "layer") layers.emplace(upper(e.name), id);
      else if (e.type == "variable") variables.emplace(e.name, std::move(e));
      else named[e.type].emplace(upper(e.name), id);
    }
  }
  std::optional<Contents> here;  // read only if a name is taken
  std::optional<Descriptions> hereIs;
  Descriptions is(from);

  // ---- variables
  const auto units = [](const Entity& document) { return *propOf<std::string>(document, "units"); };
  const bool sameUnits = whole || units(from.document()) == units(*to.getPending(doc::kDocumentEntity));
  if (whole) {
    for (const auto& [_, e] : from.all) {
      if (e.type != "variable") continue;
      const EntityId id = to.create("variable", e.name);
      to.set(id, "expression", e.props.at("expression"));
    }
  }
  std::map<std::string, const Entity*, std::less<>> theirs;
  for (const auto& [_, e] : from.all) {
    if (e.type == "variable") theirs[e.name] = &e;
  }
  const auto staysComputed = [&](const std::string& text) {
    if (whole) return true;
    if (!sameUnits) return false;  // a bare number is in the document's unit
    const auto used = expr::variablesIn(text);
    return std::all_of(used.begin(), used.end(), [&](const std::string& name) {
      const auto there = theirs.find(name);
      const auto own = variables.find(name);
      if (there == theirs.end() || own == variables.end()) return false;
      for (const char* p : {"value", "length", "angle"}) {
        if (there->second->props.at(p) != own->second.props.at(p)) return false;
      }
      return true;
    });
  };

  // ---- what the objects need
  std::map<EntityId, EntityId> now;  // there -> here
  std::vector<EntityId> made;        // all but layers
  std::function<EntityId(EntityId)> bring;
  const auto put = [&](const Entity& e, EntityId on) {
    // A room is called what its name says; other objects have none.
    const EntityId id = now[e.id] = to.create(e.type, e.name);
    made.push_back(id);
    for (const auto& [k, v] : e.props) {
      if (k == "anchors" || k == "driving" || k == "owner") continue;
      if (const auto* r = std::get_if<Ref>(&v)) {
        if (k != "wall") to.set(id, k, Ref{r->id ? bring(r->id) : doc::kNoEntity});
      } else if (!std::holds_alternative<doc::Shapes>(v)) {
        to.set(id, k, v);
      }
    }
    if (doc::findType(e.type)->prop("owner")) to.set(id, "owner", Ref{on});
    for (const auto& [k, x] : e.exprs) {
      if ((e.type != "dimension" || (k != "length" && k != "angle")) && staysComputed(x)) to.setExpression(id, k, x);
    }
    return id;
  };
  bring = [&](EntityId id) -> EntityId {
    if (const auto it = now.find(id); it != now.end()) return it->second;
    const Entity* e = from.find(id);
    if (!e) return doc::kNoEntity;
    if (e->type == "layer") {
      const auto have = layers.find(upper(e->name));
      if (have != layers.end() && !whole) return now[id] = have->second;
      const EntityId l = have != layers.end() ? have->second : to.create("layer", e->name);
      layers.emplace(upper(e->name), l);
      for (const auto& [k, v] : e->props) to.set(l, k, v);
      return now[id] = l;
    }
    if (e->type != "block" && e->type != "dim_style") return doc::kNoEntity;  // e.g. the assembly a table lists
    auto& names = named[e->type];
    std::string name = e->name;
    for (int i = 2;; ++i) {
      const auto have = names.find(upper(name));
      if (have == names.end()) break;
      if (!here) {
        here.emplace([&] {
          std::vector<Entity> all;
          for (EntityId x : to.listPending()) all.push_back(*to.getPending(x));
          return all;
        }());
        hereIs.emplace(*here);
      }
      // One made just now isn't among those: another of that name is another block.
      if (here->find(have->second) && hereIs->of(have->second) == is.of(id)) return now[id] = have->second;
      name = e->name + " " + std::to_string(i);
    }
    const EntityId b = to.create(e->type, name);
    names.emplace(upper(name), b);
    now[id] = b;
    made.push_back(b);
    for (const auto& [k, v] : e->props) {
      if (const auto* r = std::get_if<Ref>(&v)) to.set(b, k, Ref{r->id ? bring(r->id) : doc::kNoEntity});
      else to.set(b, k, v);
    }
    if (const auto in = from.in.find(id); in != from.in.end()) {
      for (EntityId m : in->second) put(from.all.at(m), b);
    }
    return b;
  };

  // ---- the objects
  Taken out;
  for (EntityId id : ids) {
    out.originals.push_back(id);
    out.objects.push_back(put(from.all.at(id), space));
  }
  for (EntityId id : ids) {
    const Entity& e = from.all.at(id);
    if (e.type == "opening") to.set(now.at(id), "wall", Ref{now.at(refOf(e, "wall"))});
  }
  const auto spaceIs = space ? to.getPending(space) : std::nullopt;
  const bool rules = !spaceIs || spaceIs->type != "sheet";  // nothing on paper is held by constraints
  const std::set<EntityId> made0(made.begin(), made.end());
  for (const auto& [id, e] : from.all) {
    const auto* as = propOf<doc::Anchors>(e, "anchors");
    if (as && !as->empty()) {
      const bool rule = e.type == "constraint";
      const auto self = now.find(id);
      if (!rule && self == now.end()) continue;
      doc::Anchors to2 = *as;
      const bool all = std::all_of(to2.begin(), to2.end(), [&](doc::Anchor& a) {
        const auto it = now.find(a.id);
        if (it == now.end() || !made0.count(it->second)) return false;
        a.id = it->second;
        return true;
      });
      if (!all || (rule && !rules)) continue;
      const EntityId self2 = rule ? to.create("constraint", e.name) : self->second;
      if (rule) to.set(self2, "kind", e.props.at("kind"));
      to.set(self2, "anchors", std::move(to2));
      if (const bool* driving = propOf<bool>(e, "driving"); driving && *driving && rules) {
        to.set(self2, "driving", true);
        for (const char* k : {"length", "angle"}) {
          if (const auto x = e.exprs.find(k); x != e.exprs.end() && staysComputed(x->second)) to.setExpression(self2, k, x->second);
        }
      }
    } else if (e.type == "group") {
      doc::Refs members = std::get<doc::Refs>(e.props.at("members"));
      if (!std::all_of(members.begin(), members.end(), [&](EntityId m) { return ids.count(m) > 0; })) continue;
      for (EntityId& m : members) m = now.at(m);
      to.set(to.create("group", e.name), "members", std::move(members));
    }
  }
  // The blocks within a linked drawing belong to its block.
  for (const auto& [id, e] : from.all) {
    const auto* text = propOf<std::string>(e, "source");
    if (e.type != "block" || !text || !text->starts_with(kPartOfLink)) continue;
    const auto it = now.find(id);
    if (it == now.end() || !made0.count(it->second)) continue;
    const auto of = std::find_if(now.begin(), now.end(), [&](const auto& x) { return partOfLink(x.first) == *text; });
    to.set(it->second, "source", of == now.end() ? std::string() : partOfLink(of->second));
  }

  // ---- files
  bool fonts = false;
  for (const auto& [id, _] : now) {
    const Entity& e = from.all.at(id);
    if (const auto* media = propOf<std::string>(e, "media"); media && e.type == "image") {
      if (const auto picture = source.picture(*media)) to.addPicture(picture);
    }
  }
  std::vector<Entity> theirFonts;
  for (const auto& [_, e] : from.all) {
    if (e.type != "font") continue;
    fonts = true;
    theirFonts.push_back(e);
    if (const auto file = source.file(*propOf<std::string>(e, "media"))) to.addFile(file);
  }
  if (fonts) to.takeFonts(theirFonts);
  return out;
}

}  // namespace

Copied copyObjects(const doc::Document& d, const std::vector<EntityId>& given) {
  const Contents from(d.snapshot());
  Copied out;
  std::set<EntityId> ids, walls;
  const auto drawable = [](const Entity& e) {
    const doc::TypeSpec* t = doc::findType(e.type);
    return t && (t->drawable2d || t->plan) && !refOf(e, "view");
  };
  for (EntityId id : given) {
    const Entity* e = from.find(id);
    if (e && drawable(*e) && e->type == "wall") walls.insert(id);
  }
  std::set<EntityId> seen;
  for (EntityId id : given) {
    const Entity* e = from.find(id);
    if (!seen.insert(id).second || !e || e->type == "constraint" || e->type == "group") continue;
    if (!drawable(*e) || (e->type == "opening" && !walls.count(refOf(*e, "wall")))) {
      ++out.left;
      continue;
    }
    ids.insert(id);
    out.objects.push_back(id);
  }
  if (ids.empty()) bad("nothing here can be copied");
  for (const auto& [id, e] : from.all) {
    if (e.type == "opening" && walls.count(refOf(e, "wall"))) ids.insert(id);
  }
  auto clip = std::make_unique<doc::Document>();
  clip->begin("Copy");
  try {
    for (const auto& [k, v] : from.document().props) {
      if (!std::holds_alternative<Ref>(v)) clip->set(doc::kDocumentEntity, k, v);
    }
    take(*clip, d, from, ids, doc::kNoEntity, true);
    clip->commit();
  } catch (...) {
    clip->abort();
    throw;
  }
  // As if it had been read from a file: nothing to undo.
  out.clip = doc::Document::fromEntities(clip->snapshot(), clip->nextId());
  out.clip->takePictures(*clip);
  return out;
}

Pasted paste(doc::Document& d, const doc::Document& clip, EntityId space, geom2d::Vec2 by, const std::string& label) {
  const Contents from(clip.snapshot());
  return doc::inTransaction(d, label, [&] {
    const auto on = space ? d.getPending(space) : std::nullopt;
    if (space && !on) throw Error(ErrorKind::NotFound, "there is nothing to paste onto");
    std::set<EntityId> ids;
    Pasted out;
    for (const auto& [id, e] : from.all) {
      const doc::TypeSpec* t = doc::findType(e.type);
      if (!t || (!t->drawable2d && !t->plan) || refOf(e, "owner")) continue;
      if (e.type == "dxf_raw" || e.type == "dwg_raw") continue;
      if (canBeOn(e, on ? &*on : nullptr)) {
        ids.insert(id);
      } else {
        ++out.left;
      }
    }
    if (ids.empty()) bad(from.all.empty() || !out.left ? "there is nothing to paste" : "nothing of it can be here");
    Taken taken = take(d, clip, from, ids, space, false);
    if (by.x != 0 || by.y != 0) {
      doc::edit::transform(d, taken.objects, geom2d::Affine::translate(by), false, label);
    } else {
      for (EntityId id : taken.objects) d.keepExact(id);
    }
    out.objects = std::move(taken.objects);
    return out;
  });
}

}  // namespace aiocad::plan
