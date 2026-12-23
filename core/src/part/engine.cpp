// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/engine.h"

#include <algorithm>
#include <tuple>

#include "geom/mesh.h"

namespace aiocad::part {

Engine::Engine(std::shared_ptr<doc::Document> document) : document_(std::move(document)) {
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

void Engine::run() {
  std::unique_lock lock(mutex_);
  for (;;) {
    wake_.wait(lock, [&] { return wanted_ || stop_; });
    if (stop_) return;
    wanted_ = false;
    building_ = true;
    const auto progress = progress_ = std::make_shared<Progress>();
    lock.unlock();

    PartPtr built;
    try {
      // The revision first: what changes after it wakes this thread again.
      const uint64_t revision = document_->revision();
      const auto entities = document_->snapshot();
      std::lock_guard work(work_);
      const PartPtr p = builder_.build(entities, progress.get());
      auto copy = std::make_shared<PartState>(*p);
      copy->revision = revision;
      for (const auto& [body, solid] : copy->bodies) copy->meshes[body] = meshOf(body, solid, progress.get());
      while (meshed_.size() > 2 * copy->bodies.size() + 8) meshed_.pop_back();
      built = std::move(copy);
    } catch (const Error&) {  // cancelled
    } catch (const std::exception&) {  // out of memory: the old solids stay
    }
    if (built) {
      lock.lock();
      state_ = built;
      lock.unlock();
      std::lock_guard listeners(listenerMutex_);
      for (const auto& [_, f] : listeners_) f(built);
    }

    lock.lock();
    building_ = false;
    progress_ = nullptr;
    wake_.notify_all();
  }
}

BodyMeshPtr Engine::meshOf(EntityId body, const SolidPtr& solid, Progress* progress) {
  const auto it = std::find_if(meshed_.begin(), meshed_.end(), [&](const Meshed& m) { return m.solid == solid && m.body == body; });
  if (it != meshed_.end()) {
    std::rotate(meshed_.begin(), it, it + 1);
    return meshed_.front().mesh;
  }
  checkCancel(progress);
  auto m = std::make_shared<BodyMesh>();
  m->mesh = geom::meshShape(solid->shape(), {}, nullptr);
  std::tie(m->faces, m->edges) = solid->referAll(body);
  meshed_.push_front({solid, body, m});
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
