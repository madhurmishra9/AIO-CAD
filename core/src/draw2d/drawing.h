// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing entities as styled strokes (ADR-007): the CPU half of the 2D renderer. Entities are
// tessellated in world mm, their colour, line weight and line type are resolved through their
// layer (and, inside blocks, through the insert), and strokes are packed into wide-line meshes
// that the viewport expands on the GPU. No Filament here: it is all testable on the CPU.
#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "document/value.h"
#include "draw2d/dimension.h"
#include "draw2d/fill.h"
#include "draw2d/font.h"
#include "geom2d/geom2d.h"

namespace aiocad::draw2d {

using doc::EntityId;

// A wide polyline in more dashes than this is drawn without its gaps.
constexpr size_t kMaxWideDashes = 5000;

// Line weights: AutoCAD's default when nothing says otherwise (lineweight -3).
constexpr float kDefaultWeightMm = 0.25f;

struct Style {
  uint32_t rgba = 0xFFFFFFFF;  // 0xRRGGBBAA, sRGB
  float weight = kDefaultWeightMm;  // mm; the viewport converts to pixels
  uint8_t lineType = 0;             // index into lineTypes()
  auto operator<=>(const Style&) const = default;
};

// A read-only view of the document's entities for drawing, kept up to date by the caller.
class Scene {
 public:
  void put(const doc::Entity& e);
  void erase(EntityId id);
  const doc::Entity* find(EntityId id) const;
  // Entities owned by a block, ascending.
  const std::vector<EntityId>& members(EntityId block) const;
  size_t size() const { return entities_.size(); }
  template <class F>
  void forEach(F&& f) const {
    for (const auto& [id, e] : entities_) f(e);
  }

 private:
  std::unordered_map<EntityId, doc::Entity> entities_;
  std::unordered_map<EntityId, std::vector<EntityId>> members_;
};

struct Part {
  EntityId layer = 0;  // decides visibility (members of a block on layer 0 take the insert's)
  Style style;
  std::vector<Stroke> strokes;  // world mm
  std::vector<Polygon> fills;   // world mm, filled in the style's colour under the strokes
  bool wide = false;            // the fills are letters or lines with a real width, along the strokes: printed as lines are
  bool frame = false;           // around a picture: to see and pick it on the screen, not printed
};

// A placed picture (doc::Document::picture), under the lines and fills.
struct Placed {
  std::string media;
  EntityId layer = 0;
  float opacity = 1;
  geom2d::Vec2 at, along, up;  // its lower left corner, and its bottom and left edges
  Stroke outline;              // what shows of it: all, or a view's part (convex, anticlockwise or not)
  // A point's place in the picture: (0, 0) the lower left corner, (1, 1) the upper right.
  geom2d::Vec2 uv(geom2d::Vec2 p) const;
  bool operator==(const Placed&) const = default;
};

struct Item {
  EntityId id = 0;
  std::vector<Part> parts;
  std::vector<Placed> pictures;
  geom2d::Box2 bounds;
  bool simplified = false;  // a hatch pattern too fine for its area, shown as a tint
};

struct DrawOptions {
  double tolerance = 0.01;  // chordal error, mm (the viewport passes ~1/4 pixel)
  double pointSize = 1.0;   // half the size of a point's cross, mm
  double ltscale = 1.0;     // the document's line type scale (the viewport applies it)
  std::optional<DimStyle> dims;  // instead of the document's
  const std::map<std::string, std::string>* texts = nullptr;  // for fields: what "{scale}" stands for
};

// The drawing of one entity: lines, curves, polylines, points, text, dimensions, hatches and
// inserts. Other types (raw DXF, blocks themselves, plan objects) draw nothing here.
Item draw(const Scene& scene, const doc::Entity& e, const DrawOptions& opt);

// The resolved style of an entity (through its layer; `byBlock` is the insert's style inside a
// block).
Style styleOf(const Scene& scene, const doc::Entity& e, const Style* byBlock = nullptr);

// Text in world mm (the `text` entity's properties): strokes, and areas for letters with outlines.
Marks textMarks(const doc::Entity& text, double tolerance);

// ---------------------------------------------------------------- wide-line meshes
// Each segment becomes a quad of four vertices sharing its two endpoints; the vertex shader
// pushes each vertex sideways by half the line width in pixels (`side`) and lengthens the
// segment by the same amount at each end (square caps, so polylines have no gaps at corners).
// `along` is the distance from the stroke's start, for dash patterns.
struct LineVertex {
  float x, y;    // this endpoint, relative to the mesh origin
  float ox, oy;  // the other endpoint
  float side;    // +1 / -1
  float along;   // mm from the stroke's start at this endpoint
};
static_assert(sizeof(LineVertex) == 24);

struct LineMesh {
  geom2d::Vec2 origin;  // world position of (0, 0): keeps float coordinates small
  std::vector<LineVertex> vertices;
  std::vector<uint32_t> indices;
  geom2d::Box2 bounds;  // world
  void append(const Stroke& s);
  size_t segments() const { return indices.size() / 6; }
};

struct BatchKey {
  EntityId layer = 0;
  Style style;
  auto operator<=>(const BatchKey&) const = default;
};

// Groups the parts of items into one mesh per layer and style.
std::map<BatchKey, LineMesh> batch(const std::vector<const Item*>& items, geom2d::Vec2 origin);
std::map<BatchKey, FillMesh> batchFills(const std::vector<const Item*>& items, geom2d::Vec2 origin);

// The loops of a hatch entity as closed strokes (bulges tessellated to `tolerance`).
std::vector<Stroke> hatchLoops(const doc::Entity& hatch, double tolerance);
// A hatch tinted instead of patterned: its colour at this alpha.
constexpr uint32_t kTintAlpha = 0x40;

}  // namespace aiocad::draw2d
