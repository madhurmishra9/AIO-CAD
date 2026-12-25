// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI for Plan mode queries (plan/plan.h): the room schedule and the spaces.
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/building.h"
#include "document/floors.h"
#include "document/sketch_drawing.h"
#include "error.h"
#include "media/picture.h"
#include "plan/dimensions.h"
#include "plan/plan.h"
#include "plan/roof.h"
#include "plan/stairs.h"
#include "plan/link.h"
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

// Throws unless it is 0 or a level.
uint64_t floorOf(const ac_document* d, uint64_t floor) {
  if (floor) {
    const auto e = d->impl->getPending(floor);
    if (!e || e->type != "level") throw aiocad::Error(aiocad::ErrorKind::NotFound, "no floor #" + std::to_string(floor));
  }
  return floor;
}

}  // namespace

int32_t ac_plan_floors(const ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    auto j = nlohmann::json::array();
    for (const auto& s : aiocad::doc::pendingStoreysOf(*d->impl)) {
      j.push_back({{"id", s.id}, {"name", s.name}, {"order", s.order}, {"floor", s.floor},
                   {"height", s.height}, {"slab", s.slab}, {"below", s.below}});
    }
    aiocad::capi::copyOut(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), buf, capacity, out_len);
  });
}

int32_t ac_plan_add_floor(ac_document* d, const char* name, uint64_t beside, int32_t above, uint64_t* out) {
  if (!d || !name || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] { *out = aiocad::doc::addFloor(*d->impl, name, floorOf(d, beside), above != 0); });
}

int32_t ac_plan_copy_floor(ac_document* d, uint64_t floor, const char* name, uint32_t with, uint64_t* out) {
  if (!d || !name || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const aiocad::doc::FloorCopy what{(with & AC_FLOOR_ROOMS) != 0, (with & AC_FLOOR_STAIRS) != 0,
                                      (with & AC_FLOOR_DRAWING) != 0, (with & AC_FLOOR_ROOFS_UP) != 0};
    *out = aiocad::doc::copyFloor(*d->impl, floorOf(d, floor), name, what);
  });
}

int32_t ac_plan_stair(ac_document* d, uint64_t floor, const char* options, char* buf, size_t capacity, size_t* out_len) {
  if (!d || !options) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    namespace plan = aiocad::plan;
    using json = nlohmann::json;
    const json j = json::parse(options, nullptr, false);
    if (!j.is_object()) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "the options aren't a JSON object");
    plan::Stair s;
    try {
      if (const uint64_t id = j.value("id", uint64_t(0))) {
        const plan::Input in = plan::inputFrom(*d->impl, floorOf(d, floor));
        const auto it = std::find_if(in.stairs.begin(), in.stairs.end(), [&](const plan::Stair& x) { return x.id == id; });
        if (it == in.stairs.end()) throw aiocad::Error(aiocad::ErrorKind::NotFound, "no stair #" + std::to_string(id) + " on this floor");
        s = *it;
      } else {
        const std::string kind = j.value("kind", "straight");
        s.kind = kind == "l" ? plan::Stair::Kind::L : kind == "u" ? plan::Stair::Kind::U : plan::Stair::Kind::Straight;
        if (j.contains("position")) s.position = {j.at("position").at(0).get<double>(), j.at("position").at(1).get<double>()};
        s.rotation = j.value("rotation", s.rotation);
        s.width = j.value("width", s.width);
        s.going = j.value("going", s.going);
        s.gap = j.value("gap", s.gap);
        s.steps = j.value("steps", 0);
        s.first = j.value("first", 0);
        s.right = j.value("turn", "left") == "right";
        s.height = j.value("height", 0.0);
        if (!(s.height > 0)) s.height = aiocad::doc::storeyAt(aiocad::doc::pendingStoreysOf(*d->impl), floorOf(d, floor)).height;
        const double most = aiocad::doc::kMaxLength;
        for (double x : {s.position.x, s.position.y, s.rotation, s.width, s.going, s.gap, s.height}) {
          if (!(std::fabs(x) <= most)) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "a length of the stair is out of range");
        }
      }
    } catch (const json::exception& e) {
      throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, std::string("stair options: ") + e.what());
    }
    const plan::StairGeometry g = plan::stairOf(s);
    auto steps = json::array();
    for (const auto& st : g.steps) steps.push_back({{"ring", ringJson(st.ring)}, {"top", st.top}, {"landing", st.landing}});
    const json out = {{"rises", g.rises}, {"rise", g.rise}, {"height", g.height}, {"warning", g.warning},
                      {"steps", steps}, {"path", ringJson(g.path)}};
    aiocad::capi::copyOut(out.dump(), buf, capacity, out_len);
  });
}

