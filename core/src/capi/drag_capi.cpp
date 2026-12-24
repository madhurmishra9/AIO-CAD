// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: dragging geometry that has constraints (bindings/aiocad_core.h, "dragging").
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/drag.h"
#include "document/geometry.h"
#include "draw2d/dimension.h"

using aiocad::Error;
using aiocad::ErrorKind;
using aiocad::capi::fail;
using aiocad::capi::guarded;
using aiocad::capi::statusOf;
namespace doc = aiocad::doc;
namespace geom2d = aiocad::geom2d;

struct ac_drag {
  using Changed = std::map<doc::EntityId, doc::Entity>;

  ac_drag(std::shared_ptr<doc::Document> d, uint64_t id, std::string grip, double tolerance, ac_drag_callback cb,
          void* user)
      : document(std::move(d)), revision(document->revision()) {
    worker = std::thread([this, id, grip = std::move(grip), tolerance, cb, user] { run(id, grip, tolerance, cb, user); });
  }
  ~ac_drag() {
    {
      std::lock_guard lock(mutex);
      ended = true;
    }
    wake.notify_all();
    worker.join();
  }

  void run(uint64_t id, const std::string& grip, double tolerance, ac_drag_callback cb, void* user) {
    std::unique_ptr<doc::RuleDrag> drag;
    try {
      drag = std::make_unique<doc::RuleDrag>(*document, id, grip, [this] { return ended.load(); });
      if (drag->revision() != revision) throw Error(ErrorKind::State, "the drawing has changed");
    } catch (...) {
      std::lock_guard lock(mutex);
      error = std::current_exception();
    }
    const doc::Entity settings = *document->get(doc::kDocumentEntity);
    const auto style = aiocad::draw2d::DimStyle::of(&settings);
    while (true) {
      geom2d::Vec2 to;
      uint64_t seq = 0;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return ended || wanted; });
        if (ended) return;
        to = *wanted;
        seq = asked;
        wanted.reset();
      }
      if (drag) {
        try {
          Changed next = drag->move(to);
          std::vector<double> lines = outlineOf(*document, next, style, tolerance);
          std::lock_guard lock(mutex);
          changed = std::move(next);
          outline = std::move(lines);
        } catch (...) {
          std::lock_guard lock(mutex);
          error = std::current_exception();
        }
      }
      if (ended) return;
      if (cb) cb(user, seq);
    }
  }

  static std::vector<double> outlineOf(const doc::Document& d, const Changed& changed, const aiocad::draw2d::DimStyle& style, double tolerance) {
    std::vector<double> out;
    const auto end = [&] { out.insert(out.end(), 2, std::numeric_limits<double>::quiet_NaN()); };
    for (const auto& [_, e] : changed) {
      if (e.type == "dimension") {
        const auto own = d.get(std::get<doc::Ref>(e.props.at("style")).id);
        const auto look = aiocad::draw2d::dimStyleOf(e, style, [&](doc::EntityId) { return own ? &*own : nullptr; });
        const auto marks = aiocad::draw2d::dimensionMarks(e, look, tolerance);
        for (const auto& s : marks.strokes) {
          for (const auto& p : s) out.insert(out.end(), {p.x, p.y});
          end();
        }
        for (const auto& f : marks.fills) {
          for (const auto& ring : f) {
            for (const auto& p : ring) out.insert(out.end(), {p.x, p.y});
            out.insert(out.end(), {ring[0].x, ring[0].y});
            end();
          }
        }
        continue;
      }
      for (const auto& c : doc::curvesOf(e)) {
        for (const auto& p : geom2d::tessellate(c, tolerance, 2000)) out.insert(out.end(), {p.x, p.y});
        end();
      }
    }
    return out;
  }

  const std::shared_ptr<doc::Document> document;
  const uint64_t revision;
  std::mutex mutex;
  std::condition_variable wake;
  std::atomic<bool> ended{false};
  std::optional<geom2d::Vec2> wanted;  // the newest place that isn't being solved yet
  uint64_t asked = 0;
  Changed changed;
  std::vector<double> outline;
  std::exception_ptr error;
  std::thread worker;
};

extern "C" {

int32_t ac_drag_begin(ac_document* d, uint64_t id, const char* grip, double tolerance, ac_drag_callback cb, void* user,
                      ac_drag** out) {
  if (!d || !grip || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!(tolerance > 0)) return fail(AC_ERR_INVALID_ARGUMENT, "the tolerance must be greater than 0");
  *out = nullptr;
  return guarded([&] { *out = new ac_drag(d->impl, id, grip, tolerance, cb, user); });
}

int32_t ac_drag_move(ac_drag* g, double x, double y, uint64_t* out_seq) {
  if (!g) return fail(AC_ERR_INVALID_ARGUMENT, "null drag");
  if (!(std::abs(x) <= 1e12 && std::abs(y) <= 1e12)) return fail(AC_ERR_INVALID_ARGUMENT, "the point must be finite");
  {
    std::lock_guard lock(g->mutex);
    g->wanted = geom2d::Vec2{x, y};
    ++g->asked;
    if (out_seq) *out_seq = g->asked;
  }
  g->wake.notify_all();
  return AC_OK;
}

int32_t ac_drag_status(ac_drag* g) {
  if (!g) return fail(AC_ERR_INVALID_ARGUMENT, "null drag");
  std::lock_guard lock(g->mutex);
  std::string message;
  const int32_t status = statusOf(g->error, message);
  return status == AC_OK ? AC_OK : fail(status, message);
}

int32_t ac_drag_outline(ac_drag* g, double* xy, size_t capacity, size_t* out_count) {
  if (!g || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  std::lock_guard lock(g->mutex);
  *out_count = g->outline.size();
  for (size_t i = 0; xy && i < std::min(capacity, g->outline.size()); ++i) xy[i] = g->outline[i];
  return AC_OK;
}

int32_t ac_drag_apply(ac_drag* g, size_t* out_changed) {
  if (!g) return fail(AC_ERR_INVALID_ARGUMENT, "null drag");
  if (const int32_t status = ac_drag_status(g); status != AC_OK) return status;
  return guarded([&] {
    ac_drag::Changed next;
    {
      std::lock_guard lock(g->mutex);
      next = g->changed;
    }
    doc::Document& d = *g->document;
    if (d.revision() != g->revision) throw Error(ErrorKind::State, "the drawing has changed since the drag began");
    for (const auto& [id, e] : next) {
      const auto old = d.getPending(id);
      if (!old) throw Error(ErrorKind::State, "the drawing has changed since the drag began");
      for (const auto& [prop, v] : e.props) {
        if (old->props.at(prop) != v) d.set(id, prop, v);
      }
    }
    if (out_changed) *out_changed = next.size();
  });
}

void ac_drag_end(ac_drag* g) { delete g; }

}  // extern "C"
