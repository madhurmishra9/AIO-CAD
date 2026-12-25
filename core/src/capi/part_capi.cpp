// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: parts (bindings/aiocad_core.h, "parts").
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/box.h"
#include "document/shapes.h"
#include "document/steps.h"
#include "io/aiocad_file.h"
#include "io/atomic_file.h"
#include "io/shaded_image.h"
#include "part/describe.h"
#include "part/engine.h"
#include "part/export.h"
#include "part/project.h"
#include "sheet/attach.h"

using aiocad::capi::copyOut;
using aiocad::capi::fail;
using aiocad::capi::guarded;
namespace doc = aiocad::doc;
namespace part = aiocad::part;
namespace sheet = aiocad::sheet;

namespace {

// The file is there while solids are built. Failing to write it is no reason not to build them.
void guardBuild(const std::string& path, const doc::Document& d, part::Engine::Moment m) {
  const std::filesystem::path file = std::u8string(path.begin(), path.end());
  std::error_code ignored;
  try {
    if (m == part::Engine::Moment::After) {
      std::filesystem::remove(file, ignored);
    } else if (m == part::Engine::Moment::BeforeAdding) {
      aiocad::io::writeFileAtomically(path, aiocad::io::serialize(d.snapshotForSave()));
    } else {
      std::ofstream(file, std::ios::binary | std::ios::trunc).flush();
    }
  } catch (const std::exception&) {
    std::filesystem::remove(file, ignored);
  }
}

// What on the shown sheet no longer has what it was on.
std::vector<uint64_t> lostOn(const doc::Document& d, const part::PartState& p) {
  std::vector<uint64_t> out;
  if (!p.views) return out;
  for (const auto& [id, on] : p.views->targets) {
    const auto e = d.get(id);
    if (e && !std::get<doc::Shapes>(e->props.at("shapes")).empty() && !sheet::attachedPoints(*e, on)) out.push_back(id);
  }
  return out;
}

nlohmann::json problemsOn(const part::PartState& p) {
  auto out = nlohmann::json::array();
  if (!p.views) return out;
  for (const auto& [id, v] : p.views->views) {
    if (v && !v->message.empty()) out.push_back({{"id", id}, {"message", v->message}});
  }
  return out;
}

}  // namespace

const std::shared_ptr<part::Engine>& ac_document::parts() const {
  std::call_once(once, [this] {
    engine = std::make_shared<part::Engine>(impl, [file = guard, d = impl](part::Engine::Moment m) {
      std::lock_guard lock(file->mutex);
      if (!file->path.empty()) guardBuild(file->path, *d, m);
    });
  });
  return engine;
}

void ac_document::setGuardFile(std::string path) {
  std::lock_guard lock(guard->mutex);
  guard->path = std::move(path);
}

std::shared_ptr<part::Engine> ac_document::partsIfAny() const {
  return impl->list("body").empty() && impl->list("mesh").empty() ? nullptr : parts();
}

std::vector<aiocad::io::ShadedBody> thumbnailSolids(const std::shared_ptr<part::Engine>& parts,
                                                    const std::vector<doc::Entity>& entities) {
  std::vector<aiocad::io::ShadedBody> out;
  if (!parts) return out;
  parts->waitIdle(std::chrono::milliseconds(500));
  const part::PartPtr state = parts->state();
  for (const auto& b : part::exportBodies(entities, *state)) {
    const auto mesh = state->meshes.find(b.id);
    if (mesh != state->meshes.end() && mesh->second) out.push_back({{mesh->second, &mesh->second->mesh}, b.rgba});
  }
  return out;
}

namespace {

template <typename F>
int32_t withDoc(const ac_document* d, F&& f) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded(std::forward<F>(f));
}

void idsOut(const std::vector<doc::EntityId>& all, uint64_t* ids, size_t capacity, size_t* out_count) {
  *out_count = all.size();
  for (size_t i = 0; ids && i < all.size() && i < capacity; ++i) ids[i] = all[i];
}

const char* statusName(part::StepState::Status s) {
  switch (s) {
    case part::StepState::Built: return "built";
    case part::StepState::Failed: return "failed";
    case part::StepState::Suppressed: return "suppressed";
    case part::StepState::NotReached: break;
  }
  return "waiting";
}

}  // namespace

extern "C" {

int32_t ac_document_add_box(ac_document* d, double x, double y, double z, double width, double depth, double height,
                            const char* name, uint64_t* out_body) {
  if (!out_body) return fail(AC_ERR_INVALID_ARGUMENT, "out_body is null");
  return withDoc(d, [&] { *out_body = doc::addBox(*d->impl, {x, y, z, width, depth, height}, name ? name : ""); });
}

int32_t ac_document_steps(const ac_document* d, uint64_t* ids, size_t capacity, size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] { idsOut(doc::steps::inOrder(*d->impl), ids, capacity, out_count); });
}

