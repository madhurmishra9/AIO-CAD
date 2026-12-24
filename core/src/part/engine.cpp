// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/engine.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <tuple>

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include "document/shapes.h"
#include "document/sheets.h"
#include "error.h"
#include "geom/mesh.h"
#include "part/describe.h"
#include "part/measure.h"

namespace aiocad::part {

namespace {

EntityId refOf(const doc::Entity& e, const char* prop) {
  const auto it = e.props.find(std::string_view(prop));
  const doc::Ref* r = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  return r ? r->id : doc::kNoEntity;
}

BodyMesh ofSolid(const Solid& solid, EntityId body) {
  BodyMesh m;
  m.mesh = geom::meshShape(solid.shape(), geom::toLookAt(solid.shape()));
  std::tie(m.faces, m.edges) = solid.referAll(body);
  return m;
}

// Is there something to work out once this is in the document?
bool wakes(const doc::Entity& e) {
  const auto* t = doc::findType(e.type);
  return e.type == "mesh" || (t && t->step);
}

BodyMesh ofSketch(const SketchState& s, EntityId id) {
  BodyMesh m;
  if (!s.areas.areas.empty()) {
    TopoDS_Compound all;
    BRep_Builder b;
    b.MakeCompound(all);
    for (const auto& a : s.areas.areas) b.Add(all, a.face);
    m.mesh = geom::meshShape(all, geom::toLookAt(all));
    for (size_t i = 0; i < s.areas.areas.size(); ++i) m.faces.push_back(referTo(s.areas, i, id));
    m.mesh.edgePositions.clear();
    m.mesh.edgeEnds.clear();
  }
  bool any = !m.mesh.positions.empty();
  const auto put = [&](geom2d::Vec2 p) {
    const gp_Pnt q = s.frame.at(p);
    for (int i = 0; i < 3; ++i) {
      const float x = float(q.Coord(i + 1));
      m.mesh.edgePositions.push_back(x);
      m.mesh.boundsMin[i] = any ? std::min(m.mesh.boundsMin[i], x) : x;
      m.mesh.boundsMax[i] = any ? std::max(m.mesh.boundsMax[i], x) : x;
    }
    any = true;
  };
  for (const SketchCurve& c : s.curves) {
    const auto pts = geom2d::tessellate(c.curve, 0.1);
    for (size_t i = 0; i + 1 < pts.size(); ++i) put(pts[i]), put(pts[i + 1]);
    m.mesh.edgeEnds.push_back(uint32_t(m.mesh.edgeSegmentCount()));
    const size_t colon = c.name.find(':');
    doc::ShapeRef r{"curve", EntityId(std::stoull(c.name.substr(0, colon))), colon == std::string::npos ? "" : c.name.substr(colon + 1), "", {}};
    m.edges.push_back(std::move(r));
  }
  return m;
}

}  // namespace

Engine::Engine(std::shared_ptr<doc::Document> document, Guard guard)
    : document_(std::move(document)),
      guard_(std::move(guard)),
      builder_([d = document_](const std::string& id) { return d->file(id); }) {
  token_ = document_->addListener([this](uint64_t, const std::vector<EntityId>& ids) { changed(ids); });
  std::vector<EntityId> all;
  for (const auto& t : doc::allTypes()) {
    if (!t.step && t.name != "mesh") continue;
    for (EntityId id : document_->list(t.name)) all.push_back(id);
  }
  if (!all.empty()) changed(all);
}

Engine::~Engine() {
  document_->removeListener(token_);
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
    if (progress_) progress_->cancel();
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void Engine::changed(const std::vector<EntityId>& ids) {
  bool sheets = false;
  {
    std::lock_guard lock(mutex_);
    sheets = !sheets_.empty();
  }
  const bool parts = std::any_of(ids.begin(), ids.end(), [&](EntityId id) {
    const auto e = document_->get(id);
    if (!e) return true;  // what is gone may have
    if (e->type == "sheet") return false;
    if (e->type == "layer") return sheets;  // views leave hidden ones out
    const EntityId on = refOf(*e, "owner");
    if (const auto o = on ? document_->get(on) : std::nullopt; o && o->type == "sheet") {
      const auto shapes = e->props.find("shapes");
      return sheets && (e->type == "view" || doc::listsMass(*e) || (shapes != e->props.end() && !std::get<doc::Shapes>(shapes->second).empty()));
    }
    return concernsParts(*e);
  });
  if (!parts) return;
  std::lock_guard lock(mutex_);
  if (!thread_.joinable()) {
    // Nothing to do until there is a step, which is always among the changes that add it.
    const bool steps = std::any_of(ids.begin(), ids.end(), [&](EntityId id) {
      const auto e = document_->get(id);
      return e && wakes(*e);
    });
    if (!steps || stop_) return;
    thread_ = std::thread([this] { run(); });
  }
  again();
}

void Engine::again() {
  if (!thread_.joinable()) return;  // there is nothing yet
  wanted_ = true;
  if (progress_) progress_->cancel();
  wake_.notify_all();
}

void Engine::setSketch(EntityId sketch) {
  std::lock_guard lock(mutex_);
  if (sketch_ == sketch) return;
  sketch_ = sketch;
  again();
}

void Engine::setAssembly(EntityId assembly) {
  std::lock_guard lock(mutex_);
  if (assembly_ == assembly) return;
  assembly_ = assembly;
  again();
}

void Engine::setPull(std::optional<PartPull> pull) {
  if (pull) {
    for (const auto* p : {&pull->from, &pull->to}) {
      for (const double x : *p) {
        if (!(std::abs(x) < 1e9)) throw Error(ErrorKind::InvalidArgument, "that isn't a point");
      }
    }
  }
  std::lock_guard lock(mutex_);
  if (pull_ == pull) return;
  pull_ = pull;
  // A step of a drag doesn't cancel the one before it, or a slow one would never show.
  if (pull && thread_.joinable()) {
    wanted_ = true;
    wake_.notify_all();
  } else {
    again();
  }
}

void Engine::setSection(std::optional<SectionPlane> plane) {
  if (plane) {
    double len = 0;
    for (const double v : plane->normal) len += v * v;
    len = std::sqrt(len);
    bool ok = len > 1e-9 && std::isfinite(len);
    for (const double v : plane->point) ok = ok && std::abs(v) < 1e9;
    if (!ok) throw Error(ErrorKind::InvalidArgument, "that isn't a plane");
    for (double& v : plane->normal) v /= len;
  }
  std::lock_guard lock(mutex_);
  if (section_ == plane) return;
  section_ = plane;
  again();
}

SectionPtr Engine::cutOpen(const PartState& state, const SectionPlane& plane, Progress* progress) {
  auto out = std::make_shared<SectionState>();
  out->plane = plane, out->assembly = state.assembly;
  std::map<EntityId, Opened> now;
  const auto once = [&](EntityId id, std::shared_ptr<const void> source, const solver::Place& at, auto make) {
    const auto had = opened_.find(id);
    Opened o;
    if (had != opened_.end() && had->second.source == source && had->second.plane == plane && had->second.at == at) {
      o = had->second;
    } else {
      checkCancel(progress);
      o.source = source, o.plane = plane, o.at = at;
      make(o);
      opened_[id] = o;  // also if the others are cancelled
    }
    if (o.solid) out->bodies[id] = o.solid;
    if (o.mesh) out->meshes[id] = o.mesh;
    if (!o.message.empty()) out->message = o.message;
    now[id] = std::move(o);
  };
  // An instance is cut as its body lies, so that its faces are named the same.
  const auto open = [&](EntityId id, const SolidPtr& solid, const solver::Place& place, const BodyMeshPtr& whole) {
    if (!solid) return;
    once(id, solid, place, [&](Opened& o) {
      try {
        gp_Ax3 at(gp_Pnt(plane.point[0], plane.point[1], plane.point[2]),
                  gp_Dir(plane.normal[0], plane.normal[1], plane.normal[2]));
        at.Transform(transformOf(place).Inverted());
        const auto left = behind(*solid, at, progress);
        if (!left) return;
        const auto cut = std::make_shared<const Solid>(*left);
        auto mesh = ofSolid(*cut, id);
        for (const ShapeRef& f : mesh.faces) mesh.cut.push_back(f.name.find(kCutFace) != std::string::npos);
        o.solid = placed(cut, place);
        o.mesh = placed(mesh, place, id);
      } catch (const Error& e) {
        if (e.kind() == ErrorKind::Cancelled) throw;
        o.solid = placed(solid, place), o.mesh = whole, o.message = e.what();
      }
    });
  };
  if (state.assembly) {
    for (const auto& [id, i] : state.assemblies.at(state.assembly)->instances) {
      if (const auto whole = state.placed.find(id); whole != state.placed.end()) open(id, i.solid, i.place, whole->second);
    }
    opened_ = std::move(now);
    return out;
  }
  for (const auto& [id, solid] : state.bodies) open(id, solid, {}, solid ? state.meshes.at(id) : nullptr);
  for (const auto& [id, f] : state.files) {
    if (!f->shown) continue;
    once(id, f, {}, [&, f = f](Opened& o) {
      auto mesh = std::make_shared<BodyMesh>();
      mesh->mesh = geom::behindPlane(f->shown->mesh, plane.point, plane.normal);
      if (mesh->mesh.indices.empty()) return;
      mesh->faces.assign(mesh->mesh.faceEnds.size(), f->shown->faces.at(0));
      for (size_t i = 0; i < mesh->faces.size(); ++i) mesh->cut.push_back(i == 1);
      o.mesh = std::move(mesh);
    });
  }
  opened_ = std::move(now);
  return out;
}

void Engine::setSheets(std::vector<EntityId> sheets) {
  std::lock_guard lock(mutex_);
  if (sheets_ == sheets) return;
  sheets_ = std::move(sheets);
  again();
}

sheet::PartViewsPtr Engine::viewsOn(const std::vector<EntityId>& sheets, Progress* progress) {
  while (!waitIdle(std::chrono::milliseconds(20))) checkCancel(progress);
  const PartPtr p = state();
  std::lock_guard work(work_);
  return drawViews(document_->snapshot(), *p, sheets, progress);
}

sheet::PartViewsPtr Engine::drawViews(const std::vector<doc::Entity>& entities, const PartState& state,
                                      const std::vector<EntityId>& sheets, Progress* progress) {
  auto out = std::make_shared<sheet::PartViews>();
  std::map<EntityId, const doc::Entity*> byId;
  for (const auto& e : entities) byId[e.id] = &e;
  const auto shows = [&](EntityId layer) {
    const auto l = byId.find(layer);
    return l == byId.end() || std::get<bool>(l->second->props.at("visible"));
  };
  const auto here = [&](const doc::Entity& e) { return std::find(sheets.begin(), sheets.end(), refOf(e, "owner")) != sheets.end(); };
  struct View {
    std::vector<ViewBody> bodies;
    doc::Axes axes;
    std::optional<double> cut;
  };
  std::map<EntityId, View> views;
  for (const auto& e : entities) {
    if (e.type != "view" || !here(e) || std::get<std::string>(e.props.at("kind")) == "model") continue;
    View& v = views[e.id];
    const doc::Refs& off = std::get<doc::Refs>(e.props.at("hidden"));
    const auto on = [&](EntityId id) { return std::find(off.begin(), off.end(), id) == off.end(); };
    const auto shown = [&](EntityId id) {
      const auto body = byId.find(id);
      if (body == byId.end()) return false;
      const EntityId layer = refOf(*body->second, "layer");
      return on(layer) && shows(layer);
    };
    if (const EntityId assembly = refOf(e, "assembly")) {
      if (const auto a = state.assemblies.find(assembly); a != state.assemblies.end()) {
        for (const auto& [id, i] : a->second->instances) {
          if (!i.solid || !on(id) || !shown(i.body)) continue;
          Placed& p = placedSolids_[id];
          if (p.source != i.solid || !(p.at == i.place)) p = {i.solid, i.place, nullptr, placed(i.solid, i.place)};
          v.bodies.push_back({id, p.solid});
        }
      }
    } else {
      for (const auto& [id, solid] : state.bodies) {
        if (solid && on(id) && shown(id)) v.bodies.push_back({id, solid});
      }
    }
    v.axes = doc::axesOf(e);
    if (doc::isSection(e)) v.cut = std::get<double>(e.props.at("cut_at"));
    try {
      out->views[e.id] = views_.draw(v.bodies, v.axes, v.cut, progress);
    } catch (const Error& err) {
      if (err.kind() == ErrorKind::Cancelled) throw;
      auto nothing = std::make_shared<sheet::PartView>();
      nothing->message = err.what();
      out->views[e.id] = nothing;
    }
  }
  const bool weighs = std::any_of(entities.begin(), entities.end(), [&](const doc::Entity& e) { return doc::listsMass(e) && here(e); });
  if (weighs) {
    std::map<EntityId, std::pair<SolidPtr, double>> now;
    for (const auto& [id, solid] : state.bodies) {
      if (!solid) continue;
      checkCancel(progress);
      const auto had = volumes_.find(id);
      now[id] = {solid, had != volumes_.end() && had->second.first == solid ? had->second.second : volumeOf(*solid)};
      out->volumes[id] = now[id].second;
    }
    volumes_ = std::move(now);
  }
  for (const auto& e : entities) {
    const auto shapes = e.props.find("shapes");
    if (e.type == "view" || shapes == e.props.end() || !here(e)) continue;
    const auto v = views.find(refOf(e, "view"));
    if (v == views.end()) continue;
    auto& to = out->targets[e.id];
    for (const auto& ref : std::get<doc::Shapes>(shapes->second)) {
      checkCancel(progress);
      to.push_back(views_.find(v->second.bodies, v->second.axes, v->second.cut, ref));
    }
    if (to.empty()) out->targets.erase(e.id);
    if (const doc::Entity* hole = doc::holeOf(e, [&](EntityId id) {
          const auto i = byId.find(id);
          return i == byId.end() ? nullptr : i->second;
        })) {
      const ShapeRef& ref = std::get<doc::Shapes>(shapes->second).at(0);
      const auto body = std::find_if(v->second.bodies.begin(), v->second.bodies.end(), [&](const ViewBody& b) { return b.id == ref.of; });
      const int n = body == v->second.bodies.end() ? 0 : holesLike(*body->solid, ref, hole->id, std::get<double>(hole->props.at("diameter")));
      if (n) out->holes[e.id] = n;
    }
  }
  return out;
}

void Engine::run() {
  std::unique_lock lock(mutex_);
  for (;;) {
    wake_.wait(lock, [&] { return wanted_ || stop_; });
    if (stop_) return;
    wanted_ = false;
    building_ = true;
    const auto progress = progress_ = std::make_shared<Progress>();
    const EntityId drawing = sketch_, assembly = assembly_;
    const std::optional<PartPull> pull = pull_;
    const std::vector<EntityId> sheets = sheets_;
    const std::optional<SectionPlane> section = section_;
    const PartPtr last = state_;
    lock.unlock();

    PartPtr built;
    std::vector<doc::Entity> entities;
    try {
      // The revision first: what changes after it wakes this thread again.
      const uint64_t revision = document_->revision();
      entities = document_->snapshot();
      if (guard_) {
        const bool adds = std::any_of(entities.begin(), entities.end(), [&](const doc::Entity& e) {
          const auto* t = doc::findType(e.type);
          return t && t->step && !last->step(e.id);
        });
        guard_(adds ? Moment::BeforeAdding : Moment::Before);
      }
      std::lock_guard work(work_);
      const PartPtr p = builder_.build(entities, progress.get());
      auto copy = std::make_shared<PartState>(*p);
      copy->revision = revision;
      if (!sheets.empty()) copy->views = last->views;
      if (section) copy->section = last->section;
      for (const auto& [body, solid] : copy->bodies) {
        copy->meshes[body] = meshOf(body, solid, progress.get(), [&, body = body, solid = solid] { return ofSolid(*solid, body); });
      }
      copy->files = filesOf(entities, progress.get());
      for (const auto& [id, f] : copy->files) {
        if (f->shown) copy->meshes[id] = f->shown;
      }
      for (const StepState& st : copy->steps) {
        if (!st.sketch) continue;
        copy->sketches[st.id] = meshOf(st.id, st.sketch, progress.get(), [&] { return ofSketch(*st.sketch, st.id); });
      }
      if (const StepState* st = p->step(drawing)) {
        copy->sketch = drawing;
        for (const auto& [body, solid] : st->bodies) {
          copy->behind[body] = meshOf(body, solid, progress.get(), [&, body = body, solid = solid] { return ofSolid(*solid, body); });
        }
        for (const auto& [id, f] : copy->files) {
          if (f->shown) copy->behind[id] = f->shown;
        }
      }
      copy->assemblies = assembler_.solve(entities, copy->bodies, pull, progress.get());
      if (!pull) {
        for (const auto& e : entities) {
          if (e.type != "instance") continue;
          const solver::Place& at = copy->assemblies.at(refOf(e, "owner"))->instances.at(e.id).place;
          if (at == placeIn(e)) continue;
          doc::Entity moved = e;
          moved.props["place"] = toNumbers(at);
          copy->followed[e.id] = std::move(moved);
        }
      }
      if (const auto a = copy->assemblies.find(assembly); a != copy->assemblies.end()) {
        copy->assembly = assembly;
        for (const auto& [id, i] : a->second->instances) {
          const auto mesh = copy->meshes.find(i.body);
          if (mesh == copy->meshes.end() || !mesh->second) continue;
          Placed& p = placed_[id];
          if (p.source != mesh->second || !(p.at == i.place)) p = {mesh->second, i.place, placed(*mesh->second, i.place, id), nullptr};
          copy->placed[id] = p.mesh;
        }
      }
      std::erase_if(placed_, [&](const auto& p) { return !copy->placed.contains(p.first); });
      std::erase_if(placedSolids_, [&](const auto& p) {
        return std::none_of(copy->assemblies.begin(), copy->assemblies.end(), [&](const auto& a) { return a.second->instances.contains(p.first); });
      });
      while (meshed_.size() > 2 * (copy->bodies.size() + copy->sketches.size() + copy->behind.size()) + 8) meshed_.pop_back();
      built = std::move(copy);
    } catch (const Error&) {  // cancelled
    } catch (const std::exception&) {  // out of memory: the old solids stay
    }
    if (guard_) guard_(Moment::After);
    if (built) {
      lock.lock();
      state_ = built;
      lock.unlock();
      std::lock_guard listeners(listenerMutex_);
      for (const auto& [_, f] : listeners_) f(built);
    }
    // What followed goes into the document, which wakes this thread again: the solids stay, as they
    // were made with it.
    const bool later = built && !built->followed.empty() &&
                       document_->amend(built->followed, built->revision) == doc::Document::Amended::Later;
    if (built && section && !progress->cancelled()) {
      SectionPtr cut;
      if (guard_) guard_(Moment::Before);
      try {
        std::lock_guard work(work_);
        cut = cutOpen(*built, *section, progress.get());
      } catch (const Error&) {  // cancelled
      } catch (const std::exception&) {  // out of memory: the last one stays
      }
      if (guard_) guard_(Moment::After);
      if (cut) {
        auto copy = std::make_shared<PartState>(*built);
        copy->section = std::move(cut);
        built = std::move(copy);
        lock.lock();
        state_ = built;
        lock.unlock();
        std::lock_guard listeners(listenerMutex_);
        for (const auto& [_, f] : listeners_) f(built);
      }
    } else if (!section) {
      opened_.clear();
    }
    // The solids are there; now what the sheets show of them.
    if (built && !sheets.empty() && !progress->cancelled()) {
      sheet::PartViewsPtr views;
      if (guard_) guard_(Moment::Before);
      try {
        std::lock_guard work(work_);
        views = drawViews(entities, *built, sheets, progress.get());
      } catch (const Error&) {  // cancelled
      } catch (const std::exception&) {  // out of memory: the old views stay
      }
      if (guard_) guard_(Moment::After);
      const auto same = [&] {
        return built->views && built->views->views == views->views && built->views->targets == views->targets &&
               built->views->volumes == views->volumes && built->views->holes == views->holes;
      };
      if (views && !same()) {
        auto copy = std::make_shared<PartState>(*built);
        copy->views = std::move(views);
        built = std::move(copy);
        lock.lock();
        state_ = built;
        lock.unlock();
        std::lock_guard listeners(listenerMutex_);
        for (const auto& [_, f] : listeners_) f(built);
      }
    }

    lock.lock();
    building_ = false;
    progress_ = nullptr;
    wake_.notify_all();
    if (later && !wanted_) {  // it is being edited: again in a moment
      wanted_ = true;
      wake_.wait_for(lock, std::chrono::milliseconds(50), [&] { return stop_; });
    }
  }
}

std::map<EntityId, FileMeshPtr> Engine::filesOf(const std::vector<doc::Entity>& entities, Progress* progress) {
  std::map<EntityId, FileMeshPtr> out;
  std::set<std::string> used;
  for (const auto& e : entities) {
    if (e.type != "mesh") continue;
    const std::string& media = std::get<std::string>(e.props.at("media"));
    const std::string& format = std::get<std::string>(e.props.at("format"));
    const std::string key = format + media;
    used.insert(key);
    auto props = placeOf(e);
    props.emplace("key", key);
    auto& kept = placedFiles_[e.id];
    if (kept.second && kept.first == props) {
      out[e.id] = kept.second;
      continue;
    }
    checkCancel(progress);
    auto raw = raw_.find(key);
    if (raw == raw_.end()) {
      RawFile r;
      try {
        const media::FilePtr file = document_->file(media);
        if (!file) throw Error(ErrorKind::NotFound, "the file it was imported from is missing");
        r.triangles = std::make_shared<const geom::Triangles>(format == "obj" ? geom::readObj(file->bytes, progress)
                                                                             : geom::readStl(file->bytes, progress));
      } catch (const Error& err) {
        if (err.kind() == ErrorKind::Cancelled) throw;
        r.message = err.what();
      }
      raw = raw_.emplace(key, std::move(r)).first;
    }
    auto f = std::make_shared<FileMesh>();
    f->message = raw->second.message;
    if (raw->second.triangles) {
      const gp_Trsf by = placementOf(e).transform();
      geom::Matrix34 m{};
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) m[size_t(4 * r + c)] = by.Value(r + 1, c + 1);
      }
      geom::ShownMesh shown = geom::toShow(*raw->second.triangles, m, progress);
      f->area = shown.area, f->volume = shown.volume, f->centre = shown.centre, f->closed = shown.closed;
      auto body = std::make_shared<BodyMesh>();
      body->mesh = std::move(shown.mesh);
      body->faces = {{"body", e.id, "", "", {}}};
      f->shown = std::move(body);
    }
    kept = {std::move(props), f};
    out[e.id] = f;
  }
  std::erase_if(raw_, [&](const auto& r) { return !used.contains(r.first); });
  std::erase_if(placedFiles_, [&](const auto& p) { return !out.contains(p.first); });
  return out;
}

