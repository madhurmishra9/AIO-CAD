// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: documents (bindings/aiocad_core.h, "document").
#include <nlohmann/json.hpp>

#include <string>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/anchors.h"
#include "document/infer.h"
#include "document/shapes.h"
#include "document/suggest.h"
#include "draw2d/text.h"
#include "draw2d/dimension.h"
#include "expr/expr.h"
#include "io/aiocad_file.h"
#include "media/picture.h"
#include "part/engine.h"
#include "sheet/attach.h"

using aiocad::Error;
using aiocad::ErrorKind;
using aiocad::capi::copyOut;
using aiocad::capi::fail;
using aiocad::capi::guarded;
namespace doc = aiocad::doc;

namespace {

std::string str(const char* s) { return s ? std::string(s) : std::string(); }

// The editor's view: pending state inside a transaction, committed state otherwise.
doc::Entity entity(const ac_document* d, uint64_t id) {
  auto e = d->impl->getPending(id);
  if (!e) throw Error(ErrorKind::NotFound, "no entity #" + std::to_string(id));
  return *e;
}

const doc::Value& value(const doc::Entity& e, const char* prop, doc::ValueKind want) {
  if (!prop) throw Error(ErrorKind::InvalidArgument, "prop is null");
  auto it = e.props.find(std::string_view(prop));
  if (it == e.props.end()) throw Error(ErrorKind::NotFound, e.type + " has no property '" + prop + "'");
  if (doc::kindOf(it->second) != want) {
    throw Error(ErrorKind::InvalidArgument, std::string("property '") + prop + "' is a " +
                                                doc::kindName(doc::kindOf(it->second)));
  }
  return it->second;
}

template <typename F>
int32_t withDoc(const ac_document* d, F&& f) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded(std::forward<F>(f));
}

template <typename T>
int32_t setValue(ac_document* d, uint64_t id, const char* prop, T v) {
  return withDoc(d, [&] {
    if (!prop) throw Error(ErrorKind::InvalidArgument, "prop is null");
    d->impl->set(id, prop, doc::Value(std::move(v)));
  });
}

void adopt(std::unique_ptr<doc::Document> loaded, ac_document** out) {
  auto h = std::make_unique<ac_document>();
  h->impl = std::shared_ptr<doc::Document>(std::move(loaded));
  *out = h.release();
}

}  // namespace

extern "C" {

int32_t ac_document_create(ac_document** out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    auto d = new ac_document;
    d->impl = std::make_shared<doc::Document>();
    *out = d;
  });
}

void ac_document_destroy(ac_document* d) { delete d; }

uint64_t ac_document_revision(const ac_document* d) { return d ? d->impl->revision() : 0; }

int32_t ac_document_is_dirty(const ac_document* d) { return d && d->impl->dirty() ? 1 : 0; }

void ac_document_set_dirty(ac_document* d, int32_t dirty) {
  if (!d) return;
  if (dirty) {
    d->impl->markDirty();
  } else {
    d->impl->markSaved();
  }
}

int32_t ac_document_begin(ac_document* d, const char* label) {
  return withDoc(d, [&] { d->impl->begin(str(label)); });
}

int32_t ac_document_commit(ac_document* d) {
  return withDoc(d, [&] { d->impl->commit(); });
}

int32_t ac_document_strict_rules(ac_document* d) {
  return withDoc(d, [&] { d->impl->strictRules(); });
}

int32_t ac_document_suggest_rules(const ac_document* d, const uint64_t* ids, size_t count, char* buf, size_t capacity,
                                  size_t* out_len) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    std::string text;
    for (const auto& s : doc::suggestRules(*d->impl, std::vector<doc::EntityId>(ids, ids + count))) {
      text += s.kind;
      for (const auto& as : s.each) text += "\t" + doc::anchorsText(as);
      text += "\n";
    }
    copyOut(text, buf, capacity, out_len);
  });
}

int32_t ac_document_add_fitting_rules(ac_document* d, const char* rules, size_t* out_added) {
  if (!rules) return fail(AC_ERR_INVALID_ARGUMENT, "rules is null");
  return withDoc(d, [&] {
    const std::vector<doc::NewRule> fit = doc::fittingRules(d->impl->pendingView(), doc::parseRules(rules), 1e-6);
    for (const doc::NewRule& r : fit) {
      const doc::EntityId id = d->impl->create("constraint");
      d->impl->set(id, "kind", r.kind);
      d->impl->set(id, "anchors", r.anchors);
    }
    if (out_added) *out_added = fit.size();
  });
}

