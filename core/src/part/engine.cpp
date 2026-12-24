// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/engine.h"

#include <algorithm>
#include <tuple>

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include "geom/mesh.h"

namespace aiocad::part {

namespace {

BodyMesh ofSolid(const Solid& solid, EntityId body) {
  BodyMesh m;
  m.mesh = geom::meshShape(solid.shape());
  std::tie(m.faces, m.edges) = solid.referAll(body);
  return m;
}

BodyMesh ofSketch(const SketchState& s, EntityId id) {
  BodyMesh m;
  if (!s.areas.areas.empty()) {
    TopoDS_Compound all;
    BRep_Builder b;
    b.MakeCompound(all);
    for (const auto& a : s.areas.areas) b.Add(all, a.face);
    m.mesh = geom::meshShape(all);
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
    : document_(std::move(document)), guard_(std::move(guard)) {
  token_ = document_->addListener([this](uint64_t, const std::vector<EntityId>& ids) { changed(ids); });
  std::vector<EntityId> all;
  for (const auto& t : doc::allTypes()) {
    if (!t.step) continue;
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
  const bool parts = std::any_of(ids.begin(), ids.end(), [&](EntityId id) {
    const auto e = document_->get(id);
    return !e || concernsParts(*e);  // what is gone may have
  });
  if (!parts) return;
  std::lock_guard lock(mutex_);
  if (!thread_.joinable()) {
    // Nothing to do until there is a step, which is always among the changes that add it.
    const bool steps = std::any_of(ids.begin(), ids.end(), [&](EntityId id) {
      const auto e = document_->get(id);
      const auto* t = e ? doc::findType(e->type) : nullptr;
      return t && t->step;
    });
    if (!steps || stop_) return;
    thread_ = std::thread([this] { run(); });
  }
  wanted_ = true;
  if (progress_) progress_->cancel();
  wake_.notify_all();
}

void Engine::setSketch(EntityId sketch) {
  std::lock_guard lock(mutex_);
  if (sketch_ == sketch) return;
  sketch_ = sketch;
  if (!thread_.joinable()) return;  // there is nothing yet
  wanted_ = true;
  if (progress_) progress_->cancel();
  wake_.notify_all();
}

void Engine::run() {
  std::unique_lock lock(mutex_);
  for (;;) {
    wake_.wait(lock, [&] { return wanted_ || stop_; });
    if (stop_) return;
    wanted_ = false;
    building_ = true;
    const auto progress = progress_ = std::make_shared<Progress>();
    const EntityId drawing = sketch_;
    const PartPtr last = state_;
    lock.unlock();

    PartPtr built;
    try {
      // The revision first: what changes after it wakes this thread again.
      const uint64_t revision = document_->revision();
      const auto entities = document_->snapshot();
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
      for (const auto& [body, solid] : copy->bodies) {
        copy->meshes[body] = meshOf(body, solid, progress.get(), [&, body = body, solid = solid] { return ofSolid(*solid, body); });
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
      }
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
