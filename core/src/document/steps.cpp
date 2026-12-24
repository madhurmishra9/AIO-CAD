// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/steps.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>

#include "document/shapes.h"
#include "error.h"

namespace aiocad::doc::steps {

namespace {

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

template <class F>
void inTransaction(Document& d, const std::string& label, F&& f) {
  if (d.inTransaction()) return f();
  d.begin(label);
  try {
    f();
    d.commit();
  } catch (...) {
    d.abort();
    throw;
  }
}

EntityId refOf(const Entity& e, std::string_view prop) {
  const auto it = e.props.find(prop);
  const Ref* r = it == e.props.end() ? nullptr : std::get_if<Ref>(&it->second);
  return r ? r->id : kNoEntity;
}

const Refs& refsOf(const Entity& e, std::string_view prop) {
  static const Refs none;
  const auto it = e.props.find(prop);
  const Refs* r = it == e.props.end() ? nullptr : std::get_if<Refs>(&it->second);
  return r ? *r : none;
}

// The sketches a step is made from.
std::set<EntityId> sketchesOf(const Entity& e) {
  std::set<EntityId> out{refOf(e, "sketch"), refOf(e, "path")};
  for (EntityId s : refsOf(e, "sections")) out.insert(s);
  out.erase(kNoEntity);
  return out;
}

// Does a step start its body?
bool starts(const Entity& e) {
  const auto r = e.props.find("result");
  return e.type == "imported" || (r != e.props.end() && std::get<std::string>(r->second) == "new");
}

// The steps and bodies, as the open transaction has them.
struct Part {
  std::map<EntityId, Entity> steps;
  std::vector<EntityId> order;
  std::map<EntityId, EntityId> first;  // body -> the step that starts it
  std::map<EntityId, Shapes> projected;  // sketch -> the edges projected onto it
  EntityId bar = kNoEntity;

  explicit Part(const Document& d) {
    for (const TypeSpec& t : allTypes()) {
      if (!t.step) continue;
      for (EntityId id : d.listPending(t.name)) steps.emplace(id, *d.getPending(id));
    }
    for (const auto& [id, _] : steps) order.push_back(id);
    std::stable_sort(order.begin(), order.end(), [&](EntityId a, EntityId b) { return at(a) != at(b) ? at(a) < at(b) : a < b; });
    for (EntityId id : order) {
      const Entity& e = steps.at(id);
      if (starts(e)) first.emplace(refOf(e, "body"), id);
    }
    for (EntityId id : d.listPending("projection")) {
      const Entity p = *d.getPending(id);
      const auto curve = d.getPending(std::get<Anchors>(p.props.at("anchors")).at(0).id);
      if (!curve) continue;
      Shapes& from = projected[refOf(*curve, "owner")];
      for (const ShapeRef& r : std::get<Shapes>(p.props.at("source"))) from.push_back(r);
    }
    if (const auto doc = d.getPending(kDocumentEntity)) bar = refOf(*doc, "rollback");
  }
  double at(EntityId id) const { return std::get<double>(steps.at(id).props.at("order")); }
  size_t index(EntityId id) const { return size_t(std::find(order.begin(), order.end(), id) - order.begin()); }

