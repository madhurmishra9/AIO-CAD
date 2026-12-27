// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/hatching.h"
#include "document/document.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <utility>

#include "document/anchors.h"
#include "document/constraints.h"
#include "document/geometry.h"
#include "document/measure.h"
#include "document/building.h"
#include "document/features.h"
#include "document/shapes.h"
#include "document/sheets.h"
#include "error.h"
#include "expr/expr.h"

namespace aiocad::doc {

namespace {

constexpr size_t kChangeLogLimit = 1024;

Entity makeEntity(const TypeSpec& t, EntityId id, std::string name) {
  Entity e;
  e.id = id;
  e.type = t.name;
  e.name = std::move(name);
  for (const auto& p : t.props) e.props.emplace(p.name, p.def);
  return e;
}

[[noreturn]] void invalid(const std::string& msg) { throw Error(ErrorKind::InvalidArgument, msg); }

// Strict UTF-8 (no overlongs, no surrogates, at most U+10FFFF): names and strings are written
// to JSON files and shown in the UI.
bool validUtf8(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const auto c = static_cast<unsigned char>(s[i]);
    size_t n = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      n = 1;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      n = 2;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      n = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    for (size_t k = 1; k <= n; ++k) {
      if (i + k >= s.size()) return false;
      const auto cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    static constexpr uint32_t kMin[] = {0, 0x80, 0x800, 0x10000};
    if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += n + 1;
  }
  return true;
}

// Types whose names tell their entities apart, for DXF and for expressions and texts that name them.
bool isNamed(const std::string& type) {
  return type == "layer" || type == "block" || type == "variable" || type == "dim_style" || type == "font";
}
std::string noun(const std::string& type) { return type == "dim_style" ? "dimension style" : type; }

std::string describe(const Entity& e) {
  if (e.name.empty()) return e.type + " #" + std::to_string(e.id);
  return e.type + " '" + e.name + "' (#" + std::to_string(e.id) + ")";
}

std::string fmt(double x) {
  std::string s = std::to_string(x);
  while (s.size() > 1 && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

void checkBounds(const Entity& e, const PropSpec& ps, double x) {
  if (ps.minInclusive && x < *ps.minInclusive) invalid(describe(e) + ": '" + ps.name + "' must be at least " + fmt(*ps.minInclusive));
  if (ps.maxInclusive && x > *ps.maxInclusive) invalid(describe(e) + ": '" + ps.name + "' must be at most " + fmt(*ps.maxInclusive));
}

void checkPoint(const Entity& e, const PropSpec& ps, double x, double y) {
  if (!std::isfinite(x) || !std::isfinite(y)) invalid(describe(e) + ": '" + ps.name + "' must be finite");
  if (std::fabs(x) > kMaxLength || std::fabs(y) > kMaxLength) invalid(describe(e) + ": '" + ps.name + "' is too far out");
}

const Anchors* anchorsOf(const Entity& e) {
  auto it = e.props.find(std::string_view("anchors"));
  return it == e.props.end() ? nullptr : std::get_if<Anchors>(&it->second);
}

expr::Expect expectFor(const PropSpec& ps) {
  switch (ps.unit) {
    case Unit::Length: return expr::Expect::Length;
    case Unit::Angle: return expr::Expect::Angle;
    case Unit::None: break;
  }
  return expr::Expect::Number;
}

}  // namespace

Document::Document() {
  const TypeSpec* docT = findType("document");
  const TypeSpec* layerT = findType("layer");
  entities_.emplace(kDocumentEntity, makeEntity(*docT, kDocumentEntity, "Untitled"));
  entities_.emplace(kDefaultLayer, makeEntity(*layerT, kDefaultLayer, "0"));
  nextId_ = kDefaultLayer + 1;
}

std::unique_ptr<Document> Document::fromEntities(std::vector<Entity> entities, EntityId nextId) {
  auto d = std::unique_ptr<Document>(new Document());
  d->entities_.clear();
  Pending p;
  p.label = "load";
  EntityId maxId = 0;
  for (auto& e : entities) {
    if (e.id == kNoEntity) throw Error(ErrorKind::Format, "entity with id 0");
    if (p.touched.count(e.id)) throw Error(ErrorKind::Format, "duplicate entity id " + std::to_string(e.id));
    maxId = std::max(maxId, e.id);
    const EntityId id = e.id;
    p.touched.emplace(id, std::move(e));
  }
  if (nextId <= maxId) throw Error(ErrorKind::Format, "next id " + std::to_string(nextId) + " is not above every entity id");
  auto docIt = p.touched.find(kDocumentEntity);
  if (docIt == p.touched.end() || !docIt->second || docIt->second->type != "document") {
    throw Error(ErrorKind::Format, "missing document settings entity #1");
  }
  try {
    d->validate(p);
  } catch (const Error& e) {
    throw Error(ErrorKind::Format, std::string("invalid document: ") + e.what());
  }
  for (auto& [id, e] : p.touched) {
    d->index(*e, true);
    d->entities_.emplace(id, std::move(*e));
  }
  d->nextId_ = nextId;
  return d;
}

// ------------------------------------------------------------------ reading

std::optional<Entity> Document::get(EntityId id) const {
  std::shared_lock lock(mutex_);
  auto it = entities_.find(id);
  if (it == entities_.end()) return std::nullopt;
  return it->second;
}

std::vector<EntityId> Document::list(std::string_view type) const {
  std::shared_lock lock(mutex_);
  std::vector<EntityId> out;
  for (const auto& [id, e] : entities_) {
    if (type.empty() || e.type == type) out.push_back(id);
  }
  return out;
}

std::vector<EntityId> Document::listIn(std::string_view type, EntityId space) const {
  std::shared_lock lock(mutex_);
  std::vector<EntityId> out;
  for (const auto& [id, e] : entities_) {
    if (e.type != type) continue;
    const Entity* placed = &e;
    if (const auto as = e.props.find("anchors"); as != e.props.end() && !e.props.count("owner")) {
      const Anchors& a = std::get<Anchors>(as->second);
      const auto on = a.empty() ? entities_.end() : entities_.find(a[0].id);
      if (on == entities_.end()) continue;
      placed = &on->second;
    }
    if (spaceOf(*placed) == space) out.push_back(id);
  }
  return out;
}

std::vector<Entity> Document::snapshot() const {
  std::shared_lock lock(mutex_);
  std::vector<Entity> out;
  out.reserve(entities_.size());
  for (const auto& [id, e] : entities_) out.push_back(e);
  return out;
}

size_t Document::size() const {
  std::shared_lock lock(mutex_);
  return entities_.size();
}

EntityId Document::nextId() const {
  std::lock_guard edit(editMutex_);
  std::shared_lock lock(mutex_);
  return nextId_;
}

bool Document::anythingAttached() const {
  std::shared_lock lock(mutex_);
  return !holders_.empty();
}

uint64_t Document::revision() const {
  std::shared_lock lock(mutex_);
  return revision_;
}

uint64_t Document::currentSeq() const { return undo_.empty() ? 0 : undo_.back().seq; }

bool Document::dirty() const {
  std::shared_lock lock(mutex_);
  return currentSeq() != savedSeq_;
}

bool Document::constrained(EntityId id) const {
  std::shared_lock lock(mutex_);
  const auto h = holders_.find(id);
  return h != holders_.end() && std::any_of(h->second.begin(), h->second.end(), [&](EntityId r) {
           const auto e = entities_.find(r);
           return e != entities_.end() && isRule(e->second);
         });
}

HatchState Document::hatchState(EntityId id) const {
  std::shared_lock lock(mutex_);
  const auto find = [&](EntityId i) -> const Entity* {
    const auto e = entities_.find(i);
    return e == entities_.end() ? nullptr : &e->second;
  };
  const Entity* e = find(id);
  return e && e->type == "hatch" ? doc::hatchState(*e, find) : HatchState::Free;
}

SaveSnapshot Document::snapshotForSave() const {
  // Committed state only (an open transaction isn't saved). Commits, undo and redo change
  // entities and the undo stack under the exclusive lock, so this view is consistent.
  std::shared_lock lock(mutex_);
  SaveSnapshot snap;
  snap.entities.reserve(entities_.size());
  std::set<std::string> shown;
  for (const auto& [id, e] : entities_) {
    snap.entities.push_back(e);
    if (const auto m = e.props.find("media"); m != e.props.end()) shown.insert(std::get<std::string>(m->second));
  }
  for (const auto& [id, picture] : pictures_) {
    if (shown.count(id)) snap.pictures.push_back(picture);
  }
  for (const auto& [id, file] : files_) {
    if (shown.count(id)) snap.files.push_back(file);
  }
  snap.nextId = nextId_;
  snap.seq = currentSeq();
  return snap;
}

std::string Document::addPicture(media::PicturePtr picture) {
  std::unique_lock lock(mutex_);
  const std::string id = picture->id;
  if (!pictures_.count(id) && pictures_.size() >= kMaxPictures) throw Error(ErrorKind::State, "there are too many pictures in this drawing");
  pictures_.emplace(id, std::move(picture));
  return id;
}

media::PicturePtr Document::picture(const std::string& id) const {
  std::shared_lock lock(mutex_);
  const auto it = pictures_.find(id);
  return it == pictures_.end() ? nullptr : it->second;
}

std::string Document::addFile(media::FilePtr file) {
  std::unique_lock lock(mutex_);
  const std::string id = file->id;
  if (!files_.count(id) && files_.size() >= kMaxFiles) throw Error(ErrorKind::State, "there are too many imported files in this drawing");
  files_.emplace(id, std::move(file));
  return id;
}

media::FilePtr Document::file(const std::string& id) const {
  std::shared_lock lock(mutex_);
  const auto it = files_.find(id);
  return it == files_.end() ? nullptr : it->second;
}

void Document::takePictures(const Document& from) {
  std::map<std::string, media::PicturePtr> all;
  std::map<std::string, media::FilePtr> files;
  {
    std::shared_lock lock(from.mutex_);
    all = from.pictures_;
    files = from.files_;
  }
  std::unique_lock lock(mutex_);
  pictures_.merge(all);
  files_.merge(files);
}

void Document::takeFonts(const std::vector<Entity>& from) {
  std::set<std::string> have, used;
  for (EntityId id : listPending()) {
    const Entity e = *getPending(id);
    if (e.type == "font") have.insert(std::get<std::string>(e.props.at("media")));
    for (const char* k : {"font", "dim_font"}) {
      if (const auto f = e.props.find(k); f != e.props.end()) used.insert(std::get<std::string>(f->second));
    }
  }
  std::set<std::string> names;
  for (EntityId id : listPending("font")) names.insert(getPending(id)->name);
  for (const Entity& e : from) {
    if (e.type != "font") continue;
    const std::string& media = std::get<std::string>(e.props.at("media"));
    if (!used.count(media) || !have.insert(media).second) continue;
    std::string name = e.name;
    for (int i = 2; !names.insert(name).second; ++i) name = e.name + " " + std::to_string(i);
    const EntityId id = create("font", name);
    for (const auto& [k, v] : e.props) set(id, k, v);
  }
}

void Document::markSavedAt(uint64_t seq) {
  std::unique_lock lock(mutex_);
  savedSeq_ = seq;
}

void Document::markSaved() {
  std::unique_lock lock(mutex_);
  savedSeq_ = currentSeq();
}

void Document::markDirty() {
  std::unique_lock lock(mutex_);
  savedSeq_ = UINT64_MAX;
}

// ------------------------------------------------------------------ editing

bool Document::inTransaction() const {
  std::lock_guard edit(editMutex_);
  return pending_.has_value();
}

void Document::begin(std::string label) {
  std::lock_guard edit(editMutex_);
  if (committing_) throw Error(ErrorKind::State, "the last edit is still being worked out");
  if (pending_) throw Error(ErrorKind::State, "a transaction is already open ('" + pending_->label + "')");
  pending_.emplace();
  pending_->label = label.empty() ? "Edit" : std::move(label);
}

const Entity* Document::lookup(EntityId id) const {
  if (pending_) {
    auto it = pending_->touched.find(id);
    if (it != pending_->touched.end()) return it->second ? &*it->second : nullptr;
  }
  auto it = entities_.find(id);
  return it == entities_.end() ? nullptr : &it->second;
}

std::optional<Entity> Document::getPending(EntityId id) const {
  std::lock_guard edit(editMutex_);
  std::shared_lock lock(mutex_);
  const Entity* e = lookup(id);
  if (!e) return std::nullopt;
  return *e;
}

std::vector<EntityId> Document::listPending(std::string_view type) const {
  std::lock_guard edit(editMutex_);
  std::shared_lock lock(mutex_);
  std::vector<EntityId> out;
  for (const auto& [id, e] : entities_) {
    if (const Entity* now = lookup(id); now && (type.empty() || now->type == type)) out.push_back(id);
  }
  if (pending_) {
    for (const auto& [id, e] : pending_->touched) {
      if (e && (type.empty() || e->type == type) && !entities_.contains(id)) out.push_back(id);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

Entity& Document::touch(EntityId id) {
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  pending_->edited.insert(id);
  auto it = pending_->touched.find(id);
  if (it != pending_->touched.end()) {
    if (!it->second) throw Error(ErrorKind::NotFound, "entity #" + std::to_string(id) + " was removed");
    return *it->second;
  }
  std::shared_lock lock(mutex_);
  auto c = entities_.find(id);
  if (c == entities_.end()) throw Error(ErrorKind::NotFound, "no entity #" + std::to_string(id));
  if (anchorsOf(c->second)) pending_->attached.insert(id);
  return *pending_->touched.emplace(id, c->second).first->second;
}

EntityId Document::create(std::string_view type, std::string name) {
  std::lock_guard edit(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  const TypeSpec* t = findType(type);
  if (!t) throw Error(ErrorKind::InvalidArgument, "unknown entity type '" + std::string(type) + "'");
  if (t->singleton) throw Error(ErrorKind::InvalidArgument, "'" + t->name + "' can't be created");

  std::shared_lock lock(mutex_);
  const EntityId id = nextId_;
  if (name.empty() && !t->drawable2d && !t->plan && t->name != "constraint" && t->name != "projection") {
    // "Box 3": the first number not used by an entity of the same type. Drawing entities stay
    // unnamed, as in DXF (a drawing has tens of thousands; the UI labels them by type and id), and
    // so do plan objects (a room is named by the user).
    std::set<std::string> used;
    for (const auto& [eid, e] : entities_) {
      if (const Entity* m = lookup(eid); m && m->type == t->name) used.insert(m->name);
    }
    for (const auto& [eid, e] : pending_->touched) {
      if (e && e->type == t->name) used.insert(e->name);
    }
    for (int n = 1;; ++n) {
      name = t->displayName + " " + std::to_string(n);
      if (!used.count(name)) break;
    }
  }
  Entity e = makeEntity(*t, id, std::move(name));
  // Refs without a default point at the document's current layer.
  for (auto& [pname, v] : e.props) {
    const PropSpec* ps = t->prop(pname);
    if (ps->kind == ValueKind::Ref && std::get<Ref>(v).id == kNoEntity && ps->refType == "layer" && !ps->nullable) {
      const Entity* d = lookup(kDocumentEntity);
      v = d->props.at("current_layer");
    }
  }
  if (t->step) {
    // Last, or just before the rollback bar.
    const EntityId bar = std::get<Ref>(lookup(kDocumentEntity)->props.at("rollback")).id;
    const Entity* stop = bar == kNoEntity ? nullptr : lookup(bar);
    const double end = stop ? std::get<double>(stop->props.at("order")) : HUGE_VAL;
    double last = -HUGE_VAL;
    const auto see = [&](const Entity* s) {
      if (!s || !findType(s->type)->step) return;
      const double at = std::get<double>(s->props.at("order"));
      if (at < end || (at == end && s->id < bar)) last = std::max(last, at);
    };
    for (const auto& [eid, _] : entities_) see(lookup(eid));
    for (const auto& [eid, x] : pending_->touched) see(x && !entities_.contains(eid) ? &*x : nullptr);
    double& order = std::get<double>(e.props.at("order"));
    if (last == -HUGE_VAL) {
      order = stop ? end - 1 : 1;
    } else {
      order = stop ? last + (end - last) / 2 : std::floor(last) + 1;
    }
  }
  lock.unlock();
  if (anchorsOf(e)) pending_->attached.insert(id);
  pending_->touched[id] = std::move(e);
  ++nextId_;  // ids are never reused, even if this transaction is aborted
  return id;
}

void Document::set(EntityId id, std::string_view prop, Value value) {
  std::lock_guard edit(editMutex_);
  Entity& e = touch(id);
  const TypeSpec* t = findType(e.type);
  const PropSpec* ps = t ? t->prop(prop) : nullptr;
  if (!ps) throw Error(ErrorKind::NotFound, describe(e) + " has no property '" + std::string(prop) + "'");
  if (kindOf(value) != ps->kind) {
    throw Error(ErrorKind::InvalidArgument, "property '" + ps->name + "' is a " + kindName(ps->kind) + ", not a " +
                                                kindName(kindOf(value)));
  }
  e.props[ps->name] = std::move(value);
  e.exprs.erase(ps->name);  // a typed value replaces an expression
}

void Document::setExpression(EntityId id, std::string_view prop, std::string text) {
  std::lock_guard edit(editMutex_);
  Entity& e = touch(id);
  const TypeSpec* t = findType(e.type);
  const PropSpec* ps = t ? t->prop(prop) : nullptr;
  if (!ps) throw Error(ErrorKind::NotFound, describe(e) + " has no property '" + std::string(prop) + "'");
  if (ps->kind != ValueKind::Number) {
    throw Error(ErrorKind::InvalidArgument, "only number properties can hold an expression ('" + ps->name + "')");
  }
  if (text.empty()) {
    e.exprs.erase(ps->name);
    return;
  }
  (void)expr::variablesIn(text);  // syntax check now; the value is computed on commit
  e.exprs[ps->name] = std::move(text);
}

void Document::rename(EntityId id, std::string name) {
  std::lock_guard edit(editMutex_);
  touch(id).name = std::move(name);
}

void Document::remove(EntityId id) {
  std::lock_guard edit(editMutex_);
  Entity& e = touch(id);
  const TypeSpec* t = findType(e.type);
  if (t && t->singleton) throw Error(ErrorKind::InvalidArgument, describe(e) + " can't be removed");
  pending_->touched[id].reset();
}

void Document::abort() {
  std::lock_guard edit(editMutex_);
  pending_.reset();
}

void Document::resolveExpressions(Pending& p) const {
  // Callers hold editMutex_, and every writer of entities_ does too, so reading it is safe here.
  auto find = [&](EntityId id) -> const Entity* {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };
  auto touchP = [&](EntityId id) -> Entity& {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return *it->second;
    return *p.touched.emplace(id, entities_.at(id)).first->second;
  };

  // Anything to do? Variables, units or bindings changed (a removed variable counts).
  bool trigger = false;
  for (const auto& [id, pe] : p.touched) {
    const Entity* old = nullptr;
    if (auto c = entities_.find(id); c != entities_.end()) old = &c->second;
    if (pe && (pe->type == "variable" || id == kDocumentEntity || !pe->exprs.empty())) trigger = true;
    if (old && old->type == "variable") trigger = true;
  }
  if (!trigger) return;

  // Variables by name, merged view.
  std::map<std::string, EntityId, std::less<>> vars;
  auto collect = [&](EntityId id) {
    const Entity* e = find(id);
    if (e && e->type == "variable") vars[e->name] = id;
  };
  for (const auto& [id, e] : entities_) collect(id);
  for (const auto& [id, e] : p.touched) collect(id);

  const Entity* docE = find(kDocumentEntity);
  expr::Context ctx;
  ctx.lengthUnit = expr::lengthUnitOf(std::get<std::string>(docE->props.at("units")));

  // Evaluate variables depth-first in dependency order; a variable refers to others by name.
  std::map<std::string, expr::Quantity, std::less<>> done;
  std::vector<std::string> stack;
  std::function<expr::Quantity(const std::string&)> eval = [&](const std::string& name) -> expr::Quantity {
    if (auto d = done.find(name); d != done.end()) return d->second;
    if (std::find(stack.begin(), stack.end(), name) != stack.end()) {
      std::string chain;
      for (auto it = std::find(stack.begin(), stack.end(), name); it != stack.end(); ++it) chain += *it + " → ";
      invalid("variables refer to each other: " + chain + name);
    }
    if (stack.size() > 256) invalid("variables refer to each other too deeply");
    const Entity* v = find(vars.at(name));
    stack.push_back(name);
    expr::Context c = ctx;
    c.variable = [&](std::string_view n) -> std::optional<expr::Quantity> {
      auto it = vars.find(n);
      if (it == vars.end()) return std::nullopt;
      return eval(std::string(n));
    };
    expr::Quantity q;
    const std::string& text = std::get<std::string>(v->props.at("expression"));
    try {
      q = expr::evaluate(text, c);
    } catch (const expr::ExprError& err) {
      invalid("variable " + name + " = " + text + ": " + err.what());
    }
    stack.pop_back();
    done[name] = q;
    return q;
  };
  for (const auto& [name, id] : vars) {
    const expr::Quantity q = eval(name);
    const Entity* v = find(id);
    if (std::get<double>(v->props.at("value")) != q.value || std::get<int64_t>(v->props.at("length")) != q.length ||
        std::get<int64_t>(v->props.at("angle")) != q.angle) {
      Entity& w = touchP(id);
      w.props["value"] = q.value;
      w.props["length"] = int64_t{q.length};
      w.props["angle"] = int64_t{q.angle};
    }
  }

  // Bound properties, everywhere (a variable may be used anywhere).
  ctx.variable = [&](std::string_view n) -> std::optional<expr::Quantity> {
    auto it = done.find(n);
    if (it == done.end()) return std::nullopt;
    return it->second;
  };
  auto bind = [&](EntityId id) {
    const Entity* e = find(id);
    if (!e || e->exprs.empty()) return;
    const TypeSpec* t = findType(e->type);
    if (!t) return;  // validate() reports it
    for (const auto& [prop, text] : e->exprs) {
      const PropSpec* ps = t->prop(prop);
      if (!ps || ps->kind != ValueKind::Number) continue;  // validate() reports it
      double x = 0;
      try {
        x = expr::evaluateFor(text, expectFor(*ps), ctx);
      } catch (const expr::ExprError& err) {
        invalid(describe(*e) + ": " + prop + " = " + text + ": " + err.what());
      }
      if (std::get<double>(e->props.at(prop)) != x) {
        touchP(id).props[prop] = x;
        e = find(id);  // touchP may have copied it
      }
    }
  };
  std::vector<EntityId> ids;
  for (const auto& [id, e] : entities_) ids.push_back(id);
  for (const auto& [id, e] : p.touched) ids.push_back(id);
  std::sort(ids.begin(), ids.end());
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  for (EntityId id : ids) bind(id);
}

void Document::index(const Entity& e, bool add) {
  const Anchors* as = anchorsOf(e);
  if (!as) return;
  if (isRule(e)) constraints_ += add ? size_t(1) : size_t(-1);
  for (const auto& a : *as) {
    if (add) {
      holders_[a.id].insert(e.id);
    } else if (auto h = holders_.find(a.id); h != holders_.end()) {
      h->second.erase(e.id);
      if (h->second.empty()) holders_.erase(h);
    }
  }
}

// An edit may remove or reshape something that others are attached to. A constraint on it goes, a
// dimension goes with a deleted object and is let go otherwise, a hatch keeps its shape.
void Document::dropLostAnchors(Pending& p) const {
  auto find = [&](EntityId id) -> const Entity* {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };
  std::set<EntityId> ids;
  for (const auto& [id, e] : p.touched) {
    if (auto h = holders_.find(id); h != holders_.end()) ids.insert(h->second.begin(), h->second.end());
  }
  for (EntityId id : ids) {
    const Entity* e = find(id);
    const Anchors* as = e ? anchorsOf(*e) : nullptr;
    // Anchors set by this transaction must be right: validate() reports them.
    if (!as || *as != *anchorsOf(entities_.at(id))) continue;
    const auto lost = [&](const Anchor& a) { return !resolves(a, find); };
    bool drop = std::any_of(as->begin(), as->end(), lost);
    if (!drop && !p.edited.count(id)) {
      try {
        checkAnchors(*e, find);  // e.g. a polyline segment that was a line and is now an arc
      } catch (const Error&) {
        drop = true;
      }
    }
    if (!drop) continue;
    const bool deleted = std::any_of(as->begin(), as->end(), [&](const Anchor& a) { return !find(a.id); });
    if (isRule(*e)) ++p.lost;
    if (e->type == "constraint" || e->type == "projection" || (e->type == "dimension" && deleted)) {
      p.touched[id].reset();
      continue;
    }
    Entity changed = *e;
    Anchors& left = std::get<Anchors>(changed.props.at("anchors"));
    if (e->type == "hatch") {
      std::erase_if(left, lost);
    } else {
      left.clear();
      changed.props["driving"] = false;
      changed.exprs.erase("length");
      changed.exprs.erase("angle");
    }
    p.touched[id] = std::move(changed);
  }
}

RuleView Document::viewOf(const Pending& p, bool committing) const {
  // Attachments the transaction made; ones it removed are found out by looking at the holder.
  auto added = std::make_shared<std::map<EntityId, std::set<EntityId>>>();
  const auto look = [&](EntityId id, const std::optional<Entity>& e) {
    if (const Anchors* as = e ? anchorsOf(*e) : nullptr) {
      for (const auto& a : *as) (*added)[a.id].insert(id);
    }
  };
  if (committing) {
    for (const auto& [id, e] : p.touched) look(id, e);
  } else {  // edits ask often: once for each piece
    for (EntityId id : p.attached) look(id, p.touched.at(id));
  }
  return {[this, &p](EntityId id) -> const Entity* {
            auto it = p.touched.find(id);
            if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
            auto c = entities_.find(id);
            return c == entities_.end() ? nullptr : &c->second;
          },
          [this, &p, added](EntityId id) {
            std::set<EntityId> out;
            if (auto h = holders_.find(id); h != holders_.end()) out = h->second;
            if (auto h = added->find(id); h != added->end()) out.insert(h->second.begin(), h->second.end());
            std::erase_if(out, [&](EntityId h) {
              auto t = p.touched.find(h);
              if (t == p.touched.end()) return false;
              return !t->second || std::none_of(anchorsOf(*t->second)->begin(), anchorsOf(*t->second)->end(),
                                                [&](const Anchor& a) { return a.id == id; });
            });
            return out;
          }};
}

RuleView Document::pendingView() const {
  std::lock_guard edit(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  return viewOf(*pending_, false);
}

void Document::keepRules(Pending& p, const std::function<bool()>& cancelled) const {
  if (constraints_ == 0 &&
      std::none_of(p.touched.begin(), p.touched.end(), [](const auto& t) { return t.second && isRule(*t.second); })) {
    return;
  }
  const RuleView before{[&](EntityId id) -> const Entity* {
                          auto c = entities_.find(id);
                          return c == entities_.end() ? nullptr : &c->second;
                        },
                        {}};
  std::set<EntityId> touched, created;
  for (const auto& [id, e] : p.touched) {
    touched.insert(id);
    const Anchors* as = e ? anchorsOf(*e) : nullptr;
    if (!as) continue;
    const Entity* old = before.find(id);
    if (isRule(*e) && (!old || !isRule(*old) || old->type != e->type ||
                        (e->type != "projection" && old->props.at("kind") != e->props.at("kind")) || *anchorsOf(*old) != *as)) {
      created.insert(id);
    }
  }
  const RuleView now = viewOf(p);
  for (auto& [id, e] : solveRules(before, now, touched, created, p.rigid, p.strictRules, cancelled)) {
    p.touched[id] = std::move(e);
  }
}

// What is deleted leaves its group, and a group of one is none. Dimensions go back to the document's look when
// their style goes.
void Document::followGroups(Pending& p) const {
  std::set<EntityId> gone;
  std::map<EntityId, EntityId> taken;  // by a new group: an object is in one group
  for (const auto& [id, e] : p.touched) {
    if (entities_.count(id)) {
      if (!e) gone.insert(id);
    } else if (e && e->type == "group") {
      for (EntityId m : std::get<Refs>(e->props.at("members"))) taken[m] = id;
    }
  }
  if (gone.empty() && taken.empty()) return;
  // Texts in a font that goes are written in the app's own. (Two entities may have the same file.)
  std::set<std::string> fonts;
  for (EntityId id : gone) {
    if (const Entity& e = entities_.at(id); e.type == "font") fonts.insert(std::get<std::string>(e.props.at("media")));
  }
  if (!fonts.empty()) {
    const auto stays = [&](const Entity& e) {
      if (e.type == "font") fonts.erase(std::get<std::string>(e.props.at("media")));
    };
    for (const auto& [id, e] : entities_) {
      if (!p.touched.count(id)) stays(e);
    }
    for (const auto& [id, e] : p.touched) {
      if (e) stays(*e);
    }
  }
  std::vector<Entity> changed;
  const auto look = [&](const Entity& e) {
    if (e.type == "group") {
      const auto leaves = [&](EntityId id) {
        const auto t = taken.find(id);
        return gone.count(id) > 0 || (t != taken.end() && t->second != e.id);
      };
      const Refs& m = std::get<Refs>(e.props.at("members"));
      if (std::none_of(m.begin(), m.end(), leaves)) return;
      changed.push_back(e);
      std::erase_if(std::get<Refs>(changed.back().props.at("members")), leaves);
    } else if (e.type == "dimension" && gone.count(std::get<Ref>(e.props.at("style")).id)) {
      changed.push_back(e);
      changed.back().props["style"] = Ref{};
    }
    if (fonts.empty()) return;
    for (const char* k : {"font", "dim_font"}) {
      const auto f = e.props.find(k);
      if (f == e.props.end() || !fonts.count(std::get<std::string>(f->second))) continue;
      if (changed.empty() || changed.back().id != e.id) changed.push_back(e);
      changed.back().props[k] = std::string("sans");
    }
  };
  for (const auto& [id, e] : entities_) {
    if (!p.touched.count(id)) look(e);
  }
  for (const auto& [id, e] : p.touched) {
    if (e) look(*e);
  }
  for (Entity& e : changed) {
    const EntityId id = e.id;
    if (e.type == "group" && std::get<Refs>(e.props.at("members")).size() < 2) {
      p.touched[id].reset();
    } else {
      p.touched[id] = std::move(e);
    }
  }
}

void Document::followSheets(Pending& p) const {
  std::set<EntityId> gone;
  bool views = false;
  for (const auto& [id, e] : p.touched) {
    if (e) {
      views = views || e->type == "view";
    } else if (const auto c = entities_.find(id); c != entities_.end()) {
      const std::string& t = c->second.type;
      if (t == "sheet" || t == "view" || t == "layer" || t == "body" || t == "level" || t == "assembly" || t == "instance") gone.insert(id);
    }
  }
  if (gone.empty() && !views) return;
  const auto find = [&](EntityId id) -> const Entity* {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };
  std::set<EntityId> all;
  for (const auto& [id, e] : entities_) all.insert(id);
  for (const auto& [id, e] : p.touched) all.insert(id);
  if (!gone.empty()) {
    // First what is in a sheet, floor or assembly that is gone, then parts of a body, then views of
    // a floor or an assembly, then what is on a view.
    for (const char* on : {"owner", "body", "floor", "assembly", "view"}) {
      for (EntityId id : all) {
        const Entity* e = find(id);
        const auto r = e ? e->props.find(std::string_view(on)) : decltype(e->props.end()){};
        if (!e || r == e->props.end() || !gone.count(std::get<Ref>(r->second).id)) continue;
        if (on == std::string_view("body") && e->type != "instance") continue;  // steps: steps::removeBody
        if (e->type == "view" || e->type == "instance") gone.insert(id);
        p.touched[id].reset();
      }
    }
    for (EntityId id : all) {
      const Entity* e = find(id);
      if (!e || e->type == "layer") continue;
      const TypeSpec* t = findType(e->type);
      const auto lost = [&](const ShapeRef& s) { return gone.count(s.of) > 0; };
      if (e->type == "view") {
        const Refs& hidden = std::get<Refs>(e->props.at("hidden"));
        const bool orphan = gone.count(std::get<Ref>(e->props.at("parent")).id) > 0;
        if (!orphan && std::none_of(hidden.begin(), hidden.end(), [&](EntityId h) { return gone.count(h) > 0; })) continue;
        Entity changed = *e;
        std::erase_if(std::get<Refs>(changed.props.at("hidden")), [&](EntityId h) { return gone.count(h) > 0; });
        if (orphan) {  // it stays as it is
          changed.props["parent"] = Ref{};
          changed.props["align"] = std::string("none");
        }
        p.touched[id] = std::move(changed);
      } else if (e->type == "table" && gone.count(std::get<Ref>(e->props.at("of")).id)) {  // it keeps its texts
        Entity changed = *e;
        changed.props["of"] = Ref{}, changed.props["source"] = std::string();
        p.touched[id] = std::move(changed);
      } else if (e->type == "mate") {
        const Shapes& on = std::get<Shapes>(e->props.at("shapes"));
        if (std::any_of(on.begin(), on.end(), lost)) p.touched[id].reset();
      } else if (t && t->drawable2d && t->prop("shapes")) {
        const Shapes& on = std::get<Shapes>(e->props.at("shapes"));
        if (std::none_of(on.begin(), on.end(), lost)) continue;
        if (e->type == "centre_mark") {
          p.touched[id].reset();
          continue;
        }
        Entity changed = *e;
        changed.props["shapes"] = Shapes{};
        if (e->type == "dimension") changed.props["lost"] = true;
        p.touched[id] = std::move(changed);
      }
    }
  }
  // Parents before what follows them. validate() refuses loops, so they are only left alone here.
  std::set<EntityId> done;
  const std::function<void(EntityId, int)> follow = [&](EntityId id, int depth) {
    const Entity* e = find(id);
    if (!e || e->type != "view" || depth > 100 || !done.insert(id).second) return;
    const EntityId up = std::get<Ref>(e->props.at("parent")).id;
    const Entity* parent = find(up);
    if (!parent || parent->type != "view" || up == id) return;
    follow(up, depth + 1);
    e = find(id), parent = find(up);
    Entity now = followParent(*e, *parent);
    if (now.props != e->props) p.touched[id] = std::move(now);
  };
  for (EntityId id : all) follow(id, 0);
}

void Document::followGeometry(Pending& p) const {
  const auto find = [&](EntityId id) -> const Entity* {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };
  const auto before = [&](EntityId id) -> const Entity* {
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };
  std::set<EntityId> ids;
  for (const auto& [id, e] : p.touched) {
    if (auto h = holders_.find(id); h != holders_.end()) ids.insert(h->second.begin(), h->second.end());
    if (e && (e->type == "dimension" || e->type == "hatch")) ids.insert(id);
  }
  for (EntityId id : ids) {
    const Entity* e = find(id);
    if (!e) continue;
    if (e->type == "hatch") {
      const Entity* old = before(id);
      if (!old || anchorsOf(*old)->empty() || anchorsOf(*e)->empty()) continue;
      const auto moved = [&](const Anchor& a) {
        const Entity *was = before(a.id), *is = find(a.id);
        return was != is && (!was || !is || was->props != is->props);
      };
      const bool own = old->props.at("vertices") != e->props.at("vertices") || old->props.at("loops") != e->props.at("loops");
      const Anchors& was = *anchorsOf(*old);
      const bool boundary = *anchorsOf(*e) != was || std::any_of(was.begin(), was.end(), moved);
      if (!own && !boundary) continue;
      if (own && doc::hatchState(*e, find) == HatchState::Follows) continue;  // moved along with it
      std::optional<Boundary> to;
      if (boundary) {
        try {
          to = followBoundary(*old, before, *e, find);
        } catch (const Error&) {  // too much geometry: it stays as it is
        }
      }
      if (!to && !own) continue;  // the boundary is open: it keeps its last shape
      Entity changed = *e;
      if (to) {
        changed.props["vertices"] = std::move(to->vertices);
        changed.props["loops"] = std::move(to->loops);
      } else {
        changed.props["anchors"] = Anchors{};  // moved away from its boundary
      }
      p.touched[id] = std::move(changed);
      continue;
    }
    if (e->type != "dimension") continue;
    const auto pts = followedPoints(*e, find);
    if (pts && *pts != std::get<Points>(e->props.at("points"))) {
      Entity moved = *e;
      moved.props["points"] = *pts;
      p.touched[id] = std::move(moved);
      e = find(id);
    }
    if (!isRule(*e)) continue;
    // What a driving dimension shows is what it was set to.
    const bool angle = std::get<std::string>(e->props.at("kind")) == "angular";
    const double want = std::get<double>(e->props.at(angle ? "angle" : "length")), is = measure(*e);
    if (!(std::fabs(is - want) <= 1e-6 + 1e-9 * std::fabs(want))) {
      throw RuleError(ErrorKind::Conflict, "The geometry can't reach " + ruleTitle(*e) + " from where it is", {id});
    }
  }
}

void validateEntity(const Entity& e, const std::function<const Entity*(EntityId)>& find) {
  const TypeSpec* t = findType(e.type);
  if (!t) invalid("unknown entity type '" + e.type + "' (#" + std::to_string(e.id) + ")");
  if (t->singleton && e.id != kDocumentEntity) invalid(describe(e) + ": only one " + t->name + " is allowed");
  if (e.props.size() != t->props.size()) invalid(describe(e) + " has unknown or missing properties");
  for (const auto& ps : t->props) {
    auto it = e.props.find(ps.name);
    if (it == e.props.end()) invalid(describe(e) + " is missing property '" + ps.name + "'");
    const Value& v = it->second;
    if (kindOf(v) != ps.kind) invalid(describe(e) + ": '" + ps.name + "' must be a " + kindName(ps.kind));
    switch (ps.kind) {
      case ValueKind::Number: {
        const double x = std::get<double>(v);
        if (!std::isfinite(x)) invalid(describe(e) + ": '" + ps.name + "' must be a finite number");
        if ((ps.unit == Unit::Length || ps.unit == Unit::Angle) && std::fabs(x) > kMaxLength) {
          invalid(describe(e) + ": '" + ps.name + "' is too large");
        }
        if (ps.minExclusive && !(x > *ps.minExclusive)) {
          invalid(describe(e) + ": '" + ps.name + "' must be greater than " + fmt(*ps.minExclusive));
        }
        checkBounds(e, ps, x);
        break;
      }
      case ValueKind::Int: {
        const int64_t x = std::get<int64_t>(v);
        checkBounds(e, ps, static_cast<double>(x));
        if (ps.name == "lineweight" && !validLineWeight(x)) {
          invalid(describe(e) + ": " + std::to_string(x) + " isn't a DXF line weight");
        }
        break;
      }
      case ValueKind::Point: checkPoint(e, ps, std::get<Point>(v).x, std::get<Point>(v).y); break;
      case ValueKind::Points: {
        const Points& pts = std::get<Points>(v);
        if (pts.size() > (ps.maxItems ? ps.maxItems : kMaxListItems)) invalid(describe(e) + ": '" + ps.name + "' has too many points");
        for (const auto& q : pts) {
          checkPoint(e, ps, q.x, q.y);
          if (!std::isfinite(q.w)) invalid(describe(e) + ": '" + ps.name + "' must be finite");
        }
        break;
      }
      case ValueKind::Numbers: {
        const Numbers& xs = std::get<Numbers>(v);
        if (xs.size() > (ps.maxItems ? ps.maxItems : kMaxListItems)) invalid(describe(e) + ": '" + ps.name + "' has too many values");
        for (double x : xs) {
          if (!std::isfinite(x) || std::fabs(x) > kMaxLength) invalid(describe(e) + ": '" + ps.name + "' must be finite");
        }
        break;
      }
      case ValueKind::String:
        if (std::get<std::string>(v).size() > (ps.maxItems ? ps.maxItems : kMaxStringBytes)) {
          invalid(describe(e) + ": '" + ps.name + "' is too long");
        }
        if (!validUtf8(std::get<std::string>(v))) invalid(describe(e) + ": '" + ps.name + "' is not valid UTF-8");
        if (!ps.choices.empty() &&
            std::find(ps.choices.begin(), ps.choices.end(), std::get<std::string>(v)) == ps.choices.end()) {
          invalid(describe(e) + ": '" + std::get<std::string>(v) + "' is not a valid " + ps.name);
        }
        break;
      case ValueKind::Ref: {
        if (ps.nullable && std::get<Ref>(v).id == kNoEntity) break;
        const Entity* target = find(std::get<Ref>(v).id);
        if (!target) invalid(describe(e) + ": '" + ps.name + "' points to a missing entity");
        if (!ps.accepts(target->type)) {
          std::string types = ps.refType;
          for (size_t i; (i = types.find('|')) != std::string::npos;) types.replace(i, 1, " or ");
          invalid(describe(e) + ": '" + ps.name + "' must point to a " + types);
        }
        if (ps.name == "owner" && target->type == "sketch" && !sketchable(e.type)) {
          invalid(describe(e) + " can't be in a sketch");
        }
        break;
      }
      case ValueKind::Strings: {
        const Strings& s = std::get<Strings>(v);
        if (s.size() > (ps.maxItems ? ps.maxItems : kMaxListItems)) invalid(describe(e) + ": '" + ps.name + "' has too many entries");
        size_t bytes = 0;
        for (const std::string& x : s) {
          bytes += x.size();
          if (bytes > kMaxStringBytes) invalid(describe(e) + ": '" + ps.name + "' is too long");
          if (!validUtf8(x)) invalid(describe(e) + ": '" + ps.name + "' is not valid UTF-8");
        }
        break;
      }
      case ValueKind::Refs: {
        const Refs& r = std::get<Refs>(v);
        if (r.size() > (ps.maxItems ? ps.maxItems : kMaxListItems)) invalid(describe(e) + ": '" + ps.name + "' has too many entries");
        for (EntityId id : r) {
          const Entity* target = find(id);
          if (!target || !ps.accepts(target->type)) invalid(describe(e) + ": '" + ps.name + "' points to something else or nothing");
        }
        break;
      }
      case ValueKind::Anchors: {
        const size_t limit = ps.maxItems ? ps.maxItems : kMaxListItems;
        if (std::get<Anchors>(v).size() > limit) invalid(describe(e) + ": '" + ps.name + "' has too many entries");
        break;  // checkAnchors() below checks what they refer to
      }
      case ValueKind::Shapes:
        try {
          checkShapes(ps, std::get<Shapes>(v), find);
        } catch (const Error& err) {
          invalid(describe(e) + ": " + err.what());
        }
        break;
      default: break;
    }
  }
  if (e.name.size() > 255) invalid(describe(e) + ": name is longer than 255 bytes");
  if (!validUtf8(e.name)) invalid("entity #" + std::to_string(e.id) + ": name is not valid UTF-8");
  for (const auto& [prop, text] : e.exprs) {
    const PropSpec* ps = t->prop(prop);
    if (!ps || ps->kind != ValueKind::Number) invalid(describe(e) + ": '" + prop + "' can't hold an expression");
    if (text.empty() || text.size() > expr::kMaxLength || !validUtf8(text)) {
      invalid(describe(e) + ": the expression for '" + prop + "' is empty, too long or not UTF-8");
    }
  }
  if (e.type == "variable" && !expr::validVariableName(e.name)) {
    invalid("'" + e.name + "' can't name a variable: use letters, digits and _, not starting with a digit, "
            "and not a unit or function name");
  }
  if (t->check) {
    try {
      t->check(e);
    } catch (const Error& err) {
      invalid(describe(e) + ": " + err.what());
    }
  }
  if (t->prop("view") || t->name == "view") {
    try {
      checkOnSheet(e, find);
    } catch (const Error& err) {
      invalid(describe(e) + ": " + err.what());
    }
  }
  if (t->step || e.type == "mate" || e.type == "view") {
    try {
      checkFeatureLinks(e, find);
    } catch (const Error& err) {
      invalid(describe(e) + ": " + err.what());
    }
  }
  if (e.type == "opening") {
    try {
      checkOnFloor(e, find);
    } catch (const Error& err) {
      invalid(describe(e) + ": " + err.what());
    }
  }
  if (t->prop("anchors")) {
    try {
      checkAnchors(e, find);
    } catch (const Error& err) {
      invalid(describe(e) + ": " + err.what());
    }
  }
}

void Document::validate(const Pending& p) const {
  // Merged view: committed entities overlaid with the pending ones.
  auto find = [&](EntityId id) -> const Entity* {
    auto it = p.touched.find(id);
    if (it != p.touched.end()) return it->second ? &*it->second : nullptr;
    auto c = entities_.find(id);
    return c == entities_.end() ? nullptr : &c->second;
  };

  // Entities on a locked layer can't be changed or removed, unless this transaction locked it.
  // Expression updates (variables changing) still reach them.
  for (EntityId id : p.edited) {
    auto c = entities_.find(id);
    if (c == entities_.end()) continue;  // created in this transaction
    auto l = c->second.props.find("layer");
    if (l == c->second.props.end() || c->second.type == "dxf_raw") continue;
    const EntityId layerId = std::get<Ref>(l->second).id;
    auto committedLayer = entities_.find(layerId);
    const Entity* layer = find(layerId);
    if (committedLayer == entities_.end() || !layer || !std::get<bool>(committedLayer->second.props.at("locked")) ||
        !std::get<bool>(layer->props.at("locked"))) {
      continue;
    }
    auto pe = p.touched.find(id);
    if (pe != p.touched.end() && pe->second && pe->second->props == c->second.props &&
        pe->second->name == c->second.name && pe->second->exprs == c->second.exprs) {
      continue;  // touched but unchanged
    }
    invalid(describe(c->second) + " is on locked layer '" + layer->name + "'");
  }

  bool removedAny = false;
  bool layersTouched = false;
  for (const auto& [id, pe] : p.touched) {
    if (!pe) {
      removedAny = true;
      layersTouched = true;
      continue;
    }
    const Entity& e = *pe;
    if (e.id != id) invalid("entity id mismatch for #" + std::to_string(id));
    if (isNamed(e.type)) layersTouched = true;
    validateEntity(e, find);
  }

  size_t steps = 0;
  bool stepsTouched = false;
  const auto isStep = [](const Entity& e) {
    const TypeSpec* t = findType(e.type);
    return t && t->step;
  };
  for (const auto& [id, pe] : p.touched) stepsTouched = stepsTouched || (pe && isStep(*pe) && !entities_.count(id));
  if (stepsTouched) {
    for (const auto& [id, e] : entities_) steps += !p.touched.count(id) && isStep(e);
    for (const auto& [id, e] : p.touched) steps += e && isStep(*e);
    if (steps > kMaxSteps) invalid("a document can hold at most " + std::to_string(kMaxSteps) + " sketches and features");
  }

  for (const auto& [type, most] : {std::pair{"sheet", kMaxSheets}, std::pair{"view", kMaxViews}, std::pair{"level", kMaxLevels},
                                   std::pair{"assembly", kMaxAssemblies}, std::pair{"instance", kMaxInstances}, std::pair{"mate", kMaxMates}}) {
    if (std::none_of(p.touched.begin(), p.touched.end(), [&, t = type](const auto& x) {
          return x.second && x.second->type == t && !entities_.count(x.first);
        })) {
      continue;
    }
    size_t n = 0;
    for (const auto& [id, e] : entities_) n += !p.touched.count(id) && e.type == type;
    for (const auto& [id, e] : p.touched) n += e && e->type == type;
    if (n > most) invalid("a document can hold at most " + std::to_string(most) + " " + (type == std::string_view("assembly") ? "assemblie" : type) + "s");
  }

  size_t rules = constraints_;
  for (const auto& [id, pe] : p.touched) {
    if (auto c = entities_.find(id); c != entities_.end() && isRule(c->second)) --rules;
    if (pe && isRule(*pe)) ++rules;
  }
  if (rules > kMaxConstraints) invalid("a document can hold at most " + std::to_string(kMaxConstraints) + " constraints");

  if (layersTouched) {
    // Layer, block, variable, style and font names are unique and non-empty (DXF requires it for layers and
    // blocks; expressions need it for variables); at least one layer remains.
    std::set<std::pair<std::string, std::string>> names;
    size_t layers = 0;
    auto checkLayer = [&](const Entity& e) {
      if (!isNamed(e.type)) return;
      if (e.type == "layer") ++layers;
      if (e.name.empty()) invalid("a " + noun(e.type) + " needs a name");
      if (!names.insert({e.type, e.name}).second) invalid("there is already a " + noun(e.type) + " named '" + e.name + "'");
    };
    for (const auto& [id, e] : entities_) {
      if (!p.touched.count(id)) checkLayer(e);
    }
    for (const auto& [id, e] : p.touched) {
      if (e) checkLayer(*e);
    }
    if (layers == 0) invalid("a document needs at least one layer");
  }

  if (removedAny) {
    // Nothing that remains may reference a removed entity.
    auto checkRefs = [&](const Entity& e) {
      std::vector<EntityId> targets;
      for (const auto& [n, v] : e.props) {
        if (const Ref* r = std::get_if<Ref>(&v)) targets.push_back(r->id);
        if (const Shapes* shapes = std::get_if<Shapes>(&v)) {
          for (const ShapeRef& s : *shapes) targets.push_back(s.of);
        }
        if (const Refs* refs = std::get_if<Refs>(&v)) targets.insert(targets.end(), refs->begin(), refs->end());
      }
      for (const EntityId target : targets) {
        auto it = p.touched.find(target);
        if (it != p.touched.end() && !it->second) {
          const Entity* gone = nullptr;
          auto c = entities_.find(target);
          if (c != entities_.end()) gone = &c->second;
          invalid((gone ? describe(*gone) : "#" + std::to_string(target)) + " is still used by " + describe(e));
        }
      }
    };
    for (const auto& [id, e] : entities_) {
      if (!p.touched.count(id)) checkRefs(e);
    }
    for (const auto& [id, e] : p.touched) {
      if (e) checkRefs(*e);
    }
  }
}

void Document::strictRules() {
  std::lock_guard edit(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  pending_->strictRules = true;
}

void Document::keepExact(EntityId id) {
  std::lock_guard edit(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  pending_->rigid.insert(id);
}

void Document::countLostRule() {
  std::lock_guard edit(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  ++pending_->lost;
}

size_t Document::lostRules() const {
  std::lock_guard edit(editMutex_);
  return lostRules_;
}

void Document::refuse(const RuleError& e) {
  std::lock_guard edit(editMutex_);
  ruleErrors_ = e.rules();
  throw e;
}

std::vector<EntityId> Document::ruleErrors() const {
  std::lock_guard edit(editMutex_);
  return ruleErrors_;
}

void Document::commit(const std::function<bool()>& cancelled) {
  Pending p;
  {
    std::lock_guard edit(editMutex_);
    if (!pending_) throw Error(ErrorKind::State, "no open transaction");
    p = std::move(*pending_);
    pending_.reset();
    ruleErrors_.clear();
    lostRules_ = 0;
    committing_ = true;
  }
  // From here on the pending state is discarded whatever happens. Solving can take a while (a job
  // runs it on a worker thread), so other threads may read meanwhile; edits are refused, which is
  // what makes reading entities_ without a lock safe below.
  struct Done {
    Document& d;
    ~Done() {
      std::lock_guard edit(d.editMutex_);
      d.committing_ = false;
    }
  };
  uint64_t rev = 0;
  std::vector<EntityId> changed;
  {
    Done done{*this};
    resolveExpressions(p);
    dropLostAnchors(p);
    followSheets(p);
    followGroups(p);
    const bool attached = !holders_.empty() || std::any_of(p.touched.begin(), p.touched.end(), [](const auto& t) {
      const Anchors* as = t.second ? anchorsOf(*t.second) : nullptr;
      return as && !as->empty();
    });
    if (attached) {
      try {
        validate(p);  // the solver works on valid geometry only
        keepRules(p, cancelled);
        followGeometry(p);
      } catch (const RuleError& err) {
        std::lock_guard edit(editMutex_);
        ruleErrors_ = err.rules();
        throw;
      }
    }

    std::lock_guard edit(editMutex_);
    std::unique_lock lock(mutex_);
    Transaction tx;
    tx.label = p.label;
    for (auto& [id, after] : p.touched) {
      auto c = entities_.find(id);
      std::optional<Entity> before;
      if (c != entities_.end()) before = c->second;
      if (before == after) continue;  // touched but unchanged
      tx.changes.push_back({id, std::move(before), after});
    }
    if (tx.changes.empty()) return;  // nothing to record
    validate(p);
    tx.seq = tx.edit = ++seqCounter_;
    applyLocked(tx.changes, true);
    for (const auto& c : tx.changes) changed.push_back(c.id);
    if (p.continues) {  // still the last: nothing else edits while a transaction is open
      Transaction& last = undo_.back();
      merge(last, std::move(tx.changes));
      last.seq = tx.seq;
      if (last.changes.empty()) undo_.pop_back();  // all of it has been taken back
    } else {
      undo_.push_back(std::move(tx));
    }
    redo_.clear();
    lostRules_ = p.lost;
    rev = ++revision_;
    changeLog_.emplace_back(rev, changed);
    if (changeLog_.size() > kChangeLogLimit) changeLog_.pop_front();
  }
  notify(rev, changed);
}

void Document::merge(Transaction& into, std::vector<Change> later) {
  for (auto& c : later) {
    const auto had = std::find_if(into.changes.begin(), into.changes.end(), [&](const Change& x) { return x.id == c.id; });
    if (had == into.changes.end()) {
      into.changes.push_back(std::move(c));
    } else {
      had->after = std::move(c.after);
    }
  }
  std::erase_if(into.changes, [](const Change& c) { return c.before == c.after; });
}

void Document::continueEdit(uint64_t edit) {
  std::lock_guard lock(editMutex_);
  if (!pending_) throw Error(ErrorKind::State, "no open transaction");
  if (undo_.empty() || undo_.back().edit != edit) throw Error(ErrorKind::State, "something else was edited since");
  pending_->continues = edit;
}

uint64_t Document::lastEdit() const {
  std::shared_lock lock(mutex_);
  return undo_.empty() ? 0 : undo_.back().edit;
}

Document::Amended Document::amend(const std::map<EntityId, Entity>& moved, uint64_t revision) {
  uint64_t rev = 0;
  std::vector<EntityId> changed;
  {
    std::lock_guard edit(editMutex_);
    if (pending_ || committing_ || revision_ != revision) return Amended::Later;
    Pending p;
    for (const auto& [id, e] : moved) {
      if (!entities_.count(id)) return Amended::Refused;
      p.touched[id] = e;
    }
    try {
      followGeometry(p);  // dimensions
      validate(p);
    } catch (const Error&) {
      return Amended::Refused;
    }
    std::unique_lock lock(mutex_);
    std::vector<Change> changes;
    for (auto& [id, after] : p.touched) {
      const Entity& before = entities_.at(id);
      if (after && !(before == *after)) changes.push_back({id, before, std::move(after)});
    }
    if (changes.empty()) return Amended::Done;
    applyLocked(changes, true);
    for (const auto& c : changes) changed.push_back(c.id);
    if (undo_.empty()) {
      savedSeq_ = UINT64_MAX;  // a file whose curves were out of date
    } else {
      Transaction& tx = undo_.back();
      const uint64_t seq = ++seqCounter_;
      merge(tx, std::move(changes));
      tx.seq = seq;
      if (tx.changes.empty()) undo_.pop_back();
    }
    rev = ++revision_;
    changeLog_.emplace_back(rev, changed);
    if (changeLog_.size() > kChangeLogLimit) changeLog_.pop_front();
  }
  notify(rev, changed);
  return Amended::Done;
}

void Document::applyLocked(const std::vector<Change>& changes, bool forward) {
  for (const auto& c : changes) {
    const auto& state = forward ? c.after : c.before;
    if (const auto& old = forward ? c.before : c.after) index(*old, false);
    if (state) index(*state, true);
    if (state) {
      entities_[c.id] = *state;
    } else {
      entities_.erase(c.id);
    }
  }
}

// ------------------------------------------------------------------ history

bool Document::canUndo() const {
  std::shared_lock lock(mutex_);
  return !undo_.empty();
}

bool Document::canRedo() const {
  std::shared_lock lock(mutex_);
  return !redo_.empty();
}

std::string Document::undoLabel() const {
  std::shared_lock lock(mutex_);
  return undo_.empty() ? std::string() : undo_.back().label;
}

std::string Document::redoLabel() const {
  std::shared_lock lock(mutex_);
  return redo_.empty() ? std::string() : redo_.back().label;
}

void Document::undo() { undoLast(0, false); }

void Document::discardEdit(uint64_t edit) { undoLast(edit, true); }

void Document::undoLast(uint64_t edit, bool forGood) {
  uint64_t rev = 0;
  std::vector<EntityId> changed;
  {
    std::lock_guard guard(editMutex_);
    if (pending_ || committing_) throw Error(ErrorKind::State, "finish the open transaction first");
    std::unique_lock lock(mutex_);
    if (undo_.empty()) throw Error(ErrorKind::State, "nothing to undo");
    if (forGood && undo_.back().edit != edit) throw Error(ErrorKind::State, "something else was edited since");
    Transaction tx = std::move(undo_.back());
    undo_.pop_back();
    applyLocked(tx.changes, false);
    for (const auto& c : tx.changes) changed.push_back(c.id);
    if (!forGood) redo_.push_back(std::move(tx));
    rev = ++revision_;
    changeLog_.emplace_back(rev, changed);
    if (changeLog_.size() > kChangeLogLimit) changeLog_.pop_front();
  }
  notify(rev, changed);
}

void Document::redo() {
  uint64_t rev = 0;
  std::vector<EntityId> changed;
  {
    std::lock_guard edit(editMutex_);
    if (pending_ || committing_) throw Error(ErrorKind::State, "finish the open transaction first");
    std::unique_lock lock(mutex_);
    if (redo_.empty()) throw Error(ErrorKind::State, "nothing to redo");
    Transaction tx = std::move(redo_.back());
    redo_.pop_back();
    applyLocked(tx.changes, true);
    for (const auto& c : tx.changes) changed.push_back(c.id);
    undo_.push_back(std::move(tx));
    rev = ++revision_;
    changeLog_.emplace_back(rev, changed);
    if (changeLog_.size() > kChangeLogLimit) changeLog_.pop_front();
  }
  notify(rev, changed);
}

// ------------------------------------------------------------------ notifications

uint64_t Document::addListener(Listener fn) {
  std::lock_guard lock(listenerMutex_);
  const uint64_t token = nextListener_++;
  listeners_.emplace(token, std::move(fn));
  return token;
}

namespace {
// Notifications running on this thread (any document): removeListener() from inside a listener
// mustn't wait for the notification it is part of.
thread_local int tNotifyDepth = 0;
}  // namespace

void Document::removeListener(uint64_t token) {
  std::unique_lock lock(listenerMutex_);
  listeners_.erase(token);
  // After this returns the listener is never called again, so its owner may free what it uses.
  if (tNotifyDepth == 0) listenerIdle_.wait(lock, [this] { return notifying_ == 0; });
}

void Document::notify(uint64_t revision, const std::vector<EntityId>& changed) {
  std::vector<std::pair<uint64_t, Listener>> fns;
  {
    std::lock_guard lock(listenerMutex_);
    if (listeners_.empty()) return;
    for (const auto& [t, fn] : listeners_) fns.emplace_back(t, fn);
    ++notifying_;
  }
  ++tNotifyDepth;
  for (const auto& [token, fn] : fns) {
    {
      // Skip listeners removed by an earlier listener of this notification.
      std::lock_guard lock(listenerMutex_);
      if (!listeners_.count(token)) continue;
    }
    try {
      fn(revision, changed);
    } catch (...) {
      // A listener must not break the edit that triggered it.
    }
  }
  --tNotifyDepth;
  {
    std::lock_guard lock(listenerMutex_);
    --notifying_;
  }
  listenerIdle_.notify_all();
}

std::vector<EntityId> Document::changedSince(uint64_t revision, bool* complete) const {
  std::shared_lock lock(mutex_);
  std::set<EntityId> ids;
  // Complete if the log still holds every revision after `revision`.
  const bool reaches = revision >= revision_ || (!changeLog_.empty() && changeLog_.front().first <= revision + 1);
  for (const auto& [rev, changed] : changeLog_) {
    if (rev > revision) ids.insert(changed.begin(), changed.end());
  }
  if (complete) *complete = reaches;
  return {ids.begin(), ids.end()};
}

}  // namespace aiocad::doc
