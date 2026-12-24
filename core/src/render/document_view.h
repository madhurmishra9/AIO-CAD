// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps a Viewport in step with a Document (M1 step 5). Listens for commits, undo and redo, and to
// the part engine (M5), whose bodies and sketches it shows: only new ones are sent to the
// viewport, the rest are restyled (colour, visibility).
// 2D entities (M2) are drawn as styled strokes (draw2d), batched per layer and style; only the
// changed entities are redrawn, and curves are regenerated when zooming in past their
// tessellation tolerance. Picking and selection highlights work on the drawn strokes.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "document/document.h"
#include "draw2d/drawing.h"
#include "draw2d/snap.h"
#include "jobs/job.h"
#include "part/engine.h"
#include "render/viewport.h"

namespace aiocad::render {

class DocumentView {
 public:
  // Shows `doc`, with the solids `parts` makes of it, in `viewport` and frames it once they are in.
  // The viewport must outlive this object.
  DocumentView(Viewport& viewport, std::shared_ptr<doc::Document> doc, std::shared_ptr<part::Engine> parts,
               jobs::Pool& pool = jobs::Pool::shared());
  // Detaches: once this returns, the viewport is never touched again. Running jobs are cancelled.
  ~DocumentView();
  DocumentView(const DocumentView&) = delete;
  DocumentView& operator=(const DocumentView&) = delete;

  // Blocks until the viewport shows the document's current committed state (tests). Returns
  // false on timeout.
  bool waitIdle(std::chrono::milliseconds timeout);

  // Shows what is drawn on a sketch in the 2D view, instead of the drawing and the plan, with the
  // bodies as the sketch finds them behind it. 0: the drawing. Other sketches' shapes don't show.
  void setSketch(doc::EntityId sketch);

  // Shows a sheet in the 2D view instead: x and y are mm of its paper from the lower left corner.
  // 0: the drawing. One of a sketch and a sheet can be shown.
  void setSheet(doc::EntityId sheet);

  // The assembly whose parts 3D shows instead of the bodies; 0: the bodies.
  void setAssembly(doc::EntityId assembly);

  // The floor (ADR-023) that the drawing shows: a level, or 0 for the ground floor. `upTo`: 3D leaves
  // out the floors above it.
  void setFloor(doc::EntityId level, bool upTo);

  // The plan in 3D: each object in the colour it is drawn in (its layer's, if it has none), instead of
  // the colours of what things are made of.
  void setPlanByLayer(bool on);

  // --- 3D, and what is behind a sketch (pixels from the top left of the frame).
  struct Hit {
    doc::ShapeRef ref;  // a face or edge of a body, or an area or curve of a sketch
    doc::EntityId owner = 0;  // the body or the sketch
    double point[3] = {0, 0, 0};
    double pixels = 0;  // edges and curves: beside the point
  };
  // What is at (x, y) in the 3D view, nearest first; edges in sight within `tolerance` come first.
  std::vector<Hit> pick3d(double x, double y, double tolerance) const;
  // Highlights these; a reference of kind "body" means all of it. What isn't there is left out.
  void setShapes(doc::Shapes selected, doc::Shapes hovered);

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
  // On a sheet, what is shown in a view of the drawing is snapped to there, with its own id.
  draw2d::SnapResult snap(const draw2d::SnapQuery& q) const;

  // --- on a sheet (mm of paper)
  // The view at a point, the smallest if they overlap; 0: none.
  doc::EntityId viewAt(double x, double y) const;
  // The edge, corner or round face of a part that is drawn nearest to a point, and its view.
  struct SheetHit {
    doc::EntityId view = 0;
    doc::ShapeRef ref;
    double distance = 0;
    std::optional<sheet::Target> target;
  };
  std::optional<SheetHit> shapeAt(double x, double y, double tolerance) const;
  // The points of a dimension, leader or centre mark on the sheet, where it is drawn now.
  std::vector<geom2d::Vec2> drawnPoints(doc::EntityId id) const;

  // --- Walking through the plan's 3D preview (eye in mm, yaw from +X anticlockwise, degrees).
  struct Walk {
    bool active = false;
    double x = 0, y = 0, z = 0, yaw = 90, pitch = 0;
  };
  // Starts at plan::walkStart of the floor that shows, at eye height, facing +y.
  void walkBegin();
  // Moves `forward` and `right` (mm, relative to the way the walker faces), sliding along walls,
  // then turns by `turnDeg` (anticlockwise) and looks up by `lookDeg` (pitch within ±80°).
  void walk(double forward, double right, double turnDeg, double lookDeg);
  void walkEnd();
  Walk walkState() const;

  struct State;  // shared with jobs

 private:
  std::shared_ptr<State> state_;
  uint64_t listener_ = 0, partListener_ = 0;
};

}  // namespace aiocad::render
