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

// A valid solid with a volume? (OCCT returns broken ones without an error.)
bool sound(const TopoDS_Shape& s);
double volumeOf(const TopoDS_Shape& s);

}  // namespace aiocad::part
