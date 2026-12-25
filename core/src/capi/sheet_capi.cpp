// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: drawing sheets (bindings/aiocad_core.h, "sheets").
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/sheets.h"
#include "error.h"
#include "part/engine.h"
#include "sheet/auto_dims.h"
#include "sheet/compose.h"
#include "sheet/drawing.h"

using aiocad::capi::copyOut;
using aiocad::capi::fail;
using aiocad::capi::guarded;
namespace doc = aiocad::doc;
namespace sheet = aiocad::sheet;
using nlohmann::json;

namespace {

// The solids that show, or an assembly's parts, from the last build.
std::optional<sheet::Extents> extentsOf(const ac_document* d, uint64_t assembly = 0) {
  const auto parts = d->partsIfAny();
  if (!parts) return std::nullopt;
  std::optional<sheet::Extents> out;
  if (assembly) {
    const auto shows = [&](doc::EntityId id) {
      const auto e = d->impl->getPending(id);
      return e && std::get<bool>(e->props.at("visible"));
    };
    if (const auto b = aiocad::part::boxOf(*parts->state(), assembly, shows)) out = sheet::Extents{b->min, b->max, assembly};
    return out;
  }
  for (const auto& [id, m] : parts->state()->meshes) {
    const auto e = d->impl->getPending(id);
    if (!m || m->mesh.positions.empty() || !e || !std::get<bool>(e->props.at("visible"))) continue;
    if (!out) {
      out.emplace();
      for (size_t k = 0; k < 3; ++k) out->min[k] = m->mesh.boundsMin[k], out->max[k] = m->mesh.boundsMax[k];
    }
    for (size_t k = 0; k < 3; ++k) {
      out->min[k] = std::min(out->min[k], double(m->mesh.boundsMin[k]));
      out->max[k] = std::max(out->max[k], double(m->mesh.boundsMax[k]));
    }
  }
  return out;
}

// Of what a view shows.
std::optional<sheet::Extents> extentsOfView(const ac_document* d, uint64_t view) {
  const auto e = d->impl->getPending(view);
  return extentsOf(d, e && e->type == "view" ? std::get<doc::Ref>(e->props.at("assembly")).id : 0);
}

json parse(const char* text) {
  json j = json::parse(text ? text : "{}", nullptr, false);
  if (!j.is_object()) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "the options aren't a JSON object");
  return j;
}
template <class T>
T value(const json& j, const char* key, T otherwise) {
  const auto it = j.find(key);
  if (it == j.end() || it->is_null()) return otherwise;
  try {
    return it->get<T>();
  } catch (const json::exception&) {
    throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, std::string("'") + key + "' has the wrong type");
  }
}
void finite(std::initializer_list<double> values) {
  for (double v : values) {
    if (!std::isfinite(v)) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "coordinates must be finite");
  }
}
json boxOf(const aiocad::geom2d::Box2& b) { return b.empty() ? json() : json{b.min.x, b.min.y, b.max.x, b.max.y}; }

template <class F>
int32_t made(ac_document* d, uint64_t* out, F&& f) {
  if (!d || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] { *out = f(); });
}

}  // namespace

int32_t ac_sheet_add(ac_document* d, const char* options, uint64_t* out) {
  return made(d, out, [&] {
    const json j = parse(options);
    sheet::NewSheet s;
    s.name = value<std::string>(j, "name", s.name);
    s.paper = value<std::string>(j, "paper", s.paper);
    s.landscape = value<bool>(j, "landscape", s.landscape);
    s.projection = value<std::string>(j, "projection", s.projection);
    s.title = value<std::string>(j, "title", s.title);
    s.content = value<std::string>(j, "content", s.content);
    s.scale = value<double>(j, "scale", s.scale);
    s.floors = value<std::vector<uint64_t>>(j, "floors", {});
    return sheet::addSheet(*d->impl, s, extentsOf(d, value<uint64_t>(j, "assembly", 0)));
  });
}

int32_t ac_sheet_add_view(ac_document* d, uint64_t id, uint64_t assembly, const char* direction, double x, double y, double scale,
                          uint64_t* out) {
  if (!direction) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return made(d, out, [&] {
    finite({x, y, scale});
    const auto shown = extentsOf(d, assembly);
    if (assembly && !shown) throw aiocad::Error(aiocad::ErrorKind::State, "the assembly has nothing to show");
    return sheet::addPartView(*d->impl, id, direction, {x, y}, scale, shown);
  });
}

int32_t ac_sheet_add_drawing_view(ac_document* d, uint64_t id, double min_x, double min_y, double max_x, double max_y, double x,
                                  double y, double scale, uint64_t floor, uint64_t* out) {
  return made(d, out, [&] {
    finite({min_x, min_y, max_x, max_y, x, y, scale});
    aiocad::geom2d::Box2 window;
    if (min_x < max_x && min_y < max_y) window = {{min_x, min_y}, {max_x, max_y}};
    return sheet::addModelView(*d->impl, id, window, {x, y}, scale, floor);
  });
}

