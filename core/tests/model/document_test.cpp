// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>

#include "document/document.h"
#include "error.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

EntityId addBox(Document& d, double w = 10) {
  d.begin("Add box");
  const EntityId id = d.create("column");
  d.set(id, "width", w);
  d.commit();
  return id;
}

ErrorKind kindOfError(const std::function<void()>& f) {
  try {
    f();
  } catch (const Error& e) {
    return e.kind();
  }
  ADD_FAILURE() << "no error thrown";
  return ErrorKind::Internal;
}

}  // namespace

TEST(Document, NewDocumentHasSettingsAndLayerZero) {
  Document d;
  ASSERT_EQ(d.size(), 2u);
  EXPECT_EQ(d.get(kDocumentEntity)->type, "document");
  EXPECT_EQ(std::get<std::string>(d.get(kDocumentEntity)->props.at("units")), "mm");
  EXPECT_EQ(d.get(kDefaultLayer)->name, "0");
  EXPECT_EQ(d.revision(), 0u);
  EXPECT_FALSE(d.dirty());
  EXPECT_FALSE(d.canUndo());
}

TEST(Document, CreateUsesDefaultsAutoNameAndCurrentLayer) {
  Document d;
  const EntityId a = addBox(d);
  const EntityId b = addBox(d);
  const Entity box = *d.get(a);
  EXPECT_EQ(box.name, "");  // plan objects have none of their own; bodies and layers do
  d.begin("bodies");
  const EntityId one = d.create("body"), two = d.create("body");
  EXPECT_EQ(d.getPending(one)->name, "Body 1");
  EXPECT_EQ(d.getPending(two)->name, "Body 2");
  d.abort();
  EXPECT_DOUBLE_EQ(std::get<double>(box.props.at("width")), 10);
  EXPECT_DOUBLE_EQ(std::get<double>(box.props.at("depth")), 300);
  EXPECT_EQ(std::get<Ref>(box.props.at("layer")).id, kDefaultLayer);
  EXPECT_EQ(d.list("column"), (std::vector<EntityId>{a, b}));
  EXPECT_EQ(d.revision(), 2u);
  EXPECT_TRUE(d.dirty());
  EXPECT_EQ(d.undoLabel(), "Add box");
}

TEST(Document, IdsAreNeverReused) {
  Document d;
  const EntityId a = addBox(d);
  d.undo();
  const EntityId b = addBox(d);
  EXPECT_GT(b, a);
  d.begin("aborted");
  const EntityId c = d.create("column");
  d.abort();
  EXPECT_GT(addBox(d), c);
}

TEST(Document, AnEditCanGoOnAndBeTakenBackForGood) {
  Document d;
  const EntityId other = addBox(d);
  const auto start = d.snapshot();
  const uint64_t before = d.lastEdit();
  const EntityId id = addBox(d, 10);
  const uint64_t edit = d.lastEdit();
  EXPECT_NE(edit, before);
  const std::string label = d.undoLabel();
  const auto width = [&](EntityId which, double w, uint64_t on) {
    d.begin("Change width");
    if (on) d.continueEdit(on);
    d.set(which, "width", w);
    d.commit();
  };
  for (double w : {11.0, 12.0, 13.0}) width(id, w, edit);
  width(other, 99, edit);
  EXPECT_EQ(d.lastEdit(), edit);
  EXPECT_EQ(d.undoLabel(), label);
  const auto after = d.snapshot();
  d.undo();
  EXPECT_EQ(d.snapshot(), start);
  EXPECT_EQ(d.lastEdit(), before);
  d.redo();
  EXPECT_EQ(d.snapshot(), after);
  EXPECT_EQ(d.lastEdit(), edit);

  // Only the last edit goes on.
  width(id, 20, 0);
  EXPECT_NE(d.lastEdit(), edit);
  EXPECT_EQ(kindOfError([&] { width(id, 21, edit); }), ErrorKind::State);
  d.abort();
  EXPECT_EQ(kindOfError([&] { d.continueEdit(edit); }), ErrorKind::State);  // nothing is open
  EXPECT_EQ(kindOfError([&] { d.discardEdit(edit); }), ErrorKind::State);

  // Back at what it was, there is nothing left to undo, and the file is as saved.
  d.undo();
  d.markSaved();
  width(id, 30, 0);
  EXPECT_TRUE(d.dirty());
  width(id, 13, d.lastEdit());
  EXPECT_EQ(d.lastEdit(), edit);
  EXPECT_FALSE(d.dirty());

  // For good: nothing to redo.
  d.discardEdit(edit);
  EXPECT_EQ(d.snapshot(), start);
  EXPECT_FALSE(d.canRedo());
  EXPECT_TRUE(d.dirty());
}

