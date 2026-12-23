// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: background jobs (bindings/aiocad_core.h, "jobs"; ADR-009).
#include <chrono>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/infer.h"
#include "io/aiocad_file.h"
#include "io/dxf.h"
#include "io/pdf.h"
#include "io/thumbnail.h"
#include "jobs/job.h"

using aiocad::Progress;
using aiocad::capi::copyOut;
using aiocad::capi::fail;
using aiocad::capi::guarded;
using aiocad::capi::statusOf;
namespace doc = aiocad::doc;
namespace io = aiocad::io;
namespace jobs = aiocad::jobs;

namespace {

// Starts `work` (which fills the state, or throws) as a job.
template <typename W>
int32_t startJob(W work, ac_job_callback cb, void* user, ac_job** out) {
  if (!out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    auto state = std::make_shared<ac_job_state>();
    auto handle = std::make_unique<ac_job>();
    handle->state = state;
    handle->job = jobs::Job::start([state, work = std::move(work)](Progress& p) { work(*state, p); },
                                   [cb, user](jobs::Job& j) {
                                     std::string message;
                                     const int32_t status = statusOf(j.error(), message);
                                     if (cb) cb(user, status);
                                   });
    *out = handle.release();
  });
}

// Final status of a finished job.
int32_t finalStatus(const ac_job* j, std::string* message = nullptr) {
  std::string m;
  const int32_t status = statusOf(j->job->error(), m);
  if (message) *message = std::move(m);
  return status;
}

}  // namespace

extern "C" {

int32_t ac_job_save(ac_document* d, const char* path, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [docRef = d->impl, p = std::string(path)](ac_job_state&, Progress& progress) {
        io::saveFile(*docRef, p, &progress);
      },
      cb, user, out);
}

int32_t ac_job_load(const char* path, ac_job_callback cb, void* user, ac_job** out) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [p = std::string(path)](ac_job_state& s, Progress& progress) {
        s.document = io::loadFile(p, {}, &progress);
      },
      cb, user, out);
}

int32_t ac_job_load_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user, ac_job** out) {
  if (!data && size) return fail(AC_ERR_INVALID_ARGUMENT, "null data");
  std::vector<uint8_t> copy;
  const int32_t st = guarded([&] { copy.assign(data, data + size); });
  if (st != AC_OK) return st;
  return startJob(
      [bytes = std::move(copy)](ac_job_state& s, Progress& progress) {
        s.document = io::deserialize(bytes.data(), bytes.size(), {}, &progress);
      },
      cb, user, out);
}

int32_t ac_job_commit(ac_document* d, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return startJob(
      [docRef = d->impl](ac_job_state&, Progress& progress) {
        docRef->commit([&] { return progress.cancelled(); });
      },
      cb, user, out);
}

int32_t ac_job_rule_state(ac_document* d, uint64_t sketch, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return startJob(
      [docRef = d->impl, rules = d->rules, sketch](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        s.report = doc::toJson(rules->analyse(*docRef, [&] { return progress.cancelled(); }, sketch));
      },
      cb, user, out);
}

int32_t ac_job_infer_rules(ac_document* d, const uint64_t* ids, size_t count, double distance, double angle,
                           const char* skip, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!ids && count) return fail(AC_ERR_INVALID_ARGUMENT, "ids is null");
  doc::InferOptions options;
  std::vector<doc::EntityId> list;
  const int32_t st = guarded([&] {
    list.assign(ids, ids + count);
    options.distance = distance;
    options.angle = angle;
    std::istringstream words(skip ? skip : "");
    for (std::string w; words >> w;) options.skip.insert(w);
  });
  if (st != AC_OK) return st;
  return startJob(
      [docRef = d->impl, list = std::move(list), options = std::move(options)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        s.report = doc::rulesText(doc::inferRules(*docRef, list, options, [&] { return progress.cancelled(); }));
      },
      cb, user, out);
}

int32_t ac_job_serialize(ac_document* d, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return startJob(
      [docRef = d->impl](ac_job_state& s, Progress& progress) {
        const doc::SaveSnapshot snap = docRef->snapshotForSave();
        auto b = std::make_unique<ac_bytes>();
        b->data = io::serialize(snap, &progress);
        s.saveToken = snap.seq;
        s.bytes = std::move(b);
      },
      cb, user, out);
}

int32_t ac_job_import_dxf(const char* path, ac_job_callback cb, void* user, ac_job** out) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [p = std::string(path)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        auto r = io::importDxfFile(p);
        progress.check();
        s.report = r.report.toJson();
        s.document = std::move(r.document);
      },
      cb, user, out);
}

int32_t ac_job_import_dxf_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user, ac_job** out) {
  if (!data && size) return fail(AC_ERR_INVALID_ARGUMENT, "null data");
  std::string copy;
  const int32_t st = guarded([&] { copy.assign(reinterpret_cast<const char*>(data), size); });
  if (st != AC_OK) return st;
  return startJob(
      [bytes = std::move(copy)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        auto r = io::importDxf(bytes);
        progress.check();
        s.report = r.report.toJson();
        s.document = std::move(r.document);
      },
      cb, user, out);
}

int32_t ac_job_export_dxf(ac_document* d, const char* path, const char* version, ac_job_callback cb, void* user,
                          ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [docRef = d->impl, p = std::string(path), v = std::string(version && *version ? version : "AC1027")](
          ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        progress.check();
        s.report = io::exportDxf(*docRef, p, v).toJson();
      },
      cb, user, out);
}

int32_t ac_job_import_dwg(const char* path, ac_job_callback cb, void* user, ac_job** out) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [p = std::string(path)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        auto r = io::importDwgFile(p);
        progress.check();
        s.report = r.report.toJson();
        s.document = std::move(r.document);
      },
      cb, user, out);
}

