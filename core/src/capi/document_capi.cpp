// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: documents (bindings/aiocad_core.h, "document").
#include <string>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "io/aiocad_file.h"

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

void ac_document_abort(ac_document* d) {
  if (d) d->impl->abort();
}

int32_t ac_document_create_entity(ac_document* d, const char* type, const char* name, uint64_t* out_id) {
  if (!type || !out_id) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return withDoc(d, [&] { *out_id = d->impl->create(type, str(name)); });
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
  return withDoc(d, [&] { aiocad::io::saveFile(*d->impl, path); });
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
    b->data = aiocad::io::serialize(snap);
    *out_save_token = snap.seq;
    *out = b.release();
  });
}

void ac_document_mark_saved(ac_document* d, uint64_t save_token) {
  if (d) d->impl->markSavedAt(save_token);
}

}  // extern "C"
