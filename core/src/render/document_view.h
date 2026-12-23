// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps a Viewport in step with a Document (M1 step 5). Listens for commits, undo and redo;
// meshes new or reshaped boxes on the worker pool and restyles the rest (colour, layer
// visibility) without remeshing. Results that are out of date when they arrive are dropped.
// 2D entities (M2) are drawn as styled strokes (draw2d), batched per layer and style; only the
// changed entities are redrawn, and curves are regenerated when zooming in past their
// tessellation tolerance. Picking and selection highlights work on the drawn strokes.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "document/document.h"
#include "draw2d/drawing.h"
#include "draw2d/snap.h"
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

  // --- 2D (world mm). Entities on hidden or locked layers can't be picked.
  // The entity whose strokes pass nearest to (x, y), within `tolerance`; kNoEntity if none.
  doc::EntityId pick(double x, double y, double tolerance) const;
  // Window selection (entirely inside) or crossing selection (touching), ascending ids.
  std::vector<doc::EntityId> pickBox(const geom2d::Box2& box, bool crossing) const;
  // Highlights (drawn under the lines).
  void setSelection(std::vector<doc::EntityId> ids);
  void setHover(doc::EntityId id);
  // Draws these entities in another colour (0xRRGGBBAA); replaces the previous tints.
  void setTints(std::unordered_map<doc::EntityId, uint32_t> tints);
  // Visits the drawn items whose bounds overlap `box` (snaps).
  void visit(const geom2d::Box2& box, const std::function<void(doc::EntityId, const draw2d::Item&)>& f) const;
  size_t drawnCount() const;
  // The object snap at the cursor (draw2d::snap over the entities drawn near it).
  draw2d::SnapResult snap(const draw2d::SnapQuery& q) const;

  // --- Walking through the plan's 3D preview (eye in mm, yaw from +X anticlockwise, degrees).
  struct Walk {
    bool active = false;
    double x = 0, y = 0, z = 0, yaw = 90, pitch = 0;
  };
  // Starts at plan::walkStart, at eye height, facing +y.
  void walkBegin();
  // Moves `forward` and `right` (mm, relative to the way the walker faces), sliding along walls,
  // then turns by `turnDeg` (anticlockwise) and looks up by `lookDeg` (pitch within ±80°).
  void walk(double forward, double right, double turnDeg, double lookDeg);
  void walkEnd();
  Walk walkState() const;

  struct State;  // shared with jobs

 private:
  std::shared_ptr<State> state_;
  uint64_t listener_ = 0;
};

}  // namespace aiocad::render
