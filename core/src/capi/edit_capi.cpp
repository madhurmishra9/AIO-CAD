// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI for 2D edits (document/edit.h).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/edit.h"
#include "document/unused.h"
#include "plan/clipboard.h"
#include "plan/outline.h"
#include "error.h"
#include "draw2d/patterns.h"

namespace doc = aiocad::doc;
using aiocad::capi::fail;
using aiocad::capi::guarded;

namespace {

template <typename F>
int32_t withDoc(ac_document* d, F&& f) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded(std::forward<F>(f));
}

std::vector<doc::EntityId> idsOf(const uint64_t* ids, size_t count) {
  return ids ? std::vector<doc::EntityId>(ids, ids + count) : std::vector<doc::EntityId>{};
}

void writeIds(const std::vector<doc::EntityId>& ids, uint64_t* out, size_t capacity, size_t* out_count) {
  if (out_count) *out_count = ids.size();
  for (size_t i = 0; out && i < ids.size() && i < capacity; ++i) out[i] = ids[i];
}

}  // namespace

int32_t ac_edit_transform(ac_document* d, const uint64_t* ids, size_t count, double a, double b, double c, double dd,
                          double tx, double ty, int32_t copy, const char* label, uint64_t* out_ids, size_t capacity,
                          size_t* out_count) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    const auto out = doc::edit::transform(*d->impl, idsOf(ids, count), aiocad::geom2d::Affine{a, b, c, dd, tx, ty},
                                          copy != 0, label && *label ? label : (copy ? "Copy" : "Transform"));
    writeIds(out, out_ids, capacity, out_count);
  });
}

int32_t ac_edit_trim(ac_document* d, uint64_t target, const uint64_t* cutters, size_t count, double px, double py,
                     uint64_t* out_ids, size_t capacity, size_t* out_count) {
  if (!cutters && count) return fail(AC_ERR_INVALID_ARGUMENT, "cutters is null");
  return withDoc(d, [&] {
    writeIds(doc::edit::trim(*d->impl, target, idsOf(cutters, count), {px, py}), out_ids, capacity, out_count);
  });
}

int32_t ac_edit_extend(ac_document* d, uint64_t target, const uint64_t* boundaries, size_t count, double px, double py,
                       int32_t* out_extended) {
  if (!boundaries && count) return fail(AC_ERR_INVALID_ARGUMENT, "boundaries is null");
  return withDoc(d, [&] {
    const bool done = doc::edit::extend(*d->impl, target, idsOf(boundaries, count), {px, py});
    if (out_extended) *out_extended = done ? 1 : 0;
  });
}

int32_t ac_edit_offset(ac_document* d, uint64_t source, double distance, double sx, double sy, uint64_t* out_id) {
  return withDoc(d, [&] {
    const auto id = doc::edit::offset(*d->impl, source, distance, {sx, sy});
    if (out_id) *out_id = id;
  });
}

int32_t ac_edit_fillet(ac_document* d, uint64_t a, double ax, double ay, uint64_t b, double bx, double by,
                       double radius, uint64_t* out_arc) {
  return withDoc(d, [&] {
    const auto id = doc::edit::fillet(*d->impl, a, {ax, ay}, b, {bx, by}, radius);
    if (out_arc) *out_arc = id;
  });
}

int32_t ac_edit_fillet_all(ac_document* d, uint64_t polyline, double radius, size_t* out_rounded, size_t* out_left) {
  return withDoc(d, [&] {
    const auto [rounded, left] = doc::edit::filletAll(*d->impl, polyline, radius);
    if (out_rounded) *out_rounded = rounded;
    if (out_left) *out_left = left;
  });
}

int32_t ac_edit_chamfer(ac_document* d, uint64_t a, double ax, double ay, uint64_t b, double bx, double by, double da,
                        double db, uint64_t* out_line) {
  return withDoc(d, [&] {
    const auto id = doc::edit::chamfer(*d->impl, a, {ax, ay}, b, {bx, by}, da, db);
    if (out_line) *out_line = id;
  });
}

int32_t ac_edit_chamfer_all(ac_document* d, uint64_t polyline, double da, double db, size_t* out_cut, size_t* out_left) {
  return withDoc(d, [&] {
    const auto [cut, left] = doc::edit::chamferAll(*d->impl, polyline, da, db);
    if (out_cut) *out_cut = cut;
    if (out_left) *out_left = left;
  });
}

int32_t ac_edit_break(ac_document* d, uint64_t target, double ax, double ay, double bx, double by, uint64_t* out_ids,
                      size_t capacity, size_t* out_count) {
  return withDoc(d, [&] { writeIds(doc::edit::breakAt(*d->impl, target, {ax, ay}, {bx, by}), out_ids, capacity, out_count); });
}

int32_t ac_edit_join(ac_document* d, const uint64_t* ids, size_t count, uint64_t* out_ids, size_t capacity,
                     size_t* out_count, size_t* out_left) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    const auto joined = doc::edit::join(*d->impl, idsOf(ids, count));
    writeIds(joined.objects, out_ids, capacity, out_count);
    if (out_left) *out_left = joined.left;
  });
}

int32_t ac_edit_array(ac_document* d, const uint64_t* ids, size_t count, const double* maps, size_t map_count,
                      const char* label, uint64_t* out_ids, size_t capacity, size_t* out_count) {
  if ((!ids && count) || (!maps && map_count)) return fail(AC_ERR_INVALID_ARGUMENT, "ids or maps is null");
  if (map_count > doc::edit::kMaxCopies) return fail(AC_ERR_INVALID_ARGUMENT, "too many copies at once");
  return withDoc(d, [&] {
    std::vector<aiocad::geom2d::Affine> all;
    for (const double* m = maps; all.size() < map_count; m += 6) all.push_back({m[0], m[1], m[2], m[3], m[4], m[5]});
    writeIds(doc::edit::array(*d->impl, idsOf(ids, count), all, label && *label ? label : "Array"), out_ids, capacity, out_count);
  });
}