int32_t ac_document_nearest_part(const ac_document* d, uint64_t id, double x, double y, int32_t curve, char* buf,
                                 size_t capacity, size_t* out_len) {
  return withDoc(d, [&] { copyOut(doc::nearestPart(*d->impl, id, {x, y}, curve != 0), buf, capacity, out_len); });
}

int32_t ac_document_is_constrained(const ac_document* d, uint64_t id) {
  return d && d->impl->constrained(id) ? 1 : 0;
}

int32_t ac_document_hatch_state(const ac_document* d, uint64_t id) {
  return d ? int32_t(d->impl->hatchState(id)) : 0;
}

int32_t ac_document_anchor_point(const ac_document* d, uint64_t id, const char* part, double* out_x, double* out_y) {
  if (!part || !out_x || !out_y) return fail(AC_ERR_INVALID_ARGUMENT, "part, out_x or out_y is null");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    const auto parsed = doc::parsePart(part);
    const auto p = parsed && doc::anchorable(e) ? doc::anchorPoint(e, *parsed) : std::nullopt;
    if (!p) throw Error(ErrorKind::InvalidArgument, "that isn't a point of the object");
    *out_x = p->x;
    *out_y = p->y;
  });
}

int32_t ac_document_lost_rules(const ac_document* d, size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] { *out_count = d->impl->lostRules(); });
}

int32_t ac_document_conflicts(const ac_document* d, uint64_t* ids, size_t capacity, size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    const auto all = d->impl->ruleErrors();
    *out_count = all.size();
    for (size_t i = 0; ids && i < all.size() && i < capacity; ++i) ids[i] = all[i];
  });
}

void ac_document_abort(ac_document* d) {
  if (d) d->impl->abort();
}

int32_t ac_document_create_entity(ac_document* d, const char* type, const char* name, uint64_t* out_id) {
  if (!type || !out_id) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { *out_id = d->impl->create(type, str(name)); });
}

int32_t ac_document_add_picture(ac_document* d, const uint8_t* bytes, size_t size, char* id_buf, size_t capacity, int32_t* out_width,
                                int32_t* out_height) {
  if (!bytes || !id_buf || capacity < 65) return fail(AC_ERR_INVALID_ARGUMENT, "null argument, or no room for the name");
  return withDoc(d, [&] {
    if (size > aiocad::media::kMaxPictureBytes) throw aiocad::Error(aiocad::ErrorKind::Format, "the picture is too large: at most 32 MB");
    const auto p = aiocad::media::readPicture({bytes, bytes + size});
    copyOut(d->impl->addPicture(p), id_buf, capacity, nullptr);
    if (out_width) *out_width = p->width;
    if (out_height) *out_height = p->height;
  });
}

int32_t ac_document_add_font(ac_document* d, const uint8_t* bytes, size_t size, const char* file_name, uint64_t* out_id) {
  if (!bytes || !out_id) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    if (size > aiocad::draw2d::kMaxFontBytes) throw aiocad::Error(aiocad::ErrorKind::Format, "the font is too large: at most 32 MB");
    *out_id = aiocad::draw2d::addFont(*d->impl, {reinterpret_cast<const char*>(bytes), size}, file_name ? file_name : "");
  });
}

int32_t ac_document_picture_size(const ac_document* d, const char* id, int32_t* out_width, int32_t* out_height) {
  if (!d || !id) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const auto p = d->impl->picture(id);
    if (!p) throw aiocad::Error(aiocad::ErrorKind::NotFound, "the picture isn't in this file");
    if (out_width) *out_width = p->width;
    if (out_height) *out_height = p->height;
  });
}

int32_t ac_document_remove_entity(ac_document* d, uint64_t id) {
  return withDoc(d, [&] { d->impl->remove(id); });
}

int32_t ac_document_rename_entity(ac_document* d, uint64_t id, const char* name) {
  return withDoc(d, [&] { d->impl->rename(id, str(name)); });
}

