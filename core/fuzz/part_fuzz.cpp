// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes feature trees (ADR-021; part_tree.h). A feature may fail, with a message; but then its
// body is as before it, and every solid there is must be sound: by OCCT's full check, not only the
// one of what changed. Building only what changed must give what building everything gives, and
// every face and edge must be found again by its own reference. A copy in another document must
// come out the same.
// Needs OCCT, so it isn't in the model-only build.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include "document/document.h"
#include "document/steps.h"
#include "error.h"
#include "part/build.h"
#include "part/insert.h"
#include "part_tree.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {

[[noreturn]] void wrong(const char* what, EntityId step) {
  std::fprintf(stderr, "part_fuzz: %s (step %llu)\n", what, static_cast<unsigned long long>(step));
  __builtin_trap();
}

void check(const PartState& state, const PartState& fresh) {
  for (size_t i = 0; i < state.steps.size(); ++i) {
    const StepState& s = state.steps[i];
    if (s.status == StepState::Failed && s.message.empty()) wrong("failed without a reason", s.id);
    if (s.status == StepState::Failed && s.after != s.before) wrong("failed and changed its body", s.id);
    if (s.status != fresh.steps.at(i).status) wrong("another outcome from nothing", s.id);
  }
  if (state.bodies.size() != fresh.bodies.size()) wrong("other bodies from nothing", 0);
  for (const auto& [id, solid] : state.bodies) {
    if (!sound(solid->shape())) wrong("a broken solid", id);
    const double v = volumeOf(solid->shape());
    // Faces taken over from the step before bring their part of the volume along.
    GProp_GProps careful;
    BRepGProp::VolumeProperties(solid->shape(), careful, 1e-5, false, false);
    if (std::abs(solid->volume() - careful.Mass()) > 1e-3 * v + 1e-3) {
      std::fprintf(stderr, "part_fuzz: %.9g by faces, %.9g as a whole\n", solid->volume(), careful.Mass());
      wrong("volumes of faces don't add up", id);
    }
    const Solid& other = *fresh.bodies.at(id);
    if (std::abs(volumeOf(other.shape()) - v) > 1e-6 * v) wrong("another volume from nothing", id);
    if (other.faces().Extent() != solid->faces().Extent()) wrong("other faces from nothing", id);
    if (solid->unnamed() != 0) wrong("a face without a name", id);
    for (const auto* all : {&solid->faces(), &solid->edges()}) {
      for (int i = 1; i <= all->Extent(); ++i) {
        const auto found = solid->find(solid->refer((*all)(i), id));
        bool there = false;
        for (const auto& f : found.shapes) there = there || f.IsSame((*all)(i));
        if (!there) wrong("a face or edge isn't found by its own reference", id);
      }
    }
  }
}

void checkCopy(doc::Document& d) {
  if (d.inTransaction()) d.abort();
  doc::steps::rollTo(d, 0);  // copies are of everything
  const PartsPtr parts = readParts({std::shared_ptr<void>(), &d});
  std::vector<EntityId> bodies;
  for (const auto& e : parts->entities) {
    if (e.type == "body") bodies.push_back(e.id);
    // Ids inside shortened names can't be changed.
    for (const auto& [_, v] : e.props) {
      const auto* shapes = std::get_if<doc::Shapes>(&v);
      if (shapes && std::any_of(shapes->begin(), shapes->end(), [](const auto& s) { return s.name.find('#') != std::string::npos; })) return;
    }
  }
  if (bodies.empty()) return;
  doc::Document to;
  to.begin("other ids");
  for (int k = 0; k < 95; ++k) to.create("point");
  to.commit();
  const std::vector<EntityId> as = insertParts(to, *parts, bodies);
  const PartPtr copy = Builder().build(to.snapshot());
  std::map<EntityId, EntityId> of;
  for (size_t i = 0; i < bodies.size(); ++i) of[bodies[i]] = as[i];
  std::vector<const StepState*> mine, theirs;
  for (const StepState& s : parts->state->steps) {
    if (s.body) mine.push_back(&s);
  }
  for (const StepState& s : copy->steps) {
    if (s.body) theirs.push_back(&s);
  }
  if (mine.size() != theirs.size()) wrong("a copy has other steps", 0);
  for (size_t i = 0; i < mine.size(); ++i) {
    if (mine[i]->type != theirs[i]->type || of.at(mine[i]->body) != theirs[i]->body) wrong("a copy's steps are in another order", mine[i]->id);
    if (mine[i]->status != theirs[i]->status) {
      std::fprintf(stderr, "part_fuzz: '%s', the copy '%s'\n", mine[i]->message.c_str(), theirs[i]->message.c_str());
      wrong("a copy comes out differently", mine[i]->id);
    }
  }
  for (const auto& [id, solid] : parts->state->bodies) {
    const double v = volumeOf(solid->shape());
    if (std::abs(volumeOf(copy->bodies.at(of.at(id))->shape()) - v) > 1e-6 * v) wrong("a copy has another volume", id);
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader r{data, size};
  doc::Document d;
  Builder builder;
  PartPtr state = builder.build(d.snapshot());
  const auto change = [&](auto&& f) {
    const auto before = d.snapshot();
    try {
      d.begin("fuzz");
      f();
      d.commit();
    } catch (const Error&) {
      if (d.inTransaction()) d.abort();
      if (d.snapshot() != before) wrong("a refused edit changed something", 0);
      return;
    }
    const PartPtr earlier = state;
    state = builder.build(d.snapshot());
    check(*state, *Builder().build(d.snapshot()));
    // What was made before is still used, and OCCT's operations may change what they are given.
    for (const auto& [id, solid] : earlier->bodies) {
      if (!sound(solid->shape())) wrong("an earlier solid was changed", id);
    }
  };
  constexpr int kEdits = 12;  // each builds twice
  makeTree(r, d, builder, state, kEdits, change, [&] { check(*state, *Builder().build(d.snapshot())); });
  checkCopy(d);
  return 0;
}
