// SPDX-License-Identifier: GPL-3.0-or-later
// The document: entities with stable ids, edited only through transactions, with unlimited
// undo/redo (docs/ARCHITECTURE.md, "Document model").
//
// Threading: reads (get, list, ...) are safe from any thread and see committed state only.
// Edits come from one thread at a time (the UI); a transaction collects changes privately and
// applies them atomically on commit. Listeners run on the thread that committed, after all locks
// are released.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "document/schema.h"
#include "document/value.h"
#include "media/picture.h"

namespace aiocad::doc {

class RuleError;  // document/constraints.h
struct RuleView;

// One entity's state before and after a transaction; nullopt = did not exist.
struct Change {
  EntityId id = kNoEntity;
  std::optional<Entity> before;
  std::optional<Entity> after;
};

struct Transaction {
  std::string label;
  std::vector<Change> changes;
  uint64_t seq = 0;  // unique per committed transaction, for dirty tracking
  uint64_t edit = 0;  // the same for as long as it can be undone (lastEdit)
};

// What a save writes: a consistent copy plus the undo position it represents.
struct SaveSnapshot {
  std::vector<Entity> entities;  // ascending ids
  EntityId nextId = 1;
  uint64_t seq = 0;  // pass to markSavedAt() once the file is safely written
  std::vector<media::PicturePtr> pictures;  // those its images show
  std::vector<media::FilePtr> files;        // those its imported parts and meshes come from
};

// Checks one entity against its type: properties, ranges, UTF-8, expressions and references,
// which `find` resolves (nullptr: missing). Throws Error(InvalidArgument). Document runs it on
// every entity a transaction touches; importers use it to keep what can't be represented raw.
void validateEntity(const Entity& e, const std::function<const Entity*(EntityId)>& find);

constexpr size_t kMaxPictures = 5000;
constexpr size_t kMaxFiles = 500;

class Document {
 public:
  // A new document: the settings entity and layer "0".
  Document();
  // A document from stored entities (the file loader). Validates everything; throws
  // Error(Format) on any problem. The result has empty history and is not dirty.
  static std::unique_ptr<Document> fromEntities(std::vector<Entity> entities, EntityId nextId);

  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;

  // --- reading (any thread)
  std::optional<Entity> get(EntityId id) const;
  std::vector<EntityId> list(std::string_view type = {}) const;
  // What is on a sketch, in a block, or with kNoEntity in the drawing. A constraint is where the
  // objects it joins are.
  std::vector<EntityId> listIn(std::string_view type, EntityId space) const;  // ascending ids
  // Does a constraint or driving dimension hold this entity?
  bool constrained(EntityId id) const;
  // Does a hatch follow its boundary? Free for anything else.
  HatchState hatchState(EntityId id) const;
  std::vector<Entity> snapshot() const;                           // all entities, ascending ids
  bool anythingAttached() const;  // constraints, dimensions or hatches on objects (committed)
  size_t size() const;
  EntityId nextId() const;
  uint64_t revision() const;  // increments on every commit, undo and redo
  bool dirty() const;
  SaveSnapshot snapshotForSave() const;
  void markSaved();  // the current state is what's on disk
  // The state of `snap` is on disk; the document stays dirty if it changed since.
  void markSavedAt(uint64_t seq);
  void markDirty();  // e.g. restored from a recovery file
  // Pictures, by their checksum. They are no part of an edit: one that no image shows any more stays
  // for undo, and is left out when saving. From any thread. Throws Error(State) if there are too many.
  std::string addPicture(media::PicturePtr picture);
  media::PicturePtr picture(const std::string& id) const;  // null: it was missing or damaged in the file
  // The same for the files that parts and meshes were imported from.
  std::string addFile(media::FilePtr file);
  media::FilePtr file(const std::string& id) const;
  void takePictures(const Document& from);  // and files
  // Copies those of another document's fonts that this one's texts now ask for (in a transaction;
  // their files come with takePictures or addFile).
  void takeFonts(const std::vector<Entity>& from);

  // --- editing (one thread at a time)
  void begin(std::string label);
  EntityId create(std::string_view type, std::string name = {});
  // Sets a property; a typed value replaces any expression bound to it.
  void set(EntityId id, std::string_view prop, Value value);
  // Binds a number property to an expression (ADR-018), or unbinds it ("" text). The value is
  // computed on commit, and recomputed whenever a variable it uses changes. Throws
  // expr::ExprError on a syntax error.
  void setExpression(EntityId id, std::string_view prop, std::string text);
  void rename(EntityId id, std::string name);
  void remove(EntityId id);
  // Computes expressions, moves geometry so that constraints hold and attached dimensions follow,
  // validates the result and applies it. On failure nothing changes, the transaction is discarded
  // and an Error is thrown (InvalidArgument; Conflict or Redundant for constraints: ruleErrors()).
  // It may run on another thread than the edits: until it returns, reads see the state before it
  // and edits are refused (State).
  void commit(const std::function<bool()>& cancelled = {});
  // In the open transaction: refuse new constraints and driving dimensions that say nothing new.
  void strictRules();
  // In the open transaction: this entity is wanted exactly as it is then (it was moved as a whole).
  // Otherwise constraints may also move the parts of an edited entity that the edit left alone.
  void keepExact(EntityId id);
  // In the open transaction: a constraint had to go, or a dimension stopped driving, because of
  // what else was edited (not because it was deleted itself).
  void countLostRule();
  // How many did in the last commit.
  size_t lostRules() const;
  // Throws `e`, and ruleErrors() names its constraints.
  [[noreturn]] void refuse(const RuleError& e);
  // The document with the open transaction applied. Valid until the next change.
  RuleView pendingView() const;
  // The constraints and dimensions named by the last commit that failed because of them.
  std::vector<EntityId> ruleErrors() const;
  void abort();
  // Curves that followed the part after it was rebuilt, and what followed them: adds them to the
  // last transaction, so that they are undone with the edit that moved them. Later: nothing
  // changed, as the document is being edited or no longer at `revision`. Refused: it would be
  // invalid. From any thread.
  enum class Amended { Done, Later, Refused };
  Amended amend(const std::map<EntityId, Entity>& moved, uint64_t revision);
  bool inTransaction() const;
  // In the open transaction: it goes on with that edit, as one undo step, instead of being the
  // next. (A feature is tried out while its sizes are chosen.) Throws Error(State) if that isn't
  // the last edit.
  void continueEdit(uint64_t edit);
  // Reads inside the open transaction (pending state), e.g. to show a just-created entity.
  std::optional<Entity> getPending(EntityId id) const;
  std::vector<EntityId> listPending(std::string_view type = {}) const;  // ascending ids