int32_t ac_document_set_number(ac_document* d, uint64_t id, const char* prop, double value) {
  return setValue(d, id, prop, value);
}
int32_t ac_document_set_int(ac_document* d, uint64_t id, const char* prop, int64_t value) {
  return setValue(d, id, prop, value);
}
int32_t ac_document_set_bool(ac_document* d, uint64_t id, const char* prop, int32_t value) {
  return setValue(d, id, prop, value != 0);
}
int32_t ac_document_set_string(ac_document* d, uint64_t id, const char* prop, const char* value) {
  if (!value) return fail(AC_ERR_INVALID_ARGUMENT, "value is null");
  return setValue(d, id, prop, std::string(value));
}
int32_t ac_document_set_colour(ac_document* d, uint64_t id, const char* prop, uint32_t rgba) {
  return setValue(d, id, prop, doc::Colour{rgba});
}
int32_t ac_document_set_ref(ac_document* d, uint64_t id, const char* prop, uint64_t target) {
  return setValue(d, id, prop, doc::Ref{target});
}

int32_t ac_document_list_in(const ac_document* d, const char* type, uint64_t space, uint64_t* ids, size_t capacity,
                            size_t* out_count) {
  if (!type || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    const auto all = d->impl->listIn(type, space);
    *out_count = all.size();
    for (size_t i = 0; ids && i < all.size() && i < capacity; ++i) ids[i] = all[i];
  });
}

int32_t ac_document_list(const ac_document* d, const char* type, uint64_t* ids, size_t capacity, size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    const auto all = d->impl->list(type ? std::string_view(type) : std::string_view());
    *out_count = all.size();
    for (size_t i = 0; ids && i < all.size() && i < capacity; ++i) ids[i] = all[i];
  });
}

int32_t ac_document_exists(const ac_document* d, uint64_t id) {
  return d && d->impl->getPending(id).has_value() ? 1 : 0;
}

int32_t ac_document_entity_type(const ac_document* d, uint64_t id, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] { copyOut(entity(d, id).type, buf, capacity, out_len); });
}

int32_t ac_document_entity_name(const ac_document* d, uint64_t id, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] { copyOut(entity(d, id).name, buf, capacity, out_len); });
}

int32_t ac_dimension_text(const ac_document* d, uint64_t id, char* buf, size_t capacity, size_t* out_len,
                          double* out_value) {
  return withDoc(d, [&] {
    doc::Entity e = entity(d, id);
    if (e.type != "dimension") throw Error(ErrorKind::InvalidArgument, "not a dimension");
    if (!std::get<doc::Shapes>(e.props.at("shapes")).empty()) {  // on a part: as that is now
      const auto part = d->parts()->state();
      const auto on = part->views ? part->views->targets.find(id) : decltype(part->views->targets.end()){};
      if (part->views && on != part->views->targets.end()) {
        if (auto p = aiocad::sheet::attachedPoints(e, on->second)) e.props["points"] = std::move(*p);
      }
    }
    const std::optional<doc::Entity> settings = d->impl->get(doc::kDocumentEntity);
    const std::optional<doc::Entity> own = d->impl->get(std::get<doc::Ref>(e.props.at("style")).id);
    const aiocad::draw2d::DimStyle style = aiocad::draw2d::dimStyleOf(
        e, aiocad::draw2d::DimStyle::of(settings ? &*settings : nullptr), [&](uint64_t) { return own ? &*own : nullptr; });
    copyOut(aiocad::draw2d::dimensionText(e, style), buf, capacity, out_len);
    if (out_value) *out_value = aiocad::draw2d::dimensionValue(e);
  });
}

int32_t ac_document_get_kind(const ac_document* d, uint64_t id, const char* prop, int32_t* out_kind) {
  if (!prop || !out_kind) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    auto it = e.props.find(std::string_view(prop));
    if (it == e.props.end()) throw Error(ErrorKind::NotFound, e.type + " has no property '" + prop + "'");
    *out_kind = static_cast<int32_t>(doc::kindOf(it->second));
  });
}

