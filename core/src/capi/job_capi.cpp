// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI: background jobs (bindings/aiocad_core.h, "jobs"; ADR-009).
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "aiocad_core.h"
#include "capi/guard.h"
#include "capi/handles.h"
#include "document/infer.h"
#include "document/shapes.h"
#include "geom/exchange.h"
#include "geom/scene_file.h"
#include "io/aiocad_file.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/pdf.h"
#include "io/png.h"
#include "io/thumbnail.h"
#include "jobs/job.h"
#include "part/engine.h"
#include "part/export.h"
#include "part/import.h"
#include "part/insert.h"
#include "part/measure.h"
#include "part/sample.h"
#include "plan/scene.h"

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
      [docRef = d->impl, parts = d->partsIfAny(), p = std::string(path)](ac_job_state&, Progress& progress) {
        io::saveFile(*docRef, p, &progress, thumbnailSolids(parts, docRef->snapshot()));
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

int32_t ac_job_measure_speed(ac_job_callback cb, void* user, ac_job** out) {
  return startJob(
      [](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        namespace part = aiocad::part;
        const auto d = std::make_shared<doc::Document>();
        d->begin("sample");
        part::addFeatureSample(*d);
        d->commit();
        const doc::EntityId wall = d->list("variable").at(0);
        std::vector<double> build, change;
        nlohmann::json report;
        const auto timed = [&](part::Engine& e, std::chrono::steady_clock::time_point since) {
          while (!e.waitIdle(std::chrono::milliseconds(20))) progress.check();
          return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
        };
        constexpr int kRuns = 5;
        for (int i = 0; i < kRuns; ++i) {
          auto since = std::chrono::steady_clock::now();
          part::Engine e(d);  // a new one remembers nothing
          build.push_back(timed(e, since));
          d->begin("wall");
          d->set(wall, "expression", std::string(i % 2 ? "2 mm" : "3 mm"));
          since = std::chrono::steady_clock::now();
          d->commit();
          change.push_back(timed(e, since));
          if (i == 0) {
            int features = 0;
            size_t triangles = 0;
            for (const auto& step : e.state()->steps) {
              features += step.type != "sketch" && step.status == part::StepState::Built;
            }
            for (const auto& [_, m] : e.state()->meshes) triangles += m->mesh.triangleCount();
            report["features"] = features, report["triangles"] = triangles;
          }
          progress.set(double(i + 1) / (kRuns + 1));
        }
        const auto median = [](std::vector<double>& v) {
          std::sort(v.begin(), v.end());
          return v[v.size() / 2];
        };
        report["build"] = median(build), report["change"] = median(change);
        s.document = std::make_unique<doc::Document>();
        s.document->begin("sample");
        part::addTriangleSample(*s.document);
        s.document->commit();
        s.report = report.dump();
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
      [docRef = d->impl, parts = d->partsIfAny()](ac_job_state& s, Progress& progress) {
        const doc::SaveSnapshot snap = docRef->snapshotForSave();
        auto b = std::make_unique<ac_bytes>();
        b->data = io::serialize(snap, &progress, thumbnailSolids(parts, snap.entities));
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

int32_t ac_job_export_dxf(ac_document* d, const char* path, const char* version, const char* title, int32_t pictures, ac_job_callback cb,
                          void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return startJob(
      [docRef = d->impl, parts = d->parts(), p = std::string(path), v = std::string(version && *version ? version : "AC1027"),
       t = std::string(title ? title : ""), pictures](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        progress.check();
        io::SheetExport sheets;
        sheets.pictures = pictures != 0;
        sheets.title = t;
        if (const auto ids = docRef->list("sheet"); !ids.empty()) sheets.parts = parts->viewsOn(ids, &progress);
        progress.check();
        s.report = io::exportDxf(*docRef, p, v, sheets).toJson();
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

int32_t ac_job_export_sheets_pdf(ac_document* d, const char* path, const char* options, ac_job_callback cb, void* user,
                                 ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  io::PdfSheetOptions o;
  if (int32_t st = guarded([&] { o = io::pdfSheetOptionsFromJson(options ? options : ""); }); st != AC_OK) return st;
  return startJob(
      [docRef = d->impl, parts = d->parts(), p = std::string(path), o](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        const auto views = parts->viewsOn(o.sheets.empty() ? docRef->list("sheet") : o.sheets, &progress);
        progress.check();
        s.report = io::pdfPagesJson(io::exportSheetsPdf(*docRef, views, p, o));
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

int32_t ac_job_encode_png(ac_bytes* rgba, uint32_t width, uint32_t height, ac_job_callback cb, void* user, ac_job** out) {
  if (!rgba || !width || !height || rgba->data.size() != size_t(width) * height * 4) return fail(AC_ERR_INVALID_ARGUMENT, "bad picture");
  const auto pixels = std::make_shared<std::vector<uint8_t>>(std::move(rgba->data));
  return startJob(
      [pixels, width, height](ac_job_state& s, Progress&) {
        s.bytes = std::make_unique<ac_bytes>();
        s.bytes->data = io::encodePng(pixels->data(), int(width), int(height), 4);
      },
      cb, user, out);
}

int32_t ac_job_export_part(ac_document* d, const char* path, const char* options, ac_job_callback cb, void* user,
                           ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  using nlohmann::json;
  struct {
    std::string format = "stl";
    double deviation = 0.05, angle = 0.26;
    std::string title;
    std::vector<doc::EntityId> bodies;
    doc::EntityId assembly = 0;
  } o;
  const int32_t st = guarded([&] {
    const auto bad = [](const char* m) { throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, m); };
    const json j = json::parse(options ? options : "", nullptr, false);
    if (!j.is_object()) bad("options must be a JSON object");
    for (const auto& [key, v] : j.items()) {
      if (key == "format" && (v == "stl" || v == "step" || v == "iges" || v == "obj" || v == "gltf")) o.format = v.get<std::string>();
      else if (key == "deviation" && v.is_number()) o.deviation = v.get<double>();
      else if (key == "angle" && v.is_number()) o.angle = v.get<double>() * std::numbers::pi / 180;
      else if (key == "assembly" && v.is_number_unsigned()) o.assembly = v.get<doc::EntityId>();
      else if (key == "title" && v.is_string()) o.title = v.get<std::string>();
      else if (key == "bodies" && v.is_array()) {
        for (const json& id : v) {
          if (!id.is_number_unsigned()) bad("bodies must be ids");
          o.bodies.push_back(id.get<doc::EntityId>());
        }
      } else {
        bad("an export option that isn't known");
      }
    }
  });
  if (st != AC_OK) return st;
  return startJob(
      [docRef = d->impl, parts = d->partsIfAny(), p = std::string(path), o](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        aiocad::part::PartPtr state;
        std::vector<aiocad::part::ExportBody> bodies;
        if (parts) {
          while (!parts->waitIdle(std::chrono::milliseconds(50))) progress.check();
          state = parts->state();
          parts->exclusively([&] {
            const auto all = docRef->snapshot();
            bodies = aiocad::part::copies(o.assembly ? aiocad::part::exportAssembly(all, *state, o.assembly)
                                                     : aiocad::part::exportBodies(all, *state, o.bodies));
          });
        }
        const bool scene = o.format == "obj" || o.format == "gltf";
        if (bodies.empty() && !scene) throw aiocad::Error(aiocad::ErrorKind::State, "there is no solid to export that shows");
        json report{{"bodies", bodies.size()}};
        std::vector<uint8_t> bytes;
        if (scene) {
          aiocad::geom::SceneFile all;
          all.title = o.title;
          aiocad::part::addTo(all, bodies, o.deviation, o.angle, &progress);
          if (!o.assembly && o.bodies.empty()) aiocad::plan::addTo(all, docRef->snapshot());
          if (o.format == "gltf") {
            bytes = aiocad::geom::toGlb(all, &progress);
          } else {
            std::string name;  // of the files: no blanks, which OBJ readers stumble over
            for (const char c : o.title) name += static_cast<unsigned char>(c) <= 0x20 || std::strchr("/\\:*?\"<>|", c) ? '_' : c;
            if (name.empty() || name[0] == '.') name = "model" + name;
            const auto files = aiocad::geom::toObj(all, name + ".mtl", &progress);
            bytes = io::zipOf({{name + ".obj", files.obj}, {name + ".mtl", files.mtl}});
          }
          report["bodies"] = all.objects.size(), report["triangles"] = all.triangles();
        } else if (o.format != "stl") {
          const std::string text = o.format == "step" ? aiocad::part::toStep(bodies, o.title, &progress) : aiocad::part::toIges(bodies, &progress);
          bytes.assign(text.begin(), text.end());
        } else {
          auto stl = aiocad::part::toStl(bodies, o.deviation, o.angle, &progress);
          bytes = std::move(stl.bytes);
          report["triangles"] = stl.triangles, report["closed"] = stl.closed;
        }
        progress.check();
        report["bytes"] = bytes.size();
        json failed = json::array();
        for (const auto& step : state ? state->steps : std::vector<aiocad::part::StepState>{}) {
          if (step.status == aiocad::part::StepState::Failed) failed.push_back(step.id);
        }
        report["failed"] = failed;
        io::writeFileAtomically(p, bytes);
        s.report = report.dump();
      },
      cb, user, out);
}

int32_t ac_job_read_model(const char* path, const uint8_t* data, size_t size, const char* format, const char* name,
                          ac_job_callback cb, void* user, ac_job** out) {
  if (path ? !*path : !data && size) return fail(AC_ERR_INVALID_ARGUMENT, "no file");
  if (!format) return fail(AC_ERR_INVALID_ARGUMENT, "null format");
  const auto copy = std::make_shared<std::string>();
  if (!path) {
    if (const int32_t st = guarded([&] { copy->assign(reinterpret_cast<const char*>(data), size); }); st != AC_OK) return st;
  }
  return startJob(
      [p = std::string(path ? path : ""), copy, f = std::string(format),
       n = std::string(name ? name : "")](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        if (!p.empty()) {
          const std::vector<uint8_t> all = io::readFile(p, aiocad::media::kMaxFileBytes);
          copy->assign(all.begin(), all.end());
        }
        if (f == "aiocad") {
          const std::shared_ptr<const doc::Document> from =
              io::deserialize(reinterpret_cast<const uint8_t*>(copy->data()), copy->size(), {}, &progress);
          s.parts = aiocad::part::readParts(from, &progress);
          if (s.parts->bodies.empty()) throw aiocad::Error(aiocad::ErrorKind::Format, "there are no solid parts in that document");
          s.report = aiocad::part::toJson(*s.parts);
          return;
        }
        auto m = std::make_shared<aiocad::part::Model>(aiocad::part::readModel(std::move(*copy), f, n, &progress));
        s.report = aiocad::part::toJson(*m);
        s.model = std::move(m);
      },
      cb, user, out);
}

int32_t ac_job_take_model(ac_job* j, ac_model** out) {
  if (!j || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  if (!j->state->model && !j->state->parts) return fail(AC_ERR_STATE, "no model (not a job that read one, or already taken)");
  return guarded([&] {
    auto h = std::make_unique<ac_model>();
    h->impl = std::move(j->state->model), h->parts = std::move(j->state->parts);
    *out = h.release();
  });
}

void ac_model_destroy(ac_model* m) { delete m; }

int32_t ac_model_info(const ac_model* m, char* buf, size_t capacity, size_t* out_len) {
  if (!m) return fail(AC_ERR_INVALID_ARGUMENT, "null model");
  return guarded([&] { copyOut(m->parts ? aiocad::part::toJson(*m->parts) : aiocad::part::toJson(*m->impl), buf, capacity, out_len); });
}

int32_t ac_document_add_model(ac_document* d, const ac_model* m, const char* options, const char* label, uint64_t* ids,
                              size_t capacity, size_t* out_count) {
  if (!d || !m || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    using nlohmann::json;
    aiocad::part::ModelOptions o;
    const auto bad = [](const char* why) { throw aiocad::Error(aiocad::ErrorKind::InvalidArgument, why); };
    if (options && *options) {
      const json j = json::parse(options, nullptr, false);
      if (!j.is_object()) bad("import options must be a JSON object");
      for (const auto& [key, v] : j.items()) {
        if (key == "scale" && v.is_number()) o.scale = v.get<double>();
        else if (key == "centre" && v.is_boolean()) o.centre = v.get<bool>();
        else if (key == "unnamed" && v.is_string()) o.unnamed = v.get<std::string>();
        else if (key == "parts" && v.is_array()) {
          for (const json& i : v) {
            if (!i.is_number_unsigned()) bad("parts must be numbers");
            o.parts.push_back(i.get<size_t>());
          }
        } else {
          bad("an import option that isn't known");
        }
      }
    }
    const std::string called = label && *label ? label : "Import";
    std::vector<doc::EntityId> made;
    if (m->parts) {
      std::vector<doc::EntityId> bodies;
      for (const size_t i : o.parts) {
        if (i >= m->parts->bodies.size()) bad("the file has no such part");
        bodies.push_back(m->parts->bodies[i]);
      }
      made = aiocad::part::insertParts(*d->impl, *m->parts, o.parts.empty() ? m->parts->bodies : bodies, called);
    } else {
      made = aiocad::part::addModel(*d->impl, *m->impl, o, called);
    }
    *out_count = made.size();
    for (size_t i = 0; ids && i < made.size() && i < capacity; ++i) ids[i] = made[i];
  });
}

int32_t ac_set_scratch_dir(const char* path) {
  if (!path || !*path) return fail(AC_ERR_INVALID_ARGUMENT, "empty path");
  return guarded([&] { aiocad::geom::setScratchFolder(path); });
}

int32_t ac_job_measure(ac_document* d, const char* shapes, ac_job_callback cb, void* user, ac_job** out) {
  if (!d) return fail(AC_ERR_INVALID_ARGUMENT, "null document");
  if (!shapes) return fail(AC_ERR_INVALID_ARGUMENT, "null shapes");
  doc::Shapes refs;
  if (int32_t st = guarded([&] { refs = doc::parseShapes(shapes); }); st != AC_OK) return st;
  return startJob(
      [parts = d->partsIfAny(), document = d->impl, refs = std::move(refs)](ac_job_state& s, Progress& progress) {
        s.hasReport = true;
        if (!parts) throw aiocad::Error(aiocad::ErrorKind::NotFound, "there is no solid");
        std::map<doc::EntityId, double> densities;
        for (const auto& r : refs) {
          auto e = document->get(r.of);
          if (e && e->type == "instance") e = document->get(std::get<doc::Ref>(e->props.at("body")).id);
          if (e && e->type == "body") densities[r.of] = std::get<double>(e->props.at("density"));
        }
        parts->exclusively([&] {
          progress.check();
          s.report = aiocad::part::toJson(aiocad::part::measure(*parts->state(), refs, densities));
        });
      },
      cb, user, out);
}

int32_t ac_job_report(const ac_job* j, char* buf, size_t capacity, size_t* out_len) {
  if (!j) return fail(AC_ERR_INVALID_ARGUMENT, "null job");
  if (!j->job->finished()) return fail(AC_ERR_STATE, "job still running");
  if (!j->state->hasReport) return fail(AC_ERR_STATE, "not a job with a report");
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
