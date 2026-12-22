// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/document_view.h"

#include <condition_variable>
#include <map>
#include <mutex>
#include <vector>

#include "error.h"
#include "geom/mesh.h"

namespace aiocad::render {

namespace {

struct BoxShape {
  double x = 0, y = 0, z = 0, width = 0, depth = 0, height = 0;
  bool operator==(const BoxShape&) const = default;
};

struct Shown {
  BoxShape shape;
  ItemStyle style;
  uint64_t generation = 0;  // the mesh job whose result is wanted
  bool meshed = false;      // a mesh for `shape` is in the viewport
};

double number(const doc::Entity& e, const char* prop) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<double>(it->second) ? std::get<double>(it->second) : 0.0;
}

uint32_t colourOf(const doc::Entity& e) {
  auto it = e.props.find(std::string_view("colour"));
  return it != e.props.end() && std::holds_alternative<doc::Colour>(it->second)
             ? std::get<doc::Colour>(it->second).rgba
             : 0;
}

doc::EntityId refOf(const doc::Entity& e, const char* prop) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<doc::Ref>(it->second) ? std::get<doc::Ref>(it->second).id
                                                                            : doc::kNoEntity;
}

bool boolOf(const doc::Entity& e, const char* prop, bool fallback) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<bool>(it->second) ? std::get<bool>(it->second) : fallback;
}

}  // namespace

struct DocumentView::State {
  std::mutex mutex;
  std::condition_variable idle;
  Viewport* viewport = nullptr;  // null once detached
  std::shared_ptr<doc::Document> doc;
  jobs::Pool* pool = nullptr;

  std::map<doc::EntityId, Shown> shown;
  std::map<doc::EntityId, std::shared_ptr<jobs::Job>> meshing;
  uint64_t nextGeneration = 1;
  uint64_t syncedRevision = UINT64_MAX;  // revision the last sync read
  bool syncQueued = false;
  bool syncAgain = false;
  bool fitted = false;  // framed since the scene last became non-empty
  uint64_t failures = 0;

  bool busy() const { return syncQueued || !meshing.empty(); }

  static void requestSync(const std::shared_ptr<State>& s) {
    {
      std::lock_guard lock(s->mutex);
      if (!s->viewport) return;
      if (s->syncQueued) {
        s->syncAgain = true;
        return;
      }
      s->syncQueued = true;
    }
    std::weak_ptr<State> weak = s;
    jobs::Job::start([weak](Progress&) {
      if (auto st = weak.lock()) sync(st);
    }, nullptr, *s->pool);
  }

  // Reads the committed document and brings the viewport in line. Runs on the pool, one at a
  // time (syncQueued); a request arriving meanwhile runs another pass.
  static void sync(const std::shared_ptr<State>& s) {
    for (;;) {
      // Committed state only, read outside our lock (document locks are independent).
      const uint64_t revision = s->doc->revision();
      std::map<doc::EntityId, doc::Entity> layers;
      for (doc::EntityId id : s->doc->list("layer")) {
        if (auto e = s->doc->get(id)) layers.emplace(id, std::move(*e));
      }
      std::vector<doc::Entity> boxes;
      for (doc::EntityId id : s->doc->list("box")) {
        if (auto e = s->doc->get(id)) boxes.push_back(std::move(*e));
      }

      std::unique_lock lock(s->mutex);
      if (!s->viewport) return;
      std::map<doc::EntityId, bool> present;
      for (const doc::Entity& b : boxes) {
        present[b.id] = true;
        const BoxShape shape{number(b, "x"), number(b, "y"), number(b, "z"),
                             number(b, "width"), number(b, "depth"), number(b, "height")};
        ItemStyle style;
        uint32_t rgba = colourOf(b);
        auto layer = layers.find(refOf(b, "layer"));
        if (layer != layers.end()) {
          if (rgba == 0) rgba = colourOf(layer->second);
          style.visible = boolOf(layer->second, "visible", true);
        }
        if (rgba != 0) {
          style.rgb[0] = float((rgba >> 24) & 0xFF) / 255.0f;
          style.rgb[1] = float((rgba >> 16) & 0xFF) / 255.0f;
          style.rgb[2] = float((rgba >> 8) & 0xFF) / 255.0f;
        }
        auto [it, inserted] = s->shown.try_emplace(b.id);
        Shown& sh = it->second;
        const bool reshape = inserted || !(sh.shape == shape);
        sh.style = style;
        if (reshape) {
          sh.shape = shape;
          sh.meshed = false;
          startMesh(s, b.id, sh);
        } else if (sh.meshed) {
          s->viewport->setItemStyle(b.id, style);
        }
      }
      for (auto it = s->shown.begin(); it != s->shown.end();) {
        if (present.count(it->first)) {
          ++it;
          continue;
        }
        s->viewport->removeItem(it->first);
        if (auto job = s->meshing.find(it->first); job != s->meshing.end()) {
          job->second->cancel();
          s->meshing.erase(job);
        }
        it = s->shown.erase(it);
      }
      if (s->shown.empty()) s->fitted = false;
      s->syncedRevision = revision;
      if (s->syncAgain) {
        s->syncAgain = false;
        continue;
      }
      s->syncQueued = false;
      maybeSettle(*s);
      return;
    }
  }

