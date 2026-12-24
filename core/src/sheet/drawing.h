// SPDX-License-Identifier: GPL-3.0-or-later
// A sheet as it is drawn (ADR-022): its frame, views, dimensions, tables and texts as strokes and
// fills in millimetres of paper. The one source for the screen, PDF and DXF. No OCCT here.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "draw2d/drawing.h"
#include "draw2d/snap.h"
#include "sheet/part_view.h"

namespace aiocad::sheet {

using doc::EntityId;

// Line type patterns on paper: AutoCAD's lengths times this, whatever the drawing's own scale.
constexpr double kPatternScale = 0.25;

struct Shown {
  EntityId id = 0;  // the entity it stands for; the sheet's for its frame
  draw2d::Item item;
  geom2d::Box2 area;  // of a view: where it is
  // What can be snapped to, on paper. Of a view: by what is shown there (the view itself: a part).
  struct Snap {
    EntityId of = 0;
    draw2d::SnapGeometry geometry;
    geom2d::Box2 bounds;
  };
  std::vector<Snap> snaps;
  std::vector<geom2d::Vec2> points;  // of a dimension, leader or centre mark: where they are now
};

struct Options {
  double tolerance = 0.02;  // mm of paper
  PartViewsPtr parts;       // null: the views of parts aren't there yet
  std::map<std::string, std::string> texts;  // for fields, besides the sheet's own
};

// The sheets in their order.
std::vector<EntityId> sheetsOf(const draw2d::Scene& scene);
// What "{scale}" and the like stand for on this sheet.
std::map<std::string, std::string> textsOf(const draw2d::Scene& scene, EntityId sheet);
// "1:5", "2:1".
std::string scaleText(double scale);
// How dimensions on the sheet look.
draw2d::DimStyle dimStyle(const draw2d::Scene& scene, const doc::Entity& sheet);
// Where the drawing or plan is, on visible layers, drawn at 1:scale; empty if there is nothing.
geom2d::Box2 modelBounds(const draw2d::Scene& scene, double scale, EntityId floor = 0);
// The colour something is drawn in on white paper: what is too light for it turns black, and so does
// the colour layers start with, which nobody chose.
uint32_t onPaper(uint32_t rgba);

// The corner, edge or round face that is drawn nearest to a point on paper; corners first, then a
// circle by its centre, and what can be seen before what is hidden.
struct ShapeHit {
  doc::ShapeRef ref;
  double distance = 0;             // mm of paper
  std::optional<Target> target;    // what can be measured of it, in the view's coordinates
};
std::optional<ShapeHit> shapeAt(const doc::Entity& view, const PartView& part, geom2d::Vec2 p, double tolerance);

// Draws sheets. Keeps the views it drew: they are only drawn again after they changed.
class Drawer {
 public:
  Drawer();
  ~Drawer();
  // Something other than what is on sheets changed: the drawing, the plan, a layer, a block.
  void modelChanged();
  // Everything visible on the sheet, in drawing order. The paper itself isn't there.
  std::vector<std::shared_ptr<const Shown>> draw(const draw2d::Scene& scene, EntityId sheet, const Options& opt);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace aiocad::sheet
