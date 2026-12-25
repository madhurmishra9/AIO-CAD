// SPDX-License-Identifier: GPL-3.0-or-later
// A solid whose faces know what made them (ADR-012; the grammar is in document/shapes.h), and how
// references to its faces and edges are made and found again after a rebuild.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include "document/value.h"

namespace aiocad::part {

using doc::EntityId;
using doc::ShapeRef;

// A face's names: the first is the one that is stored. It has several when faces with different
// names were merged into one.
using Names = std::vector<std::string>;
using NamedFaces = std::vector<std::pair<TopoDS_Shape, Names>>;

// The longest a face's name gets; an edge's joins two of them.
constexpr size_t kMaxFaceName = 400;
// A name of at most `max` bytes: as it is, or its beginning's step and a hash of all of it.
std::string shorten(std::string name, size_t max);
// Faces, edges or solids of a shape, each once, in OCCT's order.
TopTools_IndexedMapOfShape subShapes(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind);

// Not changed once made. OCCT keeps meshes inside shapes, so meshing one isn't a read: whoever
// builds and meshes solids does it on one thread at a time (part/build.h).
class Solid {
 public:
  Solid() = default;
  // Faces that aren't listed are named `rest` + "?" (every operation should report them all).
  Solid(TopoDS_Shape shape, const NamedFaces& faces, const std::string& rest = {});

  // Another one, shifted and turned: it shares the geometry, and what it is told and tells of its
  // faces (refer, find) is as the other has them.
  Solid(std::shared_ptr<const Solid> own, const gp_Trsf& at);

  const TopoDS_Shape& shape() const { return shape_; }
  const TopTools_IndexedMapOfShape& faces() const { return faces_; }  // from 1
  const TopTools_IndexedMapOfShape& edges() const { return edges_; }  // from 1
  const Names& namesOf(const TopoDS_Shape& face) const;
  // The faces that meet in an edge.
  std::vector<TopoDS_Shape> facesAt(const TopoDS_Shape& edge) const;
  // Of a face, edge or vertex of this solid.
  std::string name(const TopoDS_Shape& s) const;
  // How many faces no operation accounted for.
  size_t unnamed() const { return unnamed_; }

  // The diagonal of its bounds.
  double size() const { return size_; }
  // Its volume. Worked out per face when first asked for, so only by whoever may build solids (see
  // above). Faces shared with the first solid it is told of take their part from there.
  double volume() const;
  void learnVolume(const Solid& from) const;

  // A reference to a face, edge or vertex.
  ShapeRef refer(const TopoDS_Shape& s, EntityId body) const;

  // refer() for every face and edge, in their order.
  std::pair<std::vector<ShapeRef>, std::vector<ShapeRef>> referAll(EntityId body) const;

  // What a reference means here. A face that has been cut up is all of its pieces, unless the
  // reference was made to one piece of several.
  struct Found {
    std::vector<TopoDS_Shape> shapes;
    bool unsure = false;  // there are candidates, but none is clearly the one
  };
  Found find(const ShapeRef& ref) const;

 private:
  std::string around(const TopoDS_Shape& s) const;
  std::vector<TopoDS_Shape> candidates(const ShapeRef& ref) const;

  std::shared_ptr<const Solid> own_;
  TopoDS_Shape shape_;
  TopTools_IndexedMapOfShape faces_, edges_;
  TopTools_IndexedDataMapOfShapeListOfShape edgeFaces_, vertexFaces_;
  std::unordered_map<TopoDS_Shape, Names, TopTools_ShapeMapHasher, TopTools_ShapeMapHasher> names_;
  std::unordered_map<std::string, std::vector<int>> named_;  // the faces with a name
  std::unordered_map<std::string, std::vector<int>> cut_;    // the edges with a shortened name
  std::vector<std::vector<int>> facesOf_, edgesOf_;          // of each edge, of each face
  mutable std::vector<double> volumes_;  // of each face, from 1: its part of the volume; NaN: not known yet
  mutable gp_Pnt origin_;                // the point those are reckoned from; near the solid, or they are inexact
  size_t unnamed_ = 0;
  double size_ = 1;  // the diagonal of its bounds
  gp_Pnt middle_;    // and their middle
};

using SolidPtr = std::shared_ptr<const Solid>;

}  // namespace aiocad::part