int32_t ac_document_move_step(ac_document* d, uint64_t step, uint64_t before) {
  return withDoc(d, [&] { doc::steps::move(*d->impl, step, before); });
}

int32_t ac_document_roll_to(ac_document* d, uint64_t step) {
  return withDoc(d, [&] { doc::steps::rollTo(*d->impl, step); });
}

int32_t ac_document_steps_with(const ac_document* d, uint64_t step, uint64_t* ids, size_t capacity, size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] { idsOut(doc::steps::goWith(*d->impl, {step}), ids, capacity, out_count); });
}

int32_t ac_document_remove_step(ac_document* d, uint64_t step) {
  return withDoc(d, [&] { doc::steps::remove(*d->impl, {step}); });
}

int32_t ac_document_remove_body(ac_document* d, uint64_t body) {
  return withDoc(d, [&] { doc::steps::removeBody(*d->impl, body); });
}

int32_t ac_document_project(ac_document* d, uint64_t sketch, const char* shapes, uint64_t* ids, size_t capacity,
                            size_t* out_count) {
  if (!shapes || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    idsOut(part::project(*d->impl, *d->parts()->state(), sketch, doc::parseShapes(shapes)), ids, capacity, out_count);
  });
}

int32_t ac_part_state(const ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] {
    using nlohmann::json;
    const part::PartPtr p = d->parts()->state();
    json steps = json::array(), bodies = json::array();
    for (const auto& s : p->steps) {
      steps.push_back({{"id", s.id}, {"type", s.type}, {"body", s.body}, {"status", statusName(s.status)},
                       {"message", s.message}, {"property", s.property}, {"bad", s.bad}});
    }
    for (const auto& [id, _] : p->bodies) bodies.push_back(id);
    json files = json::array();
    for (const auto& [id, f] : p->files) files.push_back({{"id", id}, {"message", f->message}});
    size_t triangles = 0;
    std::vector<float> box;
    for (const auto& [id, m] : p->meshes) {
      if (!m) continue;
      triangles += m->mesh.triangleCount();
      const auto e = d->impl->get(id);
      if (!e || !std::get<bool>(e->props.at("visible")) || m->mesh.positions.empty()) continue;
      if (box.empty()) box.insert(box.end(), m->mesh.boundsMin, m->mesh.boundsMin + 3), box.insert(box.end(), m->mesh.boundsMax, m->mesh.boundsMax + 3);
      for (size_t k = 0; k < 3; ++k) box[k] = std::min(box[k], m->mesh.boundsMin[k]), box[k + 3] = std::max(box[k + 3], m->mesh.boundsMax[k]);
    }
    json assemblies = json::array();
    for (const auto& [id, a] : p->assemblies) {
      json in = json::array(), mates = json::array();
      for (const auto& [i, s] : a->instances) in.push_back({{"id", i}, {"place", part::toNumbers(s.place)}, {"freedom", s.freedom}});
      for (const auto& [m, message] : a->mates) mates.push_back({{"id", m}, {"message", message}});
      assemblies.push_back({{"id", id}, {"parts", std::move(in)}, {"mates", std::move(mates)}});
    }
    if (p->assembly) {
      const auto shows = [&](doc::EntityId id) {
        const auto e = d->impl->get(id);
        return e && std::get<bool>(e->props.at("visible"));
      };
      box.clear();
      if (const auto b = part::boxOf(*p, p->assembly, shows)) {
        for (const auto* v : {&b->min, &b->max}) {
          for (const double x : *v) box.push_back(float(x));
        }
      }
    }
    const json j = {{"assemblies", std::move(assemblies)}, {"revision", p->revision}, {"steps", std::move(steps)}, {"bodies", std::move(bodies)}, {"meshes", std::move(files)},
                    {"box", box}, {"section", p->section ? p->section->message : ""}, {"triangles", triangles}, {"lost", lostOn(*d->impl, *p)}, {"views", problemsOn(*p)}};
    copyOut(j.dump(-1, ' ', false, json::error_handler_t::replace), buf, capacity, out_len);
  });
}