  // Under the lock.
  static void startMesh(const std::shared_ptr<State>& s, doc::EntityId id, Shown& sh) {
    if (auto old = s->meshing.find(id); old != s->meshing.end()) old->second->cancel();
    const uint64_t gen = sh.generation = s->nextGeneration++;
    const BoxShape shape = sh.shape;
    auto result = std::make_shared<geom::Mesh>();
    std::weak_ptr<State> weak = s;
    s->meshing[id] = jobs::Job::start(
        [shape, result](Progress& p) {
          *result = geom::meshShape(geom::makeBoxAt(shape.x, shape.y, shape.z, shape.width, shape.depth, shape.height),
                                    {}, &p);
        },
        [weak, id, gen, result](jobs::Job& job) {
          auto st = weak.lock();
          if (!st) return;
          std::lock_guard lock(st->mutex);
          auto running = st->meshing.find(id);
          auto sh = st->shown.find(id);
          const bool current = sh != st->shown.end() && sh->second.generation == gen;
          if (current && running != st->meshing.end()) st->meshing.erase(running);
          if (!st->viewport || !current) {
            maybeSettle(*st);
            return;
          }
          if (job.error()) {
            try {
              std::rethrow_exception(job.error());
            } catch (const Error& e) {
              if (e.kind() != ErrorKind::Cancelled) ++st->failures;
            } catch (...) {
              ++st->failures;
            }
            st->viewport->removeItem(id);
          } else {
            st->viewport->setItem(id, std::move(*result), sh->second.style);
            sh->second.meshed = true;
          }
          maybeSettle(*st);
        },
        *s->pool);
  }

  // Under the lock: frame the scene once the first complete picture is in, and wake waiters.
  static void maybeSettle(State& s) {
    if (s.busy()) return;
    if (!s.fitted && s.viewport) {
      // Frame the first complete picture; an empty scene stays unframed, so the first boxes
      // added to a new document are framed too.
      s.viewport->fitAll();
      s.fitted = !s.shown.empty();
    }
    s.idle.notify_all();
  }
};

DocumentView::DocumentView(Viewport& viewport, std::shared_ptr<doc::Document> doc, jobs::Pool& pool)
    : state_(std::make_shared<State>()) {
  if (!doc) throw Error(ErrorKind::InvalidArgument, "null document");
  state_->viewport = &viewport;
  state_->doc = std::move(doc);
  state_->pool = &pool;
  viewport.clearItems();
  std::weak_ptr<State> weak = state_;
  listener_ = state_->doc->addListener([weak](uint64_t, const std::vector<doc::EntityId>&) {
    if (auto s = weak.lock()) State::requestSync(s);
  });
  State::requestSync(state_);
}

DocumentView::~DocumentView() {
  state_->doc->removeListener(listener_);  // no new syncs after this
  std::lock_guard lock(state_->mutex);
  state_->viewport = nullptr;
  for (auto& [id, job] : state_->meshing) job->cancel();
  state_->meshing.clear();
  state_->idle.notify_all();
}

bool DocumentView::waitIdle(std::chrono::milliseconds timeout) {
  std::unique_lock lock(state_->mutex);
  return state_->idle.wait_for(lock, timeout, [this] {
    return !state_->viewport || (!state_->busy() && state_->syncedRevision == state_->doc->revision());
  });
}

uint64_t DocumentView::failures() const {
  std::lock_guard lock(state_->mutex);
  return state_->failures;
}

}  // namespace aiocad::render
