// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/assembly.h"

#include <algorithm>
#include <set>

#include <Standard_Failure.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Vec.hxx>

#include "part/build.h"
#include "part/describe.h"

namespace aiocad::part {

namespace {

template <class T>
const T& get(const doc::Entity& e, const char* p) {
  return std::get<T>(e.props.at(p));
}

const char* const kNoSolid = "one of its parts has no solid";

// Where a mate holds a part, as the part has it.
solver::MateSide sideOf(const ShapeRef& ref, const SolidPtr& solid, bool axis) {
  if (!solid) throw Error(ErrorKind::NotFound, kNoSolid);
  const auto found = solid->find(ref);
  if (found.shapes.empty()) throw Error(ErrorKind::NotFound, "the " + ref.kind + " it held is gone");
  if (found.unsure) throw Error(ErrorKind::NotFound, "it isn't clear any more which " + ref.kind + " it held");
  const ShapeInfo i = describe(found.shapes[0]);
  if (!axis && i.type != "plane") throw Error(ErrorKind::Geometry, "it needs two flat faces");
  if (axis && (i.type == "plane" || i.type == "sphere" || i.type == "other")) {
    throw Error(ErrorKind::Geometry, "it needs two round faces, circles or straight edges");
  }
  return {0, {i.point.X(), i.point.Y(), i.point.Z()}, {i.direction.X(), i.direction.Y(), i.direction.Z()}};
}

}  // namespace

gp_Trsf transformOf(const solver::Place& p) {
  gp_Trsf t;
  t.SetRotation(gp_Quaternion(p.turn[0], p.turn[1], p.turn[2], p.turn[3]));
  t.SetTranslationPart(gp_Vec(p.at[0], p.at[1], p.at[2]));
  return t;
}

solver::Place placeIn(const doc::Entity& instance) {
  const doc::Numbers& n = get<doc::Numbers>(instance, "place");
  return {{n[0], n[1], n[2]}, {n[3], n[4], n[5], n[6]}};
}

doc::Numbers toNumbers(const solver::Place& p) {
  return {p.at[0], p.at[1], p.at[2], p.turn[0], p.turn[1], p.turn[2], p.turn[3]};
}

SolidPtr placed(const SolidPtr& solid, const solver::Place& at) {
  if (!solid || at == solver::Place{}) return solid;
  return std::make_shared<const Solid>(solid, transformOf(at));
}

BodyMeshPtr placed(const BodyMesh& mesh, const solver::Place& at, EntityId instance) {
  auto out = std::make_shared<BodyMesh>(mesh);
  for (auto* refs : {&out->faces, &out->edges}) {
    for (ShapeRef& r : *refs) r.of = instance;
  }
  const gp_Trsf t = transformOf(at);
  float m[3][4];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) m[r][c] = float(t.Value(r + 1, c + 1));
  }
  geom::Mesh& g = out->mesh;
  bool any = false;
  const auto put = [&](std::vector<float>& v, bool point) {
    for (size_t i = 0; i + 2 < v.size(); i += 3) {
      const float x = v[i], y = v[i + 1], z = v[i + 2];
      for (int r = 0; r < 3; ++r) {
        const float to = m[r][0] * x + m[r][1] * y + m[r][2] * z + (point ? m[r][3] : 0);
        v[i + size_t(r)] = to;
        if (!point) continue;
        g.boundsMin[r] = any ? std::min(g.boundsMin[r], to) : to;
        g.boundsMax[r] = any ? std::max(g.boundsMax[r], to) : to;
      }
      any = any || point;
    }
  };
  put(g.positions, true);
  put(g.edgePositions, true);
  put(g.normals, false);
  return out;
}