  // The faces and edges a step refers to.
  Shapes shapes(const Entity& e) const {
    Shapes out;
    const auto add = [&](const Shapes& s) {
      std::copy_if(s.begin(), s.end(), std::back_inserter(out), [](const ShapeRef& r) { return r.kind != "area"; });
    };
    for (const auto& [_, v] : e.props) {
      if (const Shapes* s = std::get_if<Shapes>(&v)) add(*s);
    }
    if (const auto p = projected.find(e.id); p != projected.end()) add(p->second);
    return out;
  }
  // The bodies a step works on or refers to.
  std::set<EntityId> bodies(const Entity& e) const {
    std::set<EntityId> out{refOf(e, "body"), refOf(e, "tool")};
    for (const ShapeRef& r : shapes(e)) out.insert(r.of);
    out.erase(kNoEntity);
    return out;
  }
  std::set<EntityId> uses(EntityId id) const {
    const Entity& e = steps.at(id);
    std::set<EntityId> out = sketchesOf(e);
    for (EntityId x : refsOf(e, "steps")) out.insert(x);
    for (EntityId b : bodies(e)) {
      if (const auto it = first.find(b); it != first.end()) out.insert(it->second);
    }
    for (const ShapeRef& r : shapes(e)) {
      for (EntityId x : stepsNamedIn(r.name)) out.insert(x);
    }
    out.erase(id);
    std::erase_if(out, [&](EntityId x) { return !steps.contains(x); });
    return out;
  }
};

std::string nameOf(const Part& p, EntityId id) { return p.steps.at(id).name; }

}  // namespace

bool isStep(std::string_view type) {
  const TypeSpec* t = findType(type);
  return t && t->step;
}

std::vector<EntityId> inOrder(const Document& d) { return Part(d).order; }

std::vector<EntityId> uses(const Document& d, EntityId step) {
  const Part p(d);
  if (!p.steps.contains(step)) bad("#" + std::to_string(step) + " isn't a step");
  const auto u = p.uses(step);
  return {u.begin(), u.end()};
}

void move(Document& d, EntityId step, EntityId before, const std::string& label) {
  const Part p(d);
  if (!p.steps.contains(step)) bad("#" + std::to_string(step) + " isn't a step");
  if (before != kNoEntity && !p.steps.contains(before)) bad("#" + std::to_string(before) + " isn't a step");
  if (step == before) return;
  std::vector<EntityId> order = p.order;
  std::erase(order, step);
  const auto to = before == kNoEntity ? order.end() : std::find(order.begin(), order.end(), before);
  for (EntityId x : p.uses(step)) {
    if (std::find(to, order.end(), x) != order.end()) bad(nameOf(p, step) + " uses " + nameOf(p, x) + ", which would come after it");
  }
  for (auto it = order.begin(); it != to; ++it) {
    if (p.uses(*it).contains(step)) bad(nameOf(p, *it) + " uses " + nameOf(p, step) + ", which would come after it");
  }
  order.insert(to, step);
  if (order == p.order) return;
  // A number between its neighbours, or new ones for all if there is no room between them.
  const size_t i = size_t(std::find(order.begin(), order.end(), step) - order.begin());
  const bool head = i == 0, tail = i + 1 == order.size();
  const double lo = head ? p.at(order[1]) - 2 : p.at(order[i - 1]), hi = tail ? lo + 2 : p.at(order[i + 1]);
  const double mid = lo + (hi - lo) / 2;
  inTransaction(d, label, [&] {
    if (mid > lo && mid < hi) {
      d.set(step, "order", mid);
    } else {
      for (size_t k = 0; k < order.size(); ++k) d.set(order[k], "order", double(k + 1));
    }
  });
}

void rollTo(Document& d, EntityId first, const std::string& label) {
  if (Part(d).bar == first) return;
  inTransaction(d, label, [&] { d.set(kDocumentEntity, "rollback", Ref{first}); });
}

std::vector<EntityId> goWith(const Document& d, const std::vector<EntityId>& ids) {
  const Part p(d);
  std::set<EntityId> gone;
  for (EntityId id : ids) {
    if (!p.steps.contains(id)) bad("#" + std::to_string(id) + " isn't a step");
    gone.insert(id);
  }
  for (bool more = true; more;) {
    more = false;
    for (const auto& [id, e] : p.steps) {
      if (gone.contains(id)) continue;
      const auto from = sketchesOf(e);
      const Refs& repeats = refsOf(e, "steps");
      const auto isGone = [&](EntityId x) { return gone.contains(x); };
      bool goes = std::any_of(from.begin(), from.end(), isGone) ||
                  (!repeats.empty() && std::all_of(repeats.begin(), repeats.end(), isGone));
      for (EntityId b : p.bodies(e)) {
        const auto it = p.first.find(b);
        goes = goes || (it != p.first.end() && gone.contains(it->second));
      }
      if (goes) gone.insert(id), more = true;
    }
  }
  std::vector<EntityId> out;
  for (EntityId id : p.order) {
    if (gone.contains(id)) out.push_back(id);
  }
  return out;
}

void remove(Document& d, const std::vector<EntityId>& ids, const std::string& label) {
  const Part p(d);
  const auto gone = goWith(d, ids);
  const std::set<EntityId> all(gone.begin(), gone.end());
  inTransaction(d, label, [&] {
    if (all.contains(p.bar)) {
      EntityId next = kNoEntity;
      for (size_t i = p.index(p.bar); i < p.order.size() && next == kNoEntity; ++i) {
        if (!all.contains(p.order[i])) next = p.order[i];
      }
      d.set(kDocumentEntity, "rollback", Ref{next});
    }
    for (const TypeSpec& t : allTypes()) {
      if (!t.prop("owner")) continue;
      for (EntityId id : d.listPending(t.name)) {
        if (all.contains(refOf(*d.getPending(id), "owner"))) d.remove(id);
      }
    }
    for (EntityId id : gone) d.remove(id);
    for (const auto& [id, e] : p.steps) {  // a pattern goes on with the steps that are left
      Refs left = refsOf(e, "steps");
      if (!all.contains(id) && std::erase_if(left, [&](EntityId x) { return all.contains(x); })) d.set(id, "steps", left);
    }
    for (const auto& [body, first] : p.first) {
      if (all.contains(first) && d.getPending(body)) d.remove(body);
    }
  });
}

void removeBody(Document& d, EntityId body, const std::string& label) {
  const auto b = d.getPending(body);
  if (!b || b->type != "body") bad("#" + std::to_string(body) + " isn't a body");
  const Part p(d);
  std::vector<EntityId> on;
  for (const auto& [id, e] : p.steps) {
    if (p.bodies(e).contains(body)) on.push_back(id);
  }
  std::vector<EntityId> gone = goWith(d, on);
  const std::set<EntityId> all(gone.begin(), gone.end());
  std::set<EntityId> sketches, kept;
  for (const auto& [id, e] : p.steps) (all.contains(id) ? sketches : kept).merge(sketchesOf(e));
  for (EntityId s : sketches) {
    if (p.steps.contains(s) && !kept.contains(s) && !all.contains(s)) gone.push_back(s);
  }
  inTransaction(d, label, [&] {
    remove(d, gone, label);
    if (d.getPending(body)) d.remove(body);
  });
}

}  // namespace aiocad::doc::steps