int32_t ac_plan_roof(ac_document* d, uint64_t roof, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    namespace plan = aiocad::plan;
    const auto e = d->impl->get(roof);
    if (!e || e->type != "roof") throw aiocad::Error(aiocad::ErrorKind::NotFound, "no roof #" + std::to_string(roof));
    const plan::Input in = plan::inputFrom(*d->impl, std::get<aiocad::doc::Ref>(e->props.at("owner")).id);
    const auto it = std::find_if(in.roofs.begin(), in.roofs.end(), [&](const plan::Roof& r) { return r.id == roof; });
    if (it == in.roofs.end()) throw aiocad::Error(aiocad::ErrorKind::NotFound, "roof #" + std::to_string(roof) + " is on a hidden layer");
    const plan::RoofGeometry g = plan::roofOf(*it, plan::build(in), in.ceiling);
    auto walls = nlohmann::json::array(), eaves = nlohmann::json::array(), folds = nlohmann::json::array();
    for (const auto& r : g.walls) walls.push_back(ringJson(r));
    for (const auto& r : g.eaves) eaves.push_back(ringJson(r));
    for (const auto& [a, b] : g.folds) folds.push_back({a.x, a.y, b.x, b.y});
    const nlohmann::json out = {{"problem", g.problem}, {"base", g.base}, {"top", g.top}, {"walls", walls}, {"eaves", eaves}, {"folds", folds}};
    aiocad::capi::copyOut(out.dump(), buf, capacity, out_len);
  });
}

int32_t ac_plan_move_floor(ac_document* d, uint64_t level, int32_t steps) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] { aiocad::doc::moveFloor(*d->impl, floorOf(d, level), steps); });
}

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

int32_t ac_sketch_as_drawing(ac_document* d, uint64_t sketch, ac_document** out) {
  if (!d || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    auto drawing = aiocad::doc::sketchAsDrawing(*d->impl, sketch);
    auto r = new ac_document;
    r->impl = std::move(drawing);
    *out = r;
  });
}

int32_t ac_plan_link(ac_document* d, uint64_t block, const char* name, const char* path, const char* stamp, const ac_document* from,
                     uint64_t* out) {
  if (!d || !name || !path || !stamp || !from || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (d == from) return fail(AC_ERR_INVALID_ARGUMENT, "a drawing can't be linked into itself");
  return guarded([&] { *out = aiocad::plan::link(*d->impl, block, name, path, stamp, *from->impl); });
}

int32_t ac_plan_unlink(ac_document* d, uint64_t block) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] { aiocad::plan::unlink(*d->impl, block); });
}

int32_t ac_checksum(const uint8_t* bytes, size_t size, char* buf, size_t capacity) {
  if ((!bytes && size) || !buf || capacity < 65) return fail(AC_ERR_INVALID_ARGUMENT, "null argument, or no room for the checksum");
  return guarded([&] {
    const std::string s = aiocad::media::sha256(bytes, size);
    std::copy(s.c_str(), s.c_str() + s.size() + 1, buf);
  });
}

int32_t ac_plan_info(ac_document* d, uint64_t floor, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    namespace plan = aiocad::plan;
    const plan::Input in = plan::inputFrom(*d->impl, floorOf(d, floor));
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

int32_t ac_plan_dimension_at(ac_document* d, uint64_t floor, double x, double y, double tolerance, char* buf, size_t capacity,
                             size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    namespace plan = aiocad::plan;
    std::string out;
    const auto dims = plan::autoDimensions(*d->impl, floorOf(d, floor));
    const auto document = d->impl->get(aiocad::doc::kDocumentEntity);
    const auto style = plan::planDimStyle(document ? &*document : nullptr);
    if (const auto i = plan::dimensionAt(dims, style, {x, y}, tolerance)) {
      const auto& a = dims[*i];
      out = nlohmann::json{{"index", *i},
                           {"value", a.value},
                           {"text", aiocad::draw2d::dimensionText(a.entity, style)},
                           {"rotation", std::get<double>(a.entity.props.at("rotation"))},
                           {"from", int(plan::editOf(a, true))},
                           {"to", int(plan::editOf(a, false))}}
                .dump();
    }
    aiocad::capi::copyOut(out, buf, capacity, out_len);
  });
}

int32_t ac_edit_plan_dimension(ac_document* d, uint64_t floor, int32_t index, double value, int32_t move_from) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    const auto dims = aiocad::plan::autoDimensions(*d->impl, floorOf(d, floor));
    if (index < 0 || size_t(index) >= dims.size()) {
      throw aiocad::Error(aiocad::ErrorKind::NotFound, "there is no such dimension any more");
    }
    aiocad::plan::setDimension(*d->impl, dims[size_t(index)], value, move_from != 0);
  });
}
