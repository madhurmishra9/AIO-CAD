// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps a document's solids up to date on a thread of its own. An edit is stored at once and its
// solids follow; an edit made in the meantime cancels the build under way, whose finished steps
// are reused.
#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "document/document.h"
#include "geom/mesh_file.h"
#include "part/build.h"
#include "part/view.h"

namespace aiocad::part {

class Engine {
 public:
  // Runs on the engine's thread around every build: before it with what it adds, steps not in the
  // last finished one, and after it. OCCT can bring the whole program down, and this lets the next
  // start know what did.
  enum class Moment { BeforeAdding, Before, After };
  using Guard = std::function<void(Moment)>;

  explicit Engine(std::shared_ptr<doc::Document> document, Guard guard = {});
  // Cancels and waits for the thread.
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Which sketch is being drawn on (0: none): PartState::behind then has the bodies as it finds
  // them, without what comes after it.
  void setSketch(EntityId sketch);

  // Cuts all bodies and meshes open for the 3D view; nullopt: they show whole.
  void setSection(std::optional<SectionPlane> plane);

  // The assembly that shows in 3D (0: none, the bodies do): PartState::placed has its parts.
  void setAssembly(EntityId assembly);
  // Drags a part of an assembly, as far as its mates let it. Only the state shows it, until the
  // places in it are stored in the document; then, or to leave all as it was, nullopt.
  void setPull(std::optional<PartPull> pull);

  // The sheets whose views of parts are kept up to date, in PartState::views.
  void setSheets(std::vector<EntityId> sheets);
  // The same for other sheets, on this thread (exports): waits until the solids are up to date.
  // Throws Error(Cancelled).
  sheet::PartViewsPtr viewsOn(const std::vector<EntityId>& sheets, Progress* progress = nullptr);

  // The last finished build; never null.
  PartPtr state() const;
  // Is a newer one on its way?
  bool busy() const;
  double progress() const;
  // Until the solids are those of the document. False on timeout.
  bool waitIdle(std::chrono::milliseconds timeout) const;

  // Runs on the engine's thread, after every finished build.
  using Listener = std::function<void(const PartPtr&)>;
  uint64_t addListener(Listener fn);
  // Once this returns the listener isn't running and won't be called again (don't call it from one).
  void removeListener(uint64_t token);

  // Runs `f` on a state's shapes while nothing else uses OCCT on them: it keeps meshes inside
  // shapes, so even exports aren't plain reads.
  void exclusively(const std::function<void()>& f) const;

 private:
  void again();  // with mutex_ held: what is asked for changed
  void changed(const std::vector<EntityId>& ids);
  void run();
  sheet::PartViewsPtr drawViews(const std::vector<doc::Entity>& entities, const PartState& state,
                                const std::vector<EntityId>& sheets, Progress* progress);
  SectionPtr cutOpen(const PartState& state, const SectionPlane& plane, Progress* progress);
  template <class F>
  BodyMeshPtr meshOf(EntityId id, std::shared_ptr<const void> source, Progress* progress, F make);

  const std::shared_ptr<doc::Document> document_;
  const Guard guard_;
  uint64_t token_ = 0;

  mutable std::mutex mutex_;  // everything below up to work_
  mutable std::condition_variable wake_;
  EntityId sketch_ = 0, assembly_ = 0;
  std::optional<PartPull> pull_;
  std::optional<SectionPlane> section_;
  std::vector<EntityId> sheets_;
  bool wanted_ = false, building_ = false, stop_ = false;
  std::shared_ptr<Progress> progress_;
  PartPtr state_ = std::make_shared<const PartState>();
  std::thread thread_;  // started when there is something to build

  mutable std::mutex work_;
  Builder builder_;  // on the thread
  Views views_;
  struct Meshed {
    std::shared_ptr<const void> source;  // what it was made from: never changed
    EntityId id;
    BodyMeshPtr mesh;
  };
  std::deque<Meshed> meshed_;  // on the thread: the latest, newest first
  // On the thread: the meshes from files, as they are in them and as they are placed.
  struct RawFile {
    std::shared_ptr<const geom::Triangles> triangles;  // null: it can't be read
    std::string message;
  };
  std::map<std::string, RawFile> raw_;  // by checksum and format
  std::map<EntityId, std::pair<decltype(doc::Entity::props), FileMeshPtr>> placedFiles_;
  Assembler assembler_;
  struct Placed {
    std::shared_ptr<const void> source;  // the body's mesh or solid
    solver::Place at;
    BodyMeshPtr mesh;
    SolidPtr solid;
  };
  std::map<EntityId, Placed> placed_;        // by instance: meshes, for the 3D view
  std::map<EntityId, Placed> placedSolids_;  // and solids, for sheets
  struct Opened {
    std::shared_ptr<const void> source;
    SectionPlane plane;
    solver::Place at;
    SolidPtr solid;
    BodyMeshPtr mesh;  // null: nothing is left
    std::string message;
  };
  std::map<EntityId, Opened> opened_;  // on the thread
  std::map<EntityId, std::pair<SolidPtr, double>> volumes_;  // under work_
  std::map<EntityId, FileMeshPtr> filesOf(const std::vector<doc::Entity>& entities, Progress* progress);

  std::mutex listenerMutex_;
  std::map<uint64_t, Listener> listeners_;
  uint64_t nextListener_ = 1;
};

}  // namespace aiocad::part