int32_t ac_job_import_dwg_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user, ac_job** out) {
  if (!data && size) return fail(AC_ERR_INVALID_ARGUMENT, "null data");
  std::string copy;
  const int32_t st = guarded([&] { copy.assign(reinterpret_cast<const char*>(data), size); });
  if (st != AC_OK) return st;
  return startJob(
      [bytes = std::move(copy)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        auto r = io::importDwg(bytes);
        progress.check();
        s.report = r.report.toJson();
        s.document = std::move(r.document);
      },
      cb, user, out);
}

int32_t ac_job_export_dwg(ac_document* d, const char* path, const char* version, ac_job_callback cb, void* user,
                          ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [docRef = d->impl, p = std::string(path), v = std::string(version && *version ? version : "AC1027")](
          ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        progress.check();
        s.report = io::exportDwg(*docRef, p, v).toJson();
      },
      cb, user, out);
}

int32_t ac_pdf_layout(ac_document* d, const char* options, char* buf, size_t capacity, size_t* out_len) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  return guarded([&] {
    const io::PdfOptions o = io::pdfOptionsFromJson(options ? options : "");
    copyOut(io::pdfLayoutJson(io::pdfLayout(*d->impl, o)), buf, capacity, out_len);
  });
}

int32_t ac_job_export_pdf(ac_document* d, const char* path, const char* options, ac_job_callback cb, void* user,
                          ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  io::PdfOptions o;
  if (int32_t st = guarded([&] { o = io::pdfOptionsFromJson(options ? options : ""); }); st != AC_OK) return st;
  return startJob(
      [docRef = d->impl, p = std::string(path), o](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        progress.check();
        s.report = io::pdfLayoutJson(io::exportPdf(*docRef, p, o));
      },
      cb, user, out);
}

int32_t ac_job_pdf_preview(ac_document* d, const char* options, int32_t width, ac_job_callback cb, void* user,
                           ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (width < 64 || width > 4096) return fail(AC_ERR_INVALID_ARGUMENT, "preview width out of range");
  io::PdfOptions o;
  if (int32_t st = guarded([&] { o = io::pdfOptionsFromJson(options ? options : ""); }); st != AC_OK) return st;
  return startJob(
      [docRef = d->impl, o, width](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        progress.check();
        io::PdfLayout l;
        auto b = std::make_unique<ac_bytes>();
        b->data = io::pdfPreviewPng(*docRef, o, width, &l);
        s.bytes = std::move(b);
        s.report = io::pdfLayoutJson(l);
      },
      cb, user, out);
}

int32_t ac_job_report(const ac_job* j, char* buf, size_t capacity, size_t* out_len) {
  if (!j) return fail(AC_ERR_INVALID_ARGUMENT, "null job");
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  if (!j->state->hasReport) return fail(AC_ERR_STATE, "not a DXF, DWG or PDF job");
  copyOut(finalStatus(j) == AC_OK ? j->state->report : std::string(), buf, capacity, out_len);
  return AC_OK;
}

int32_t ac_job_thumbnail(const char* path, ac_job_callback cb, void* user, ac_job** out) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [p = std::string(path)](ac_job_state& s, Progress&) {
        auto b = std::make_unique<ac_bytes>();
        b->data = io::readThumbnail(p);
        s.bytes = std::move(b);
      },
      cb, user, out);
}

double ac_job_progress(const ac_job* j) { return j ? j->job->fraction() : 0.0; }

void ac_job_cancel(ac_job* j) {
  if (j) j->job->cancel();
}

int32_t ac_job_is_finished(const ac_job* j) {
  return j && j->job->wait(std::chrono::milliseconds(0)) ? 1 : 0;
}

int32_t ac_job_wait(ac_job* j, int32_t timeout_ms) {
  if (!j) return fail(AC_ERR_INVALID_ARGUMENT, "null job");
  if (timeout_ms < 0) {
    j->job->wait();
    return AC_OK;
  }
  return j->job->wait(std::chrono::milliseconds(timeout_ms)) ? AC_OK : fail(AC_ERR_STATE, "job still running");
}

int32_t ac_job_status(const ac_job* j, int32_t* out_status) {
  if (!j || !out_status) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  *out_status = finalStatus(j);
  return AC_OK;
}

int32_t ac_job_error(const ac_job* j, char* buf, size_t capacity, size_t* out_len) {
  if (!j) return fail(AC_ERR_INVALID_ARGUMENT, "null job");
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  std::string message;
  finalStatus(j, &message);
  copyOut(message, buf, capacity, out_len);
  return AC_OK;
}

int32_t ac_job_take_document(ac_job* j, ac_document** out) {
  if (!j || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  std::string message;
  if (finalStatus(j, &message) != AC_OK) return fail(AC_ERR_STATE, "job failed: " + message);
  if (!j->state->document) return fail(AC_ERR_STATE, "no document (not a load job, or already taken)");
  return guarded([&] {
    auto h = std::make_unique<ac_document>();
    h->impl = std::move(j->state->document);
    *out = h.release();
  });
}

int32_t ac_job_take_bytes(ac_job* j, ac_bytes** out, uint64_t* out_save_token) {
  if (!j || !out || !out_save_token) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  *out_save_token = 0;
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  std::string message;
  if (finalStatus(j, &message) != AC_OK) return fail(AC_ERR_STATE, "job failed: " + message);
  if (!j->state->bytes) return fail(AC_ERR_STATE, "no bytes (not a serialize or thumbnail job, or already taken)");
  *out = j->state->bytes.release();
  *out_save_token = j->state->saveToken;
  return AC_OK;
}

void ac_job_destroy(ac_job* j) {
  if (!j) return;
  if (!j->job->finished()) j->job->cancel();
  delete j;
}

}  // extern "C"