int32_t ac_sheet_project_view(ac_document* d, uint64_t view, double x, double y, uint64_t* out) {
  return made(d, out, [&] {
    finite({x, y});
    return sheet::projectView(*d->impl, view, {x, y}, extentsOfView(d, view));
  });
}

int32_t ac_sheet_section_view(ac_document* d, uint64_t view, double ax, double ay, double bx, double by, double x, double y,
                              uint64_t* out) {
  return made(d, out, [&] {
    finite({ax, ay, bx, by, x, y});
    return sheet::sectionView(*d->impl, view, {ax, ay}, {bx, by}, {x, y}, extentsOfView(d, view));
  });
}

int32_t ac_sheet_auto_dimensions(ac_document* d, uint64_t view, size_t* out_count) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    const auto e = d->impl->get(view);
    if (!e || e->type != "view") throw aiocad::Error(aiocad::ErrorKind::NotFound, "no view #" + std::to_string(view));
    const auto shown = d->parts()->viewsOn({std::get<aiocad::doc::Ref>(e->props.at("owner")).id});
    const auto it = shown->views.find(view);
    if (it == shown->views.end()) throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "that isn't a view of a part");
    const size_t n = sheet::autoDimensions(*d->impl, view, *it->second).size();
    if (out_count) *out_count = n;
  });
}

int32_t ac_sheet_set_title_block(ac_document* d, uint64_t id, const char* title) {
  if (!d || !title) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] { sheet::setTitleBlock(*d->impl, id, title); });
}

int32_t ac_sheet_set_paper(ac_document* d, uint64_t id, const char* paper, int32_t landscape) {
  if (!d || !paper) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] { sheet::setPaper(*d->impl, id, paper, landscape != 0); });
}

int32_t ac_sheet_copy(ac_document* d, uint64_t id, uint64_t* out) {
  return made(d, out, [&] { return sheet::copySheet(*d->impl, id); });
}

int32_t ac_sheet_move(ac_document* d, uint64_t id, uint64_t before) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] { sheet::moveSheet(*d->impl, id, before); });
}

int32_t ac_sheet_view_area(const ac_document* d, uint64_t view, double* out) {
  if (!d || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const auto e = d->impl->getPending(view);
    if (!e || e->type != "view") throw aiocad::Error(aiocad::ErrorKind::NotFound, "no view #" + std::to_string(view));
    const auto b = sheet::areaOf(*e, extentsOfView(d, view));
    out[0] = b.min.x, out[1] = b.min.y, out[2] = b.max.x, out[3] = b.max.y;
  });
}

int32_t ac_sheet_info(const ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    aiocad::draw2d::Scene scene;
    for (const auto& e : d->impl->snapshot()) scene.put(e);
    json sheets = json::array(), titles = json::array(), papers = json::array();
    for (uint64_t id : sheet::sheetsOf(scene)) {
      const doc::Entity& s = *scene.find(id);
      const auto size = doc::sheetSize(s);
      const auto frame = doc::sheetFrame(s);
      uint64_t title = 0;
      for (uint64_t m : scene.members(id)) {
        const doc::Entity* e = scene.find(m);
        if (e->type != "insert") continue;
        const auto at = std::get<doc::Point>(e->props.at("position"));
        if (std::hypot(at.x - frame.max.x, at.y - frame.min.y) < 1e-6) title = m;
      }
      sheets.push_back({{"id", id}, {"name", s.name}, {"width", size.x}, {"height", size.y}, {"frame", boxOf(frame)},
                        {"title", title}, {"texts", sheet::textsOf(scene, id)}});
    }
    for (const auto& t : sheet::titleBlocks()) titles.push_back(t);
    for (const auto& p : doc::paperNames()) papers.push_back(p);
    const json j = {{"sheets", std::move(sheets)}, {"title_blocks", std::move(titles)}, {"papers", std::move(papers)},
                    {"scales", sheet::standardScales()}};
    copyOut(j.dump(-1, ' ', false, json::error_handler_t::replace), buf, capacity, out_len);
  });
}

int32_t ac_sheet_fields(const ac_document* d, uint64_t insert, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const auto e = d->impl->getPending(insert);
    if (!e || e->type != "insert") throw aiocad::Error(aiocad::ErrorKind::NotFound, "no insert #" + std::to_string(insert));
    const uint64_t block = std::get<doc::Ref>(e->props.at("block")).id;
    const auto& values = std::get<doc::Strings>(e->props.at("fields"));
    json out = json::array();
    for (uint64_t id : d->impl->list("field")) {
      const auto f = d->impl->getPending(id);
      if (!f || std::get<doc::Ref>(f->props.at("owner")).id != block) continue;
      const std::string& tag = std::get<std::string>(f->props.at("tag"));
      const std::string& own = std::get<std::string>(f->props.at("text"));
      std::string text = own;
      for (size_t k = 0; k + 1 < values.size(); k += 2) {
        if (values[k] == tag) text = values[k + 1];
      }
      out.push_back({{"tag", tag}, {"prompt", std::get<std::string>(f->props.at("prompt"))}, {"default", own}, {"text", text}});
    }
    copyOut(out.dump(-1, ' ', false, json::error_handler_t::replace), buf, capacity, out_len);
  });
}
