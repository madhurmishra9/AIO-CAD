// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps a Viewport in step with a Document (M1 step 5). Listens for commits, undo and redo;
// meshes new or reshaped boxes on the worker pool and restyles the rest (colour, layer
// visibility) without remeshing. Results that are out of date when they arrive are dropped.
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>

#include "document/document.h"
#include "jobs/job.h"
#include "render/viewport.h"

namespace aiocad::render {

class DocumentView {
 public:
  // Shows `doc` in `viewport` and frames it once the first meshes are in. The viewport must
  // outlive this object.
  DocumentView(Viewport& viewport, std::shared_ptr<doc::Document> doc, jobs::Pool& pool = jobs::Pool::shared());
  // Detaches: once this returns, the viewport is never touched again. Running jobs are cancelled.
  ~DocumentView();
  DocumentView(const DocumentView&) = delete;
  DocumentView& operator=(const DocumentView&) = delete;

  // Blocks until the viewport shows the document's current committed state (tests). Returns
  // false on timeout.
  bool waitIdle(std::chrono::milliseconds timeout);
  // Meshing failures so far (a box that can't be meshed is left out, the rest still show).
  uint64_t failures() const;

  struct State;  // shared with jobs

 private:
  std::shared_ptr<State> state_;
  uint64_t listener_ = 0;
};

}  // namespace aiocad::render