int32_t ac_document_get_number(const ac_document* d, uint64_t id, const char* prop, double* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] { *out = std::get<double>(value(entity(d, id), prop, doc::ValueKind::Number)); });
}
int32_t ac_document_get_int(const ac_document* d, uint64_t id, const char* prop, int64_t* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] { *out = std::get<int64_t>(value(entity(d, id), prop, doc::ValueKind::Int)); });
}
int32_t ac_document_get_bool(const ac_document* d, uint64_t id, const char* prop, int32_t* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] { *out = std::get<bool>(value(entity(d, id), prop, doc::ValueKind::Bool)) ? 1 : 0; });
}
int32_t ac_document_get_string(const ac_document* d, uint64_t id, const char* prop, char* buf, size_t capacity,
                               size_t* out_len) {
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    copyOut(std::get<std::string>(value(e, prop, doc::ValueKind::String)), buf, capacity, out_len);
  });
}
int32_t ac_document_get_colour(const ac_document* d, uint64_t id, const char* prop, uint32_t* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] { *out = std::get<doc::Colour>(value(entity(d, id), prop, doc::ValueKind::Colour)).rgba; });
}
int32_t ac_document_get_ref(const ac_document* d, uint64_t id, const char* prop, uint64_t* out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] { *out = std::get<doc::Ref>(value(entity(d, id), prop, doc::ValueKind::Ref)).id; });
}

int32_t ac_document_set_point(ac_document* d, uint64_t id, const char* prop, double x, double y) {
  return setValue(d, id, prop, doc::Point{x, y});
}
int32_t ac_document_get_point(const ac_document* d, uint64_t id, const char* prop, double* x, double* y) {
  if (!x || !y) return fail(AC_ERR_INVALID_ARGUMENT, "out is null");
  return withDoc(d, [&] {
    const doc::Point p = std::get<doc::Point>(value(entity(d, id), prop, doc::ValueKind::Point));
    *x = p.x;
    *y = p.y;
  });
}
int32_t ac_document_set_points(ac_document* d, uint64_t id, const char* prop, const double* xyw, size_t count) {
  if (!xyw && count) return fail(AC_ERR_INVALID_ARGUMENT, "xyw is null");
  if (count > doc::kMaxListItems) return fail(AC_ERR_INVALID_ARGUMENT, "too many points");
  doc::Points pts(count);
  for (size_t i = 0; i < count; ++i) pts[i] = {xyw[3 * i], xyw[3 * i + 1], xyw[3 * i + 2]};
  return setValue(d, id, prop, std::move(pts));
}
int32_t ac_document_get_points(const ac_document* d, uint64_t id, const char* prop, double* xyw, size_t capacity,
                               size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    const auto& pts = std::get<doc::Points>(value(e, prop, doc::ValueKind::Points));
    *out_count = pts.size();
    for (size_t i = 0; xyw && i < pts.size() && i < capacity; ++i) {
      xyw[3 * i] = pts[i].x;
      xyw[3 * i + 1] = pts[i].y;
      xyw[3 * i + 2] = pts[i].w;
    }
  });
}
int32_t ac_document_set_numbers(ac_document* d, uint64_t id, const char* prop, const double* values, size_t count) {
  if (!values && count) return fail(AC_ERR_INVALID_ARGUMENT, "values is null");
  if (count > doc::kMaxListItems) return fail(AC_ERR_INVALID_ARGUMENT, "too many values");
  return setValue(d, id, prop, doc::Numbers(values, values + count));
}
int32_t ac_document_get_numbers(const ac_document* d, uint64_t id, const char* prop, double* values, size_t capacity,
                                size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    const auto& xs = std::get<doc::Numbers>(value(e, prop, doc::ValueKind::Numbers));
    *out_count = xs.size();
    for (size_t i = 0; values && i < xs.size() && i < capacity; ++i) values[i] = xs[i];
  });
}

int32_t ac_document_set_anchors(ac_document* d, uint64_t id, const char* prop, const char* anchors) {
  if (!prop || !anchors) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { d->impl->set(id, prop, doc::parseAnchors(anchors)); });
}
int32_t ac_document_get_anchors(const ac_document* d, uint64_t id, const char* prop, char* buf, size_t capacity,
                                size_t* out_len) {
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    copyOut(doc::anchorsText(std::get<doc::Anchors>(value(e, prop, doc::ValueKind::Anchors))), buf, capacity, out_len);
  });
}

int32_t ac_document_set_shapes(ac_document* d, uint64_t id, const char* prop, const char* json) {
  if (!prop || !json) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { d->impl->set(id, prop, doc::parseShapes(json)); });
}
int32_t ac_document_get_shapes(const ac_document* d, uint64_t id, const char* prop, char* buf, size_t capacity,
                               size_t* out_len) {
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    copyOut(doc::shapesText(std::get<doc::Shapes>(value(e, prop, doc::ValueKind::Shapes))), buf, capacity, out_len);
  });
}