TEST(Document, UndoRedoRestoreExactState) {
  Document d;
  const EntityId id = addBox(d, 10);
  const auto afterAdd = d.snapshot();
  d.begin("Change width");
  d.set(id, "width", 25.0);
  d.rename(id, "Lid");
  d.commit();
  const auto afterEdit = d.snapshot();

  d.undo();
  EXPECT_EQ(d.snapshot(), afterAdd);
  d.undo();
  EXPECT_FALSE(d.get(id));
  EXPECT_FALSE(d.canUndo());
  d.redo();
  d.redo();
  EXPECT_EQ(d.snapshot(), afterEdit);
  EXPECT_FALSE(d.canRedo());

  d.undo();
  EXPECT_EQ(d.redoLabel(), "Change width");
  addBox(d);  // a new edit clears the redo stack
  EXPECT_FALSE(d.canRedo());
  EXPECT_EQ(kindOfError([&] { d.redo(); }), ErrorKind::State);
}

TEST(Document, InvalidCommitChangesNothing) {
  Document d;
  const EntityId id = addBox(d);
  const auto before = d.snapshot();
  const uint64_t rev = d.revision();
  for (double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                     2 * kMaxLength}) {
    d.begin("bad");
    d.set(id, "width", bad);
    EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument) << bad;
    EXPECT_FALSE(d.inTransaction());
  }
  EXPECT_EQ(d.snapshot(), before);
  EXPECT_EQ(d.revision(), rev);
  EXPECT_EQ(d.undoLabel(), "Add box");
}

TEST(Document, PropertyChecksAtSetTime) {
  Document d;
  const EntityId id = addBox(d);
  d.begin("x");
  EXPECT_EQ(kindOfError([&] { d.set(id, "width", std::string("wide")); }), ErrorKind::InvalidArgument);
  EXPECT_EQ(kindOfError([&] { d.set(id, "colour_of_sky", 1.0); }), ErrorKind::NotFound);
  EXPECT_EQ(kindOfError([&] { d.set(999, "width", 1.0); }), ErrorKind::NotFound);
  EXPECT_EQ(kindOfError([&] { d.create("teapot"); }), ErrorKind::InvalidArgument);
  EXPECT_EQ(kindOfError([&] { d.create("document"); }), ErrorKind::InvalidArgument);
  d.abort();
}

TEST(Document, ReferenceAndLayerRules) {
  Document d;
  const EntityId box = addBox(d);

  d.begin("remove used layer");
  d.remove(kDefaultLayer);
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);  // used by the box and settings

  d.begin("ref to a box");
  d.set(box, "layer", Ref{box});
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);

  d.begin("ref to nothing");
  d.set(box, "layer", Ref{12345});
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);

  d.begin("duplicate layer");
  const EntityId l = d.create("layer", "0");
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);
  (void)l;

  d.begin("remove settings");
  EXPECT_EQ(kindOfError([&] { d.remove(kDocumentEntity); }), ErrorKind::InvalidArgument);
  d.abort();

  d.begin("bad units");
  d.set(kDocumentEntity, "units", std::string("furlong"));
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);

  // Moving everything to a new layer makes "0" removable.
  d.begin("move to walls");
  const EntityId walls = d.create("layer", "Walls");
  d.set(box, "layer", Ref{walls});
  d.set(kDocumentEntity, "current_layer", Ref{walls});
  d.remove(kDefaultLayer);
  d.commit();
  EXPECT_FALSE(d.get(kDefaultLayer));

  d.begin("remove last layer");
  d.remove(box);
  d.set(kDocumentEntity, "current_layer", Ref{walls});
  d.remove(walls);
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::InvalidArgument);
}

TEST(Document, TransactionRules) {
  Document d;
  EXPECT_EQ(kindOfError([&] { d.set(kDefaultLayer, "visible", false); }), ErrorKind::State);
  EXPECT_EQ(kindOfError([&] { d.commit(); }), ErrorKind::State);
  d.begin("a");
  EXPECT_EQ(kindOfError([&] { d.begin("b"); }), ErrorKind::State);
  EXPECT_EQ(kindOfError([&] { d.undo(); }), ErrorKind::State);
  d.set(kDefaultLayer, "visible", true);  // unchanged value
  d.commit();
  EXPECT_EQ(d.revision(), 0u);  // empty transactions are not recorded
  EXPECT_FALSE(d.canUndo());
}

TEST(Document, PendingStateIsPrivateUntilCommit) {
  Document d;
  d.begin("add");
  const EntityId id = d.create("column", "Pending");
  EXPECT_FALSE(d.get(id));
  ASSERT_TRUE(d.getPending(id));
  EXPECT_EQ(d.getPending(id)->name, "Pending");
  d.commit();
  EXPECT_EQ(d.get(id)->name, "Pending");
}

TEST(Document, DirtyTracksUndoPosition) {
  Document d;
  addBox(d);
  d.markSaved();
  EXPECT_FALSE(d.dirty());
  d.undo();
  EXPECT_TRUE(d.dirty());
  d.redo();
  EXPECT_FALSE(d.dirty());
  d.markDirty();
  EXPECT_TRUE(d.dirty());
}

