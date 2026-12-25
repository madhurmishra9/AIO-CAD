// SPDX-License-Identifier: GPL-3.0-or-later
// Making sheets (ADR-022): new ones with the usual views and a title block, views projected from
// others, sections, copies. Each is one transaction, or part of the open one.
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "document/document.h"
#include "geom2d/geom2d.h"

namespace aiocad::sheet {

using doc::EntityId;

struct Extents {  // of the solids, or of an assembly's parts, in space
  std::array<double, 3> min{}, max{};
  EntityId assembly = 0;
};

struct NewSheet {
  std::string name;       // "": "Sheet 1", "Sheet 2"...
  std::string paper = "A3";
  bool landscape = true;
  std::string projection = "first";
  std::string title = "iso-large";  // a name from titleBlocks(), "#<id>" for a block of one's own, "" for none
  // "part": the usual views of the solids or the assembly; "model": the drawing or plan; "" for none.
  std::string content;
  std::vector<EntityId> floors;  // of the drawing, side by side; empty: the ground floor
  double scale = 0;  // 1:scale; 0: the largest standard one that fits
};
EntityId addSheet(doc::Document& d, const NewSheet& spec, const std::optional<Extents>& part);

// The built-in title blocks: "iso-large", "iso-small", "us-large", "us-small".
std::vector<std::string> titleBlocks();
// The block `title` (as in NewSheet), made if it isn't there yet; 0 for "".
EntityId titleBlock(doc::Document& d, const std::string& title);
// Puts a title block in the sheet's corner in place of the one there; what was filled in stays
// where the new one has a field of that name.
void setTitleBlock(doc::Document& d, EntityId sheet, const std::string& title);
// Another paper size: the title block stays in its corner.
void setPaper(doc::Document& d, EntityId sheet, const std::string& paper, bool landscape);

// 1:1, 1:2, 1:5... and 2:1, 5:1..., the ones drawings are made at, largest picture first.
const std::vector<double>& standardScales();
double standardScale(double atLeast);  // the largest picture that isn't larger than 1:atLeast

// Where the solids lie in a view, or the drawing's extents on visible layers.
geom2d::Box2 partBox(const Extents& part, const doc::Entity& view);
geom2d::Box2 modelBox(const doc::Document& d, EntityId floor = 0);

// `at`: the view's middle on paper. scale 0: like the sheet's other views, or what fits half of it.
EntityId addPartView(doc::Document& d, EntityId sheet, const std::string& direction, geom2d::Vec2 at, double scale,
                     const std::optional<Extents>& part);
// An empty window: all of the drawing. scale 0: one that fits half the sheet.
EntityId addModelView(doc::Document& d, EntityId sheet, const geom2d::Box2& window, geom2d::Vec2 at, double scale, EntityId floor = 0);
// The part from the side of `parent` that `to` is on, in line with it.
EntityId projectView(doc::Document& d, EntityId parent, geom2d::Vec2 to, const std::optional<Extents>& part);
// The part cut along a → b (on paper, over `parent`), seen the way `to` lies.
EntityId sectionView(doc::Document& d, EntityId parent, geom2d::Vec2 a, geom2d::Vec2 b, geom2d::Vec2 to,
                     const std::optional<Extents>& part);

// What the view takes up of its sheet; a view of a part without solids is a point.
geom2d::Box2 areaOf(const doc::Entity& view, const std::optional<Extents>& part);

// A sheet with everything on it, behind the original.
EntityId copySheet(doc::Document& d, EntityId sheet);
// Moves it before another one; before 0: to the end.
void moveSheet(doc::Document& d, EntityId sheet, EntityId before);

}  // namespace aiocad::sheet