  // --- history
  bool canUndo() const;
  bool canRedo() const;
  std::string undoLabel() const;
  std::string redoLabel() const;
  void undo();  // throws Error(State) if nothing to undo or a transaction is open
  void redo();
  // What undo() takes back, or 0. The same after what continues it or follows from it (amend).
  uint64_t lastEdit() const;
  // Undoes that edit for good: redo doesn't bring it back. Throws Error(State) if it isn't the last.
  void discardEdit(uint64_t edit);

  // --- notifications
  using Listener = std::function<void(uint64_t revision, const std::vector<EntityId>& changed)>;
  uint64_t addListener(Listener fn);
  // Once this returns the listener won't be called again (it waits for notifications in progress,
  // unless called from inside a listener).
  void removeListener(uint64_t token);
  // Entities changed after `revision`. *complete is false if the log no longer reaches back that
  // far (the caller should then treat everything as changed).
  std::vector<EntityId> changedSince(uint64_t revision, bool* complete) const;

 private:
  struct Pending {
    Pending() : strictRules(false) {}  // (a default member value here isn't portable in an optional)
    std::string label;
    std::map<EntityId, std::optional<Entity>> touched;  // pending state of each touched entity
    std::set<EntityId> attached;  // those of `touched` that can be on others: they have anchors
    std::set<EntityId> edited;  // touched through the public API (not by expression updates)
    bool strictRules;
    std::set<EntityId> rigid;   // keepExact()
    size_t lost = 0;            // countLostRule()
    uint64_t continues = 0;     // continueEdit()
  };

  const Entity* lookup(EntityId id) const;       // pending state if touched, else committed
  Entity& touch(EntityId id);                    // copy into the pending set; throws NotFound
  void validate(const Pending& p) const;         // throws InvalidArgument
  void resolveExpressions(Pending& p) const;     // computes variables and bound properties
  void dropLostAnchors(Pending& p) const;        // what was attached to something that is gone
  RuleView viewOf(const Pending& p, bool committing = true) const;       // entities_ with p applied
  void keepRules(Pending& p, const std::function<bool()>& cancelled) const;  // constraints (ADR-020)
  void followGeometry(Pending& p) const;         // attached dimensions
  // What was on a sheet or view that is gone goes too, and views follow the ones they belong to.
  void followSheets(Pending& p) const;
  void followGroups(Pending& p) const;
  void index(const Entity& e, bool add);         // keeps holders_ and constraints_
  void applyLocked(const std::vector<Change>& changes, bool forward);
  void notify(uint64_t revision, const std::vector<EntityId>& changed);
  uint64_t currentSeq() const;

  mutable std::shared_mutex mutex_;  // committed state below
  std::map<EntityId, Entity> entities_;
  std::map<EntityId, std::set<EntityId>> holders_;  // entity -> what is attached to it (ADR-020)
  size_t constraints_ = 0;                          // how many constraints and driving dimensions
  EntityId nextId_ = 1;
  uint64_t revision_ = 0;
  std::map<std::string, media::PicturePtr> pictures_;
  std::map<std::string, media::FilePtr> files_;
  static void merge(Transaction& into, std::vector<Change> later);
  void undoLast(uint64_t edit, bool forGood);
  std::vector<Transaction> undo_;
  std::vector<Transaction> redo_;
  uint64_t seqCounter_ = 0;
  uint64_t savedSeq_ = 0;
  std::deque<std::pair<uint64_t, std::vector<EntityId>>> changeLog_;

  mutable std::recursive_mutex editMutex_;  // serialises edit calls; guards pending_
  std::optional<Pending> pending_;
  std::vector<EntityId> ruleErrors_;
  size_t lostRules_ = 0;
  bool committing_ = false;  // a commit is running: edits are refused, entities_ doesn't change

  std::mutex listenerMutex_;
  std::condition_variable listenerIdle_;
  int notifying_ = 0;  // notifications in progress
  std::map<uint64_t, Listener> listeners_;
  uint64_t nextListener_ = 1;
};

}  // namespace aiocad::doc