namespace {

void include(std::optional<Box>& box, const PartState& state, EntityId body, const solver::Place& place) {
  const auto mesh = state.meshes.find(body);
  if (mesh == state.meshes.end() || !mesh->second) return;
  const gp_Trsf t = transformOf(place);
  const std::vector<float>& p = mesh->second->mesh.positions;
  for (size_t k = 0; k + 2 < p.size(); k += 3) {
    const gp_Pnt at = gp_Pnt(p[k], p[k + 1], p[k + 2]).Transformed(t);
    if (!box) box = Box{{at.X(), at.Y(), at.Z()}, {at.X(), at.Y(), at.Z()}};
    for (int c = 0; c < 3; ++c) {
      box->min[size_t(c)] = std::min(box->min[size_t(c)], at.Coord(c + 1));
      box->max[size_t(c)] = std::max(box->max[size_t(c)], at.Coord(c + 1));
    }
  }
}

}  // namespace

std::optional<Box> boxOf(const PartState& state, EntityId assembly, const std::function<bool(EntityId)>& shows) {
  std::optional<Box> out;
  const auto a = state.assemblies.find(assembly);
  if (a == state.assemblies.end()) return out;
  for (const auto& [id, i] : a->second->instances) {
    if (shows(id)) include(out, state, i.body, i.place);
  }
  return out;
}

EntityId addPart(doc::Document& d, const PartState& state, EntityId assembly, EntityId body) {
  const auto to = d.getPending(assembly), of = d.getPending(body);
  if (!to || to->type != "assembly") throw Error(ErrorKind::NotFound, "that isn't an assembly");
  if (!of || of->type != "body") throw Error(ErrorKind::NotFound, "that isn't a body");
  std::optional<Box> there, own;
  std::set<std::string> names;
  for (const EntityId id : d.listPending("instance")) {
    const auto e = d.getPending(id);
    if (!e || get<doc::Ref>(*e, "owner").id != assembly) continue;
    names.insert(e->name);
    include(there, state, get<doc::Ref>(*e, "body").id, placeIn(*e));
  }
  include(own, state, body, {});
  std::string name = of->name;
  for (int n = 2; names.contains(name); ++n) name = of->name + " " + std::to_string(n);
  const EntityId id = d.create("instance", name);
  d.set(id, "owner", doc::Ref{assembly});
  d.set(id, "body", doc::Ref{body});
  if (names.empty()) d.set(id, "fixed", true);
  if (there && own) {
    const double gap = 0.1 * std::max(there->max[0] - there->min[0], own->max[0] - own->min[0]);
    d.set(id, "place", doc::Numbers{there->max[0] + gap - own->min[0], 0, 0, 0, 0, 0, 1});
  }
  return id;
}