int32_t ac_document_set_strings(ac_document* d, uint64_t id, const char* prop, const char* json) {
  if (!prop || !json) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    const auto j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_array()) throw Error(ErrorKind::InvalidArgument, "texts must be a JSON list");
    doc::Strings out;
    for (const auto& s : j) {
      if (!s.is_string()) throw Error(ErrorKind::InvalidArgument, "texts must be a JSON list of strings");
      out.push_back(s.get<std::string>());
    }
    d->impl->set(id, prop, std::move(out));
  });
}
int32_t ac_document_get_strings(const ac_document* d, uint64_t id, const char* prop, char* buf, size_t capacity,
                                size_t* out_len) {
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    const nlohmann::json j = std::get<doc::Strings>(value(e, prop, doc::ValueKind::Strings));
    copyOut(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), buf, capacity, out_len);
  });
}
int32_t ac_document_set_refs(ac_document* d, uint64_t id, const char* prop, const uint64_t* ids, size_t count) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  if (count > doc::kMaxListItems) return fail(AC_ERR_INVALID_ARGUMENT, "too many ids");
  return setValue(d, id, prop, doc::Refs(ids, ids + count));
}
int32_t ac_document_get_refs(const ac_document* d, uint64_t id, const char* prop, uint64_t* ids, size_t capacity,
                             size_t* out_count) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    const auto& r = std::get<doc::Refs>(value(e, prop, doc::ValueKind::Refs));
    *out_count = r.size();
    for (size_t i = 0; ids && i < r.size() && i < capacity; ++i) ids[i] = r[i];
  });
}

int32_t ac_document_set_expression(ac_document* d, uint64_t id, const char* prop, const char* text) {
  if (!prop || !text) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { d->impl->setExpression(id, prop, text); });
}
int32_t ac_document_get_expression(const ac_document* d, uint64_t id, const char* prop, char* buf, size_t capacity,
                                   size_t* out_len) {
  if (!prop) return fail(AC_ERR_INVALID_ARGUMENT, "prop is null");
  return withDoc(d, [&] {
    const doc::Entity e = entity(d, id);
    (void)value(e, prop, doc::ValueKind::Number);  // NotFound / wrong kind as for the getters
    auto it = e.exprs.find(std::string_view(prop));
    copyOut(it == e.exprs.end() ? std::string() : it->second, buf, capacity, out_len);
  });
}

int32_t ac_expr_eval(const ac_document* d, const char* text, int32_t expect, double* out_value, int32_t* out_length,
                     int32_t* out_angle, int32_t* out_pos) {
  if (out_pos) *out_pos = -1;
  if (!text || !out_value) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (expect < AC_EXPECT_ANY || expect > AC_EXPECT_ANGLE) return fail(AC_ERR_INVALID_ARGUMENT, "bad expect");
  return guarded([&] {
    aiocad::expr::Context ctx;
    if (d) {
      const auto settings = d->impl->get(doc::kDocumentEntity);
      ctx.lengthUnit = aiocad::expr::lengthUnitOf(std::get<std::string>(settings->props.at("units")));
      ctx.variable = [d](std::string_view name) -> std::optional<aiocad::expr::Quantity> {
        for (doc::EntityId id : d->impl->list("variable")) {
          const auto v = d->impl->get(id);
          if (v && v->name == name) {
            return aiocad::expr::Quantity{std::get<double>(v->props.at("value")),
                                          static_cast<int>(std::get<int64_t>(v->props.at("length"))),
                                          static_cast<int>(std::get<int64_t>(v->props.at("angle")))};
          }
        }
        return std::nullopt;
      };
    }
    try {
      aiocad::expr::Quantity q = aiocad::expr::evaluate(text, ctx);
      if (expect != AC_EXPECT_ANY) {
        const auto e = expect == AC_EXPECT_NUMBER   ? aiocad::expr::Expect::Number
                       : expect == AC_EXPECT_LENGTH ? aiocad::expr::Expect::Length
                                                    : aiocad::expr::Expect::Angle;
        q = {aiocad::expr::evaluateFor(text, e, ctx), expect == AC_EXPECT_LENGTH ? 1 : 0,
             expect == AC_EXPECT_ANGLE ? 1 : 0};
      }
      *out_value = q.value;
      if (out_length) *out_length = q.length;
      if (out_angle) *out_angle = q.angle;
    } catch (const aiocad::expr::ExprError& e) {
      if (out_pos) *out_pos = static_cast<int32_t>(e.position());
      throw;
    }
  });
}

