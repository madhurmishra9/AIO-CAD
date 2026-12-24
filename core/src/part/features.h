// SPDX-License-Identifier: GPL-3.0-or-later
// What each kind of step does to solids. Every function returns solids whose faces are named
// (ADR-012) and that were checked, and throws Error with a message for the user otherwise.
// `step`: the id of the step, which starts the names of the faces it makes.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>

#include "part/sketch.h"
#include "part/solid.h"
#include "progress.h"

namespace aiocad::part {

struct Extent {
  enum Kind { Length, Symmetric, Through, ToFace } kind = Length;
  double length = 0;
  bool reverse = false;
  std::optional<TopoDS_Face> target;  // ToFace
};
// `areas(frame)` gives the profile on a frame: a symmetric extrusion starts half a length back.
using ProfileOn = std::function<Profile(const Frame&)>;
// `body`: what Through goes through.
Solid extrude(const ProfileOn& profile, const Frame& frame, const Extent& extent, const Solid* body, EntityId step,
              Progress* progress = nullptr);

// `axis` lies in the frame's plane; `angle` in degrees, at most 360.
Solid revolve(const ProfileOn& profile, const Frame& frame, const gp_Ax1& axis, double angle, bool symmetric, bool reverse,
              EntityId step);

enum class Result { Add, Cut, Keep };
Solid combine(const Solid& body, const Solid& tool, Result result, EntityId step, Progress* progress = nullptr);

// What is left behind a plane, seen from its front (where its normal points). The cut faces are
// named kCutFace. nullopt: nothing is.
constexpr const char* kCutFace = "0/cut";
std::optional<Solid> behind(const Solid& body, const gp_Ax3& plane, Progress* progress = nullptr);

// Edges that couldn't be rounded or cut when tried alone, as indices into `edges`; empty if only
// all of them together failed.
class EdgeError : public Error {
 public:
  EdgeError(const std::string& message, std::vector<size_t> edges)
      : Error(ErrorKind::Geometry, message), edges_(std::move(edges)) {}
  const std::vector<size_t>& edges() const { return edges_; }

 private:
  std::vector<size_t> edges_;
};
Solid fillet(const Solid& body, const std::vector<TopoDS_Shape>& edges, double radius, EntityId step,
             Progress* progress = nullptr);
Solid chamfer(const Solid& body, const std::vector<TopoDS_Shape>& edges, double distance, EntityId step,
              Progress* progress = nullptr);

// Walls of `thickness` inside the solid's surface; `open` faces are left out.
Solid shell(const Solid& body, const std::vector<TopoDS_Shape>& open, double thickness, EntityId step,
            Progress* progress = nullptr);

// Faces leaning by `angle` degrees: thinner along the pull, a plane's normal, away from that plane,
// where they stay as they are.
Solid draft(const Solid& body, const std::vector<TopoDS_Shape>& faces, const gp_Ax3& neutral, double angle, bool reverse,
            EntityId step, Progress* progress = nullptr);

// Holes (forms.cpp). Each starts at a point of the sketch's plane and goes against its normal.
struct HoleForm {
  enum Head { Plain, Counterbore, Countersink } head = Plain;
  double diameter = 5;
  bool through = true;
  double depth = 10;  // to where the tip begins
  double tip = 118;   // degrees; 180: flat
  double headDiameter = 0, headDepth = 0, headAngle = 90;
  bool reverse = false;
};
struct HoleAt {
  std::string name;  // what it is at: "12"
  geom2d::Vec2 at;
};
// What they take away. A hole's faces are "step/12", and ":tip", ":seat", ":head" behind that.
// `body`: what they go through.
Solid holes(const std::vector<HoleAt>& at, const Frame& frame, const HoleForm& form, const Solid* body, EntityId step);

// An outline along the curves of another sketch, which run on from each other (forms.cpp). The faces
// are "step/12@15": what curve 12 of the outline makes along curve 15 of the path.
Solid sweep(const Profile& profile, const std::vector<SketchCurve>& path, const Frame& pathFrame, EntityId step,
            Progress* progress = nullptr);
// Through one closed outline after the other. The faces are named after the curves they start from.
Solid loft(const std::vector<Profile>& sections, bool ruled, EntityId step, Progress* progress = nullptr);

// Copies (repeat.cpp). Their faces are named after those they are copies of: "20<7/12*3>".
struct Copy {
  gp_Trsf by;  // a move, turn or mirror image
  std::string mark;  // "*3"
};
Solid copies(const Solid& of, const std::vector<Copy>& to, EntityId step, Progress* progress = nullptr);
// combine() with a tool that is several solids, some of which may miss the body or each other.
Solid combineAll(const Solid& body, const Solid& tools, Result result, EntityId step, Progress* progress = nullptr);

// A solid from a file, as it is there. Its faces are "step/f1", "step/f2"... in OCCT's order.
Solid imported(const TopoDS_Shape& solid, EntityId step);
// Scaled, turned about X, then Y, then Z (degrees), and moved. The faces keep their names.
struct Placement {
  double x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0, scale = 1;
  gp_Trsf transform() const;
};
Solid placed(const Solid& of, const Placement& by, EntityId step);

// A valid solid with a volume? (OCCT returns broken ones without an error.)
bool sound(const TopoDS_Shape& s);
double volumeOf(const TopoDS_Shape& s);

}  // namespace aiocad::part
