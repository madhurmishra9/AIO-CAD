// SPDX-License-Identifier: GPL-3.0-or-later
// Builds the solids of a document from its steps (ADR-021). Steps whose inputs didn't change since
// the last build aren't run again. A step that fails is skipped and says why; the rest go on.
#pragma once

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "geom/mesh_data.h"
#include "media/picture.h"
#include "part/assembly.h"
#include "part/features.h"
#include "part/sketch.h"
#include "part/solid.h"
#include "sheet/part_view.h"
#include "progress.h"

namespace aiocad::part {

struct SketchState {
  Frame frame;
  std::vector<SketchCurve> curves;
  Areas areas;
  std::map<EntityId, doc::Entity> entities;  // what is drawn on it
};
using SketchPtr = std::shared_ptr<const SketchState>;

struct StepState {
  EntityId id = 0;
  std::string type;
  enum Status { Built, Failed, Suppressed, NotReached } status = NotReached;
  // Why it failed; of a sketch that is built, what is wrong with it all the same.
  std::string message;
  // The property with the references that failed, and which of them; or "" and none.
  std::string property;
  std::vector<size_t> bad;
  EntityId body = 0;       // what it works on
  SolidPtr before, after;  // that body around this step; null: it has no solid yet
  SketchPtr sketch;        // of a sketch
  std::map<EntityId, SolidPtr> bodies;  // of a sketch: every body as it finds them
};

// What a revolve turns about: "x" or "y" of the sketch, or a line on it. Nothing if that is gone.
std::optional<gp_Ax1> axisOf(const SketchState& sketch, const std::string& axis, EntityId line);

// A body to show and to pick from, without OCCT. Or a sketch: its areas are the faces (kind "area"),
// its curves the edges (kind "curve", of the curve's entity, named "" or "s2" for a segment).
struct BodyMesh {
  geom::Mesh mesh;                       // faces and edges in the order of these:
  std::vector<ShapeRef> faces, edges;    // references to them
  std::vector<bool> cut;                 // of a cut one: which faces are where it was cut
};
using BodyMeshPtr = std::shared_ptr<const BodyMesh>;

// A mesh from a file (entity `mesh`), where it is placed. To pick it is to pick a "body" with its id.
struct FileMesh {
  BodyMeshPtr shown;    // null: it can't be read
  std::string message;  // and why
  double area = 0, volume = 0;  // volume: if it is closed
  std::array<double, 3> centre{};
  bool closed = false;
};
using FileMeshPtr = std::shared_ptr<const FileMesh>;
// The document's files by their checksum; null: it isn't there.
using Files = std::function<media::FilePtr(const std::string&)>;

// The bodies and meshes as a plane cuts them open, on screen only (Engine::setSection).
struct SectionPlane {
  std::array<double, 3> point{}, normal{};  // what is on the side the normal points to is gone
  bool operator==(const SectionPlane&) const = default;
};
struct SectionState {
  SectionPlane plane;
  EntityId assembly = 0;                   // the one that shows; its instances are the "bodies" then
  std::map<EntityId, SolidPtr> bodies;     // what is left of them; those that are gone aren't here
  std::map<EntityId, BodyMeshPtr> meshes;  // the same, with those of files
  std::string message;                     // what couldn't be cut, which then shows whole
};
using SectionPtr = std::shared_ptr<const SectionState>;

struct PartState {
  uint64_t revision = 0;         // of the document
  std::vector<StepState> steps;  // in their order
  std::map<EntityId, SolidPtr> bodies;
  std::map<EntityId, BodyMeshPtr> meshes;    // of the bodies and the meshes from files, from Engine
  std::map<EntityId, FileMeshPtr> files;     // the meshes from files, from Engine
  std::map<EntityId, BodyMeshPtr> sketches;  // of the sketches that are built
  // Curves that followed an edge they are projected from, what followed them, and instances that
  // their mates moved. The document has them where they were until Engine stores this.
  std::map<EntityId, doc::Entity> followed;
  // The sketch that is being drawn on (Engine::setSketch), and the bodies as it finds them.
  EntityId sketch = 0;
  std::map<EntityId, BodyMeshPtr> behind;
  std::map<EntityId, AssemblyPtr> assemblies;
  // The assembly that shows (Engine::setAssembly) and the meshes of its instances.
  EntityId assembly = 0;
  std::map<EntityId, BodyMeshPtr> placed;
  // Null: none is set, or it isn't there yet. While a new one is made, the last one.
  SectionPtr section;
  // What the views of parts on open sheets show (Engine::setSheets); those of an earlier state
  // until they are done. Null: there are none.
  sheet::PartViewsPtr views;
  const StepState* step(EntityId id) const;
};
using PartPtr = std::shared_ptr<const PartState>;

// The solid a reference is into: the body's, the instance's where that is, or what is left of it for
// where it is cut open. Null: none.
SolidPtr solidOf(const PartState& state, const ShapeRef& ref);

// Where something from a file is put, and the properties that say so.
Placement placementOf(const doc::Entity& e);
decltype(doc::Entity::props) placeOf(const doc::Entity& e);

// Does a document entity matter to its solids?
bool concernsParts(const doc::Entity& e);

// One thread at a time.
class Builder {
 public:
  explicit Builder(Files files = {}) : files_(std::move(files)) {}
  // `entities`: of the document (others than parts' are ignored). Throws Error(Cancelled); what was
  // built until then is kept for the next time.
  PartPtr build(const std::vector<doc::Entity>& entities, Progress* progress = nullptr);
  // How many operations the last build ran, for tests.
  size_t ran() const { return ran_; }

 private:
  struct Outcome {
    SolidPtr solid;
    std::string message, property;
    std::vector<size_t> bad;
  };
  using Props = decltype(doc::Entity::props);
  // A result and what it was made from: properties and other results, which are never changed.
  struct Memo {
    Props props;
    std::vector<std::shared_ptr<const void>> from;
    Outcome outcome;
  };
  template <class F>
  Outcome remember(EntityId step, int slot, Props props, std::vector<std::shared_ptr<const void>> from, F make);

  // The latest results of each operation, newest first: undo and redo find theirs again.
  static constexpr size_t kKept = 4;
  std::map<std::pair<EntityId, int>, std::deque<Memo>> memo_;
  std::map<EntityId, std::deque<SketchPtr>> sketches_;
  size_t ran_ = 0;
  Files files_;
};

}  // namespace aiocad::part