std::map<EntityId, AssemblyPtr> Assembler::solve(const std::vector<doc::Entity>& entities, const std::map<EntityId, SolidPtr>& bodies,
                                                 const std::optional<PartPull>& pull, Progress* progress) {
  std::map<EntityId, std::vector<const doc::Entity*>> all;
  for (const auto& e : entities) {
    if (e.type == "assembly") all[e.id];
    if (e.type == "instance" || e.type == "mate") all[get<doc::Ref>(e, "owner").id].push_back(&e);
  }
  std::erase_if(kept_, [&](const auto& k) { return !all.contains(k.first); });
  std::map<EntityId, AssemblyPtr> out;
  for (const auto& [id, in] : all) {
    std::vector<SolidPtr> solids;
    std::vector<doc::Entity> mine;
    for (const doc::Entity* e : in) {
      mine.push_back(*e);
      if (e->type != "instance") continue;
      const auto s = bodies.find(get<doc::Ref>(*e, "body").id);
      solids.push_back(s == bodies.end() ? nullptr : s->second);
    }
    Kept& kept = kept_[id];
    if (!kept.state || kept.entities != mine || kept.solids != solids) {
      const AssemblyPtr before = kept.pulled ? kept.pulled : kept.state;
      auto state = std::make_shared<AssemblyState>();
      std::vector<solver::MatePart> parts;
      std::vector<EntityId> ids;
      std::map<EntityId, size_t> at;
      double size = 1;
      for (const auto& e : mine) {
        if (e.type != "instance") continue;
        const size_t k = parts.size();
        at[e.id] = k, ids.push_back(e.id);
        InstanceState& i = state->instances[e.id];
        i.body = get<doc::Ref>(e, "body").id, i.solid = solids[k], i.place = placeIn(e), i.fixed = get<bool>(e, "fixed");
        if (i.solid) size = std::max(size, i.solid->size());
        // Put where it is by an edit: rather the others follow it.
        const auto was = before ? before->instances.find(e.id) : decltype(before->instances.end()){};
        parts.push_back({i.place, i.fixed, before && (was == before->instances.end() || !(was->second.place == i.place))});
      }
      std::vector<solver::Mate> mates;
      std::vector<EntityId> mateIds;
      for (const auto& e : mine) {
        if (e.type != "mate") continue;
        std::string& message = state->mates[e.id];
        if (get<bool>(e, "suppressed")) continue;
        const std::string& kind = get<std::string>(e, "kind");
        const doc::Shapes& on = get<doc::Shapes>(e, "shapes");
        solver::Mate m;
        m.kind = kind == "axis" ? solver::Mate::Kind::Axis : kind == "level" ? solver::Mate::Kind::Level : solver::Mate::Kind::Against;
        m.offset = get<double>(e, "offset"), m.flip = get<bool>(e, "flip");
        try {
          const size_t a = at.at(on.at(0).of), b = at.at(on.at(1).of);
          m.a = sideOf(on[0], solids[a], kind == "axis"), m.b = sideOf(on[1], solids[b], kind == "axis");
          m.a.part = a, m.b.part = b;
        } catch (const Error& err) {
          message = err.what();
          continue;
        } catch (const Standard_Failure&) {
          message = "the geometry can't be worked out";
          continue;
        }
        mates.push_back(m), mateIds.push_back(e.id);
      }
      const solver::Assembled r = solver::assemble(parts, mates, size, progress);
      kept.hold.clear();
      for (size_t k = 0; k < mates.size(); ++k) {
        if (r.holds[k]) kept.hold.push_back(k);
        else state->mates[mateIds[k]] = "it can't hold together with the others";
      }
      for (size_t k = 0; k < parts.size(); ++k) {
        InstanceState& i = state->instances[ids[k]];
        i.place = parts[k].place = r.places[k], i.freedom = r.freedom[k];
        parts[k].held = false;
      }
      kept.entities = std::move(mine), kept.solids = std::move(solids), kept.state = std::move(state);
      kept.mates = std::move(mates), kept.parts = std::move(parts), kept.size = size;
      kept.pull.reset(), kept.pulled.reset();
    }
    const auto grabbed = pull ? kept.state->instances.find(pull->instance) : kept.state->instances.end();
    if (grabbed == kept.state->instances.end()) {
      kept.pull.reset(), kept.pulled.reset();
      out[id] = kept.state;
      continue;
    }
    if (!kept.pulled || kept.pull != pull) {
      // On from where the last step of the drag left them.
      const AssemblyPtr from = kept.pulled && kept.pull && kept.pull->instance == pull->instance ? kept.pulled : kept.state;
      std::vector<solver::MatePart> parts = kept.parts;
      size_t k = 0, part = 0;
      for (const auto& [i, s] : from->instances) {
        if (i == pull->instance) part = k;
        parts[k++].place = s.place;
      }
      std::vector<solver::Mate> mates;
      for (const size_t m : kept.hold) mates.push_back(kept.mates[m]);
      gp_Pnt own(pull->from[0], pull->from[1], pull->from[2]);
      own.Transform(transformOf(grabbed->second.place).Inverted());
      const auto places = solver::pull(parts, mates, part, {own.X(), own.Y(), own.Z()}, pull->to, kept.size, progress);
      auto state = std::make_shared<AssemblyState>(*kept.state);
      k = 0;
      for (auto& [_, s] : state->instances) s.place = places[k++];
      kept.pull = pull, kept.pulled = std::move(state);
    }
    out[id] = kept.pulled;
  }
  return out;
}

}  // namespace aiocad::part