int32_t ac_part_describe(const ac_document* d, const char* shape, char* buf, size_t capacity, size_t* out_len) {
  if (!shape) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    const doc::Shapes refs = doc::parseShapes("[" + std::string(shape) + "]");
    if (refs.size() != 1) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "one shape is needed");
    const part::ShapeInfo i = part::describe(*d->parts()->state(), refs[0]);
    const auto xyz = [](const auto& v) { return nlohmann::json{v.X(), v.Y(), v.Z()}; };
    const nlohmann::json j = {
        {"type", i.type}, {"point", xyz(i.point)}, {"direction", xyz(i.direction)}, {"radius", i.radius}};
    copyOut(j.dump(), buf, capacity, out_len);
  });
}

int32_t ac_part_handle(const ac_document* d, uint64_t step, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] {
    const auto e = d->impl->get(step);
    if (!e) throw aiocad::Error(aiocad::ErrorKind::NotFound, "no such step");
    const part::Handle h = part::handleOf(*d->parts()->state(), *e);
    const auto xyz = [](const auto& v) { return nlohmann::json{v.X(), v.Y(), v.Z()}; };
    const nlohmann::json j = {{"kind", h.kind},       {"property", h.property},
                              {"point", xyz(h.point)}, {"direction", xyz(h.direction)},
                              {"axis", xyz(h.axis)},   {"scale", h.scale}};
    copyOut(j.dump(), buf, capacity, out_len);
  });
}

int32_t ac_part_set_guard(ac_document* d, const char* path) {
  return withDoc(d, [&] { d->setGuardFile(path ? path : ""); });
}

int32_t ac_part_set_section(ac_document* d, const double* plane) {
  return withDoc(d, [&] {
    std::optional<part::SectionPlane> at;
    if (plane) at = part::SectionPlane{{plane[0], plane[1], plane[2]}, {plane[3], plane[4], plane[5]}};
    d->parts()->setSection(at);
  });
}

int32_t ac_part_add_instance(ac_document* d, uint64_t assembly, uint64_t body, uint64_t* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { *out = part::addPart(*d->impl, *d->parts()->state(), assembly, body); });
}

int32_t ac_part_drag(ac_document* d, uint64_t instance, const double* from, const double* to) {
  if (!from || !to) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    d->parts()->setPull(part::PartPull{instance, {from[0], from[1], from[2]}, {to[0], to[1], to[2]}});
  });
}

int32_t ac_part_drop(ac_document* d, const char* label, int32_t* out_moved) {
  if (out_moved) *out_moved = 0;
  return withDoc(d, [&] {
    const auto& parts = d->parts();
    try {
      // The last step may still be on its way; if that takes long, what shows now is what is kept.
      if (label) parts->waitIdle(std::chrono::milliseconds(3000));
      const part::PartPtr p = parts->state();
      std::map<doc::EntityId, doc::Numbers> moved;
      for (const auto& [_, a] : p->assemblies) {
        for (const auto& [id, i] : a->instances) {
          const auto e = label ? d->impl->get(id) : std::nullopt;
          if (e && !(part::placeIn(*e) == i.place)) moved[id] = part::toNumbers(i.place);
        }
      }
      if (!moved.empty()) {
        d->impl->begin(label);
        try {
          for (auto& [id, place] : moved) d->impl->set(id, "place", std::move(place));
          d->impl->commit();
        } catch (...) {
          if (d->impl->inTransaction()) d->impl->abort();
          throw;
        }
        if (out_moved) *out_moved = 1;
      }
    } catch (...) {
      parts->setPull(std::nullopt);
      throw;
    }
    parts->setPull(std::nullopt);
  });
}

int32_t ac_part_busy(const ac_document* d, double* out_progress) {
  if (!d) return 0;
  const auto& parts = d->parts();
  if (out_progress) *out_progress = parts->progress();
  return parts->busy() ? 1 : 0;
}

int32_t ac_part_wait_idle(const ac_document* d, int32_t timeout_ms) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  const auto timeout = timeout_ms < 0 ? std::chrono::hours(24 * 365) : std::chrono::milliseconds(timeout_ms);
  bool done = false;
  const int32_t rc = guarded([&] { done = d->parts()->waitIdle(std::chrono::duration_cast<std::chrono::milliseconds>(timeout)); });
  return rc != AC_OK ? rc : done ? AC_OK : fail(AC_ERR_STATE, "the solids are still being built");
}

int32_t ac_part_add_listener(ac_document* d, ac_document_callback cb, void* user_data, uint64_t* out_token) {
  if (!cb || !out_token) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    *out_token = d->parts()->addListener([cb, user_data](const part::PartPtr& p) { cb(user_data, p->revision); });
  });
}

void ac_part_remove_listener(ac_document* d, uint64_t token) {
  if (d) d->parts()->removeListener(token);
}

}  // extern "C"