TEST(Document, ListenersAndChangeLog) {
  Document d;
  std::vector<std::pair<uint64_t, std::vector<EntityId>>> seen;
  const uint64_t token = d.addListener([&](uint64_t rev, const std::vector<EntityId>& ids) {
    seen.emplace_back(rev, ids);
  });
  const EntityId a = addBox(d);
  d.undo();
  d.removeListener(token);
  d.redo();
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[0], (std::pair<uint64_t, std::vector<EntityId>>{1, {a}}));
  EXPECT_EQ(seen[1].first, 2u);

  bool complete = false;
  EXPECT_EQ(d.changedSince(0, &complete), std::vector<EntityId>{a});
  EXPECT_TRUE(complete);
  EXPECT_TRUE(d.changedSince(d.revision(), &complete).empty());
  EXPECT_TRUE(complete);

  for (int i = 0; i < 1100; ++i) addBox(d);  // longer than the log
  d.changedSince(0, &complete);
  EXPECT_FALSE(complete);
}

TEST(Document, FromEntitiesRoundTripAndRejects) {
  Document d;
  addBox(d);
  addBox(d, 33);
  auto copy = Document::fromEntities(d.snapshot(), d.nextId());
  EXPECT_EQ(copy->snapshot(), d.snapshot());
  EXPECT_EQ(copy->nextId(), d.nextId());
  EXPECT_FALSE(copy->dirty());
  EXPECT_FALSE(copy->canUndo());

  auto ents = d.snapshot();
  EXPECT_EQ(kindOfError([&] { Document::fromEntities(ents, 2); }), ErrorKind::Format);  // next id too low
  auto dup = ents;
  dup.push_back(ents.back());
  EXPECT_EQ(kindOfError([&] { Document::fromEntities(dup, 100); }), ErrorKind::Format);
  auto badRef = ents;
  badRef.back().props["layer"] = Ref{77};
  EXPECT_EQ(kindOfError([&] { Document::fromEntities(badRef, 100); }), ErrorKind::Format);
  auto noSettings = std::vector<Entity>(ents.begin() + 1, ents.end());
  EXPECT_EQ(kindOfError([&] { Document::fromEntities(noSettings, 100); }), ErrorKind::Format);
  auto extraProp = ents;
  extraProp.back().props["sparkle"] = true;
  EXPECT_EQ(kindOfError([&] { Document::fromEntities(extraProp, 100); }), ErrorKind::Format);
}

TEST(Document, ConcurrentReadersSeeCommittedStates) {
  Document d;
  const EntityId id = addBox(d, 40);
  d.begin("both");
  d.set(id, "height", 40.0);  // equal before the reader starts, too
  d.commit();
  std::atomic<bool> stop{false};
  std::atomic<int> torn{0};
  std::atomic<int> reads{0};
  std::thread reader([&] {
    while (!stop) {
      auto e = d.get(id);
      const double w = std::get<double>(e->props.at("width"));
      const double h = std::get<double>(e->props.at("height"));
      if (w != h) ++torn;  // every commit sets both together
      ++reads;
    }
  });
  for (int i = 1; i < 2000; ++i) {
    d.begin("both");
    d.set(id, "width", double(i));
    d.set(id, "height", double(i));
    d.commit();
  }
  stop = true;
  reader.join();
  EXPECT_EQ(torn.load(), 0);
  EXPECT_GT(reads.load(), 0);
}

TEST(Document, RemoveListenerWaitsForRunningNotification) {
  Document d;
  std::atomic<bool> inside{false}, release{false}, removed{false};
  std::atomic<int> callsAfterRemove{0};
  const uint64_t token = d.addListener([&](uint64_t, const std::vector<EntityId>&) {
    if (removed) ++callsAfterRemove;
    inside = true;
    while (!release) std::this_thread::yield();
  });
  std::thread editor([&] {
    d.begin("edit");
    d.set(kDefaultLayer, "visible", false);
    d.commit();
  });
  while (!inside) std::this_thread::yield();
  std::thread remover([&] {
    d.removeListener(token);  // must block until the listener returns
    removed = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  EXPECT_FALSE(removed.load());
  release = true;
  editor.join();
  remover.join();
  EXPECT_TRUE(removed.load());
  d.begin("again");
  d.set(kDefaultLayer, "visible", true);
  d.commit();
  EXPECT_EQ(callsAfterRemove.load(), 0);

  // Removing from inside a listener doesn't deadlock.
  uint64_t self = 0;
  int calls = 0;
  self = d.addListener([&](uint64_t, const std::vector<EntityId>&) {
    ++calls;
    d.removeListener(self);
  });
  d.begin("x");
  d.set(kDefaultLayer, "locked", true);
  d.commit();
  d.undo();
  EXPECT_EQ(calls, 1);
}
