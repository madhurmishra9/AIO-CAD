// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing sheets and the views on them (ADR-022): paper sizes, where a view shows what, and what
// changes with them.
//
// Everything on a sheet is an entity whose owner is the sheet, in millimetres of paper from its
// lower left corner. What is on a view (dimensions, leaders, centre marks with a `view`) has its
// points in the view's coordinates: those of the drawing, or of the part seen from that side (x to
// the right, y up, through the part's origin).
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "document/value.h"
#include "geom2d/geom2d.h"

namespace aiocad::doc {

// Paper sizes, portrait, mm. False for an unknown name.
bool paperSize(const std::string& name, double* width, double* height);
const std::vector<std::string>& paperNames();

geom2d::Vec2 sheetSize(const Entity& sheet);  // as it lies: landscape or portrait
geom2d::Box2 sheetFrame(const Entity& sheet);  // inside the margins

using Vec3 = std::array<double, 3>;
inline double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 cross(const Vec3& a, const Vec3& b);

// How a part is looked at: the sheet's right and up in space, and towards the viewer.
struct Axes {
  Vec3 x{1, 0, 0}, y{0, 0, 1}, z{0, -1, 0};
  geom2d::Vec2 seen(const Vec3& p) const { return {dot(p, x), dot(p, y)}; }
  double depth(const Vec3& p) const { return dot(p, z); }  // greater is nearer
  Vec3 at(geom2d::Vec2 p, double depth) const;
};
Axes axesOf(const Entity& view);
Numbers axesValue(const Axes& a);
// "front", "back", "left", "right", "top", "bottom" or "iso"; "" for another direction.
std::optional<Axes> axesNamed(std::string_view name);
std::string axesName(const Axes& a);

enum class Side { Right, Left, Above, Below };
// What a view placed on that side of another one shows. First angle: the part is rolled over that
// side of the paper; third: the paper is folded round it.
Axes beside(const Axes& of, Side side, bool firstAngle);
// A section's view of a part cut along a → b of another view, and where the cut lies along it.
// It looks to the right of an upright cut, or up from a level one; `flip` turns it round.
std::pair<Axes, double> cutAlong(const Axes& of, geom2d::Vec2 a, geom2d::Vec2 b, bool flip);

// From a view's coordinates to the sheet's.
struct ViewMap {
  geom2d::Vec2 position, target;
  double scale = 1;  // 1:scale
  geom2d::Vec2 toSheet(geom2d::Vec2 p) const { return position + (p - target) / scale; }
  geom2d::Vec2 toView(geom2d::Vec2 p) const { return target + (p - position) * scale; }
};
ViewMap mapOf(const Entity& view);
// Does a view show solids: the bodies, or an assembly's parts?
bool showsSolids(const Entity& view);
bool isSection(const Entity& view);
// The part of the sheet a view with a size shows; none: all of a part.
std::optional<geom2d::Box2> viewWindow(const Entity& view);

// Checks one entity's own properties. Throw Error(InvalidArgument) without its name.
void checkSheet(const Entity& e);
void checkView(const Entity& e);
// Checks how it fits with others: something on a view is on that view's sheet, a view in line with
// another too, and views don't depend on themselves.
void checkOnSheet(const Entity& e, const std::function<const Entity*(EntityId)>& find);

// `view` as it follows from its parent: in line with it and at its scale, and a section's direction
// from its cut. The parent must be up to date.
Entity followParent(const Entity& view, const Entity& parent);

// Does this table say what bodies weigh (in its fifth column)?
bool listsMass(const Entity& table);

}  // namespace aiocad::doc