int32_t ac_expr_valid_variable_name(const char* name) {
  return name && aiocad::expr::validVariableName(name) ? 1 : 0;
}

int32_t ac_document_can_undo(const ac_document* d) { return d && d->impl->canUndo() ? 1 : 0; }
int32_t ac_document_can_redo(const ac_document* d) { return d && d->impl->canRedo() ? 1 : 0; }

int32_t ac_document_undo_label(const ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] { copyOut(d->impl->undoLabel(), buf, capacity, out_len); });
}
int32_t ac_document_redo_label(const ac_document* d, char* buf, size_t capacity, size_t* out_len) {
  return withDoc(d, [&] { copyOut(d->impl->redoLabel(), buf, capacity, out_len); });
}
int32_t ac_document_undo(ac_document* d) {
  return withDoc(d, [&] { d->impl->undo(); });
}
uint64_t ac_document_last_edit(const ac_document* d) { return d ? d->impl->lastEdit() : 0; }
int32_t ac_document_continue_edit(ac_document* d, uint64_t edit) {
  return withDoc(d, [&] { d->impl->continueEdit(edit); });
}
int32_t ac_document_discard_edit(ac_document* d, uint64_t edit) {
  return withDoc(d, [&] { d->impl->discardEdit(edit); });
}
int32_t ac_document_redo(ac_document* d) {
  return withDoc(d, [&] { d->impl->redo(); });
}

int32_t ac_document_add_listener(ac_document* d, ac_document_callback cb, void* user_data, uint64_t* out_token) {
  if (!cb || !out_token) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] {
    *out_token = d->impl->addListener([cb, user_data](uint64_t rev, const std::vector<doc::EntityId>&) {
      cb(user_data, rev);
    });
  });
}

void ac_document_remove_listener(ac_document* d, uint64_t token) {
  if (d) d->impl->removeListener(token);
}

int32_t ac_document_changed_since(const ac_document* d, uint64_t revision, uint64_t* ids, size_t capacity,
                                  size_t* out_count, int32_t* out_complete) {
  if (!out_count) return fail(AC_ERR_INVALID_ARGUMENT, "out_count is null");
  return withDoc(d, [&] {
    bool complete = false;
    const auto changed = d->impl->changedSince(revision, &complete);
    *out_count = changed.size();
    if (out_complete) *out_complete = complete ? 1 : 0;
    for (size_t i = 0; ids && i < changed.size() && i < capacity; ++i) ids[i] = changed[i];
  });
}

// ---------------------------------------------------------------- files

int32_t ac_file_schema_version(void) { return aiocad::io::kSchemaVersion; }

int32_t ac_document_save(ac_document* d, const char* path) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return withDoc(d, [&] {
    aiocad::io::saveFile(*d->impl, path, nullptr, thumbnailSolids(d->partsIfAny(), d->impl->snapshot()));
  });
}

int32_t ac_document_load(const char* path, ac_document** out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return guarded([&] { adopt(aiocad::io::loadFile(path), out); });
}

int32_t ac_document_load_bytes(const uint8_t* data, size_t size, ac_document** out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  if (!data && size) return fail(AC_ERR_INVALID_ARGUMENT, "null data");
  return guarded([&] { adopt(aiocad::io::deserialize(data, size), out); });
}

const uint8_t* ac_bytes_data(const ac_bytes* b) { return b ? b->data.data() : nullptr; }
size_t ac_bytes_size(const ac_bytes* b) { return b ? b->data.size() : 0; }
void ac_bytes_destroy(ac_bytes* b) { delete b; }

int32_t ac_document_serialize(ac_document* d, ac_bytes** out, uint64_t* out_save_token) {
  if (!out || !out_save_token) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  *out_save_token = 0;
  return withDoc(d, [&] {
    const doc::SaveSnapshot snap = d->impl->snapshotForSave();
    auto b = std::make_unique<ac_bytes>();
    b->data = aiocad::io::serialize(snap, nullptr, thumbnailSolids(d->partsIfAny(), snap.entities));
    *out_save_token = snap.seq;
    *out = b.release();
  });
}

void ac_document_mark_saved(ac_document* d, uint64_t save_token) {
  if (d) d->impl->markSavedAt(save_token);
}

}  // extern "C"
