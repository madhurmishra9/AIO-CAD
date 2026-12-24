// SPDX-License-Identifier: GPL-3.0-or-later
// Definitions of the opaque C ABI handle types, shared by the capi translation units.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/rule_state.h"

namespace aiocad::part {
class Engine;
struct Model;
struct Parts;
}

struct ac_model {
  std::shared_ptr<const aiocad::part::Model> impl;
  std::shared_ptr<const aiocad::part::Parts> parts;  // instead, of another document
};

struct ac_document {
  std::shared_ptr<aiocad::doc::Document> impl;
  std::shared_ptr<aiocad::doc::RuleStates> rules = std::make_shared<aiocad::doc::RuleStates>();
  // The solids; made when first asked for. [any thread]
  const std::shared_ptr<aiocad::part::Engine>& parts() const;
  // parts(), or null if the document has no steps.
  std::shared_ptr<aiocad::part::Engine> partsIfAny() const;

  // See ac_part_set_guard().
  void setGuardFile(std::string path);

 private:
  struct GuardFile {
    std::mutex mutex;
    std::string path;
  };
  const std::shared_ptr<GuardFile> guard = std::make_shared<GuardFile>();
  mutable std::once_flag once;
  mutable std::shared_ptr<aiocad::part::Engine> engine;
};

struct ac_bytes {
  std::vector<uint8_t> data;
};

namespace aiocad::jobs {
class Job;
}

// A job's results, written by the worker before the job is marked finished and read only
// after. How the job ended (status, message) is the Job's error().
struct ac_job_state {
  std::shared_ptr<aiocad::doc::Document> document;  // load jobs
  std::unique_ptr<ac_bytes> bytes;                   // serialize jobs
  std::shared_ptr<const aiocad::part::Model> model;  // jobs that read one
  std::shared_ptr<const aiocad::part::Parts> parts;  // or another document's parts
  uint64_t saveToken = 0;
  bool hasReport = false;  // DXF jobs
  std::string report;      // JSON, set on success
};

struct ac_job {
  std::shared_ptr<aiocad::jobs::Job> job;
  std::shared_ptr<ac_job_state> state;
};

namespace aiocad::io {
struct ShadedBody;
}
// The solids that show, for a thumbnail. Waits a moment for ones on their way, not longer: saving
// goes first. `parts` may be null.
std::vector<aiocad::io::ShadedBody> thumbnailSolids(const std::shared_ptr<aiocad::part::Engine>& parts,
                                                    const std::vector<aiocad::doc::Entity>& entities);
