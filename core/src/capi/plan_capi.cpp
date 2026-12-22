// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI for Plan mode queries (plan/plan.h): the room schedule and the spaces.
#include <nlohmann/json.hpp>

#include <string>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "error.h"
#include "plan/plan.h"
#include "plan/to_drawing.h"

using aiocad::capi::fail;
using aiocad::capi::guarded;

namespace {

nlohmann::json ringJson(const aiocad::plan::Ring& r) {
  auto a = nlohmann::json::array();
  for (const auto& p : r) {
    a.push_back(p.x);
    a.push_back(p.y);
  }
  return a;
}

}  // namespace

int32_t ac_plan_as_drawing(ac_document* d, ac_document** out, uint64_t* out_plan_objects) {
  if (!d || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    aiocad::plan::DrawingExport x = aiocad::plan::asDrawing(*d->impl);
    auto r = new ac_document;
    r->impl = std::move(x.document);
    if (out_plan_objects) *out_plan_objects = x.planObjects;
    *out = r;
  });
}

int32_t ac_plan_info(ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    namespace plan = aiocad::plan;
    const plan::Input in = plan::inputFrom(*d->impl);
    const plan::Plan p = plan::build(in);
    plan::Schedule s = plan::schedule(p);
    for (auto& r : s.rows) {
      for (const auto& room : in.rooms) {
        if (room.id == r.room && r.room != 0) r.name = room.name;
      }
    }
    nlohmann::json j;
    auto rows = nlohmann::json::array();
    for (const auto& r : s.rows) {
      rows.push_back({{"room", r.room},
                      {"name", r.name},
                      {"carpet", r.carpetArea},
                      {"built_up", r.builtUpArea},
                      {"perimeter", r.perimeter}});
    }
    j["rows"] = rows;
    j["carpet"] = s.carpetArea;
    j["built_up"] = s.builtUpArea;
    j["floor_built_up"] = s.floorBuiltUpArea;
    auto rooms = nlohmann::json::array();
    for (const auto& r : p.rooms) rooms.push_back({{"id", r.id}, {"space", r.space}, {"problem", r.problem}});
    j["rooms"] = rooms;
    auto spaces = nlohmann::json::array();
    for (const auto& sp : p.spaces) {
      spaces.push_back({{"enclosed", sp.enclosed},
                        {"room", sp.room},
                        {"carpet", sp.carpetArea},
                        {"ring", ringJson(sp.ring)}});
    }
    j["spaces"] = spaces;
    aiocad::capi::copyOut(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), buf, capacity, out_len);
  });
}