int32_t ac_edit_match(ac_document* d, uint64_t source, const uint64_t* targets, size_t count, size_t* out_changed) {
  if (!targets && count) return fail(AC_ERR_INVALID_ARGUMENT, "targets is null");
  return withDoc(d, [&] {
    const size_t n = doc::edit::match(*d->impl, source, idsOf(targets, count));
    if (out_changed) *out_changed = n;
  });
}

int32_t ac_edit_explode(ac_document* d, const uint64_t* ids, size_t count, uint64_t* out_ids, size_t capacity,
                        size_t* out_count) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] { writeIds(doc::edit::explode(*d->impl, idsOf(ids, count)), out_ids, capacity, out_count); });
}

int32_t ac_document_outline(ac_document* d, const uint64_t* ids, size_t count, double* box, double* xy, size_t capacity,
                            size_t* out_count) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    const auto out = aiocad::plan::outlineOf(*d->impl, idsOf(ids, count));
    if (box) {
      const bool none = out.box.empty();
      const double b[] = {out.box.min.x, out.box.min.y, out.box.max.x, out.box.max.y};
      for (int i = 0; i < 4; ++i) box[i] = none ? NAN : b[i];
    }
    size_t n = 0;
    const auto put = [&](double v) {
      if (xy && n < capacity) xy[n] = v;
      ++n;
    };
    for (const auto& s : out.strokes) {
      for (const auto& p : s) put(p.x), put(p.y);
      put(NAN), put(NAN);
    }
    if (out_count) *out_count = n;
  });
}

int32_t ac_clip_copy(ac_document* d, const uint64_t* ids, size_t count, ac_document** out_clip, uint64_t* out_ids,
                     size_t capacity, size_t* out_count, size_t* out_left) {
  if ((!ids && count) || !out_clip) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out_clip = nullptr;
  return withDoc(d, [&] {
    auto copied = aiocad::plan::copyObjects(*d->impl, idsOf(ids, count));
    writeIds(copied.objects, out_ids, capacity, out_count);
    if (out_left) *out_left = copied.left;
    auto clip = new ac_document;
    clip->impl = std::move(copied.clip);
    *out_clip = clip;
  });
}

int32_t ac_clip_paste(ac_document* d, const ac_document* clip, uint64_t space, double dx, double dy, uint64_t* out_ids,
                      size_t capacity, size_t* out_count, size_t* out_left) {
  if (!clip || clip == d) return fail(AC_ERR_INVALID_ARGUMENT, "no clip");
  return withDoc(d, [&] {
    const auto pasted = aiocad::plan::paste(*d->impl, *clip->impl, space, {dx, dy});
    writeIds(pasted.objects, out_ids, capacity, out_count);
    if (out_left) *out_left = pasted.left;
  });
}

int32_t ac_document_unused(ac_document* d, uint64_t* out_ids, size_t capacity, size_t* out_count) {
  return withDoc(d, [&] { writeIds(doc::unused(*d->impl), out_ids, capacity, out_count); });
}

int32_t ac_edit_purge(ac_document* d, const uint64_t* ids, size_t count, size_t* out_count) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    const size_t n = doc::purge(*d->impl, idsOf(ids, count), "Clear out");
    if (out_count) *out_count = n;
  });
}

int32_t ac_edit_insert_vertex(ac_document* d, uint64_t polyline, double x, double y, size_t* out_index) {
  return withDoc(d, [&] {
    const size_t i = doc::edit::insertVertex(*d->impl, polyline, {x, y});
    if (out_index) *out_index = i;
  });
}

int32_t ac_edit_remove_vertex(ac_document* d, uint64_t polyline, size_t index) {
  return withDoc(d, [&] { doc::edit::removeVertex(*d->impl, polyline, index); });
}

namespace {

doc::edit::HatchFill fillOf(const char* pattern, double scale, double angle) {
  if (!std::isfinite(scale) || !(scale > 0) || !std::isfinite(angle)) {
    throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, "the pattern scale must be > 0 and the angle finite");
  }
  return {pattern && *pattern ? pattern : "SOLID", scale, angle};
}

}  // namespace

int32_t ac_edit_hatch_at(ac_document* d, const uint64_t* boundaries, size_t count, double x, double y,
                         double tolerance, const char* pattern, double scale, double angle, uint64_t* out_id) {
  if (!boundaries && count) return fail(AC_ERR_INVALID_ARGUMENT, "boundaries is null");
  return withDoc(d, [&] {
    const auto id = doc::edit::hatchAt(*d->impl, idsOf(boundaries, count), {x, y}, tolerance,
                                       fillOf(pattern, scale, angle));
    if (out_id) *out_id = id;
  });
}

int32_t ac_edit_hatch_objects(ac_document* d, const uint64_t* ids, size_t count, double tolerance,
                              const char* pattern, double scale, double angle, uint64_t* out_id) {
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  return withDoc(d, [&] {
    const auto id = doc::edit::hatchObjects(*d->impl, idsOf(ids, count), tolerance, fillOf(pattern, scale, angle));
    if (out_id) *out_id = id;
  });
}

int32_t ac_hatch_patterns(char* buf, size_t capacity, size_t* out_len) {
  return guarded([&] {
    std::string s;
    for (const auto& p : aiocad::draw2d::hatchPatterns()) {
      char scale[32];
      std::snprintf(scale, sizeof scale, "%g", p.suggestedScale);
      s += p.name + "\t" + scale + "\n";
    }
    aiocad::capi::copyOut(s, buf, capacity, out_len);
  });
}