template <class F>
BodyMeshPtr Engine::meshOf(EntityId id, std::shared_ptr<const void> source, Progress* progress, F make) {
  const auto it = std::find_if(meshed_.begin(), meshed_.end(), [&](const Meshed& m) { return m.source == source && m.id == id; });
  if (it != meshed_.end()) {
    std::rotate(meshed_.begin(), it, it + 1);
    return meshed_.front().mesh;
  }
  checkCancel(progress);
  auto m = std::make_shared<BodyMesh>(make());
  meshed_.push_front({std::move(source), id, m});
  return m;
}

PartPtr Engine::state() const {
  std::lock_guard lock(mutex_);
  return state_;
}

bool Engine::busy() const {
  std::lock_guard lock(mutex_);
  return wanted_ || building_;
}

double Engine::progress() const {
  std::lock_guard lock(mutex_);
  return progress_ ? progress_->get() : wanted_ ? 0 : 1;
}

bool Engine::waitIdle(std::chrono::milliseconds timeout) const {
  std::unique_lock lock(mutex_);
  return wake_.wait_for(lock, timeout, [&] { return !wanted_ && !building_; });
}

uint64_t Engine::addListener(Listener fn) {
  std::lock_guard lock(listenerMutex_);
  listeners_[nextListener_] = std::move(fn);
  return nextListener_++;
}

void Engine::removeListener(uint64_t token) {
  std::lock_guard lock(listenerMutex_);
  listeners_.erase(token);
}

void Engine::exclusively(const std::function<void()>& f) const {
  std::lock_guard lock(work_);
  f();
}

}  // namespace aiocad::part
