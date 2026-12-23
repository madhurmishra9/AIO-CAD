// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes feature trees (ADR-021): sketches on a coarse grid (so faces and edges meet often), then
// features on whatever faces and edges there are, changed numbers, suppressed and moved steps, the
// rollback bar, deletions and undo, in any order. A feature may fail, with a message; but then its
// body is as before it, and every solid there is must be sound: by OCCT's full check, not only the
// one of what changed. Building only what changed must give what building everything gives, and
// every face and edge must be found again by its own reference.
// Needs OCCT, so it isn't in the model-only build.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include "document/document.h"
#include "document/steps.h"
#include "error.h"
#include "part/build.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {

struct Reader {
  const uint8_t* p;
  size_t n;
  uint8_t byte() { return n ? (--n, *p++) : 0; }
  bool more() const { return n > 0; }
  double coord() { return (byte() % 16) * 5.0 - 40; }
  double size() { return 1 + (byte() % 40); }
  template <class T>
  const T& of(const std::vector<T>& v) { return v[byte() % v.size()]; }
};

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
  const auto references = [&](EntityId body, TopAbs_ShapeEnum kind, int most) {
    const Solid& s = *state->bodies.at(body);
    const auto& all = kind == TopAbs_FACE ? s.faces() : s.edges();
    doc::Shapes out;
    for (int i = 0; i < most; ++i) {
      const ShapeRef x = s.refer(all(1 + r.byte() % all.Extent()), body);
      if (std::find(out.begin(), out.end(), x) == out.end()) out.push_back(x);
    }
    return out;
  };
  const auto bodies = [&] {
    std::vector<EntityId> out;
    for (const auto& [id, _] : state->bodies) out.push_back(id);
    return out;
  };
  constexpr int kEdits = 12;  // each builds twice
  for (int i = 0; i < kEdits && r.more(); ++i) {
    change([&] {
      const auto solid = bodies();
      const auto steps = doc::steps::inOrder(d);
      const uint8_t what = r.byte() % 16;
      if (what < 7 || solid.empty()) {  // a sketch and what is made of it
        const EntityId sketch = d.create("sketch");
        const uint8_t on = r.byte();
        if (!solid.empty() && on % 2) {
          d.set(sketch, "plane", std::string("face"));
          d.set(sketch, "face", references(r.of(solid), TopAbs_FACE, 1));
        } else {
          d.set(sketch, "plane", std::string(on % 8 < 4 ? "xy" : on % 8 < 6 ? "xz" : "yz"));
          d.set(sketch, "offset", r.coord());
        }
        for (int k = 0, n = 1 + r.byte() % 3; k < n; ++k) {
          const double x = r.coord(), y = r.coord();
          if (r.byte() % 2) {
            const EntityId c = d.create("circle");
            d.set(c, "owner", doc::Ref{sketch});
            d.set(c, "centre", doc::Point{x, y});
            d.set(c, "radius", r.size() / 2);
          } else {
            const EntityId c = d.create("polyline");
            const double w = 5 * (1 + r.byte() % 12), h = 5 * (1 + r.byte() % 12);
            const double bulge = r.byte() % 4 ? 0 : 0.5;
            d.set(c, "owner", doc::Ref{sketch});
            d.set(c, "vertices", doc::Points{{x, y, bulge}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}});
            d.set(c, "closed", true);
          }
        }
        const bool turned = r.byte() % 4 == 0;
        const uint8_t how = r.byte();
        const EntityId body = solid.empty() || how % 8 == 0 ? d.create("body") : r.of(solid);
        const EntityId f = d.create(turned ? "revolve" : "extrude");
        const char* const results[] = {"add", "cut", "cut", "keep", "add"};
        d.set(f, "sketch", doc::Ref{sketch});
        d.set(f, "body", doc::Ref{body});
        d.set(f, "result", std::string(state->bodies.contains(body) ? results[how % 5] : "new"));
        d.set(f, "reverse", r.byte() % 2 == 1);
        if (turned) {
          d.set(f, "axis", std::string(r.byte() % 2 ? "x" : "y"));
          d.set(f, "angle", r.byte() % 2 ? 360.0 : 10.0 + r.byte());
        } else {
          d.set(f, "length", r.size());
          const uint8_t e = r.byte() % 8;
          if (e == 1) d.set(f, "extent", std::string("symmetric"));
          if (e == 2) d.set(f, "extent", std::string("through"));
          if (e == 3 && !solid.empty()) {
            d.set(f, "target", references(r.of(solid), TopAbs_FACE, 1));
            d.set(f, "extent", std::string("to_face"));
          }
        }
      } else if (what < 10) {
        const EntityId body = r.of(solid);
        const bool round = what != 9;
        const auto edges = references(body, TopAbs_EDGE, 1 + r.byte() % 4);
        const EntityId f = d.create(round ? "fillet" : "chamfer");
        d.set(f, "body", doc::Ref{body});
        d.set(f, "edges", edges);
        d.set(f, round ? "radius" : "distance", r.size() / 4);
      } else if (what == 10) {
        const EntityId body = r.of(solid);
        const auto faces = references(body, TopAbs_FACE, 1 + r.byte() % 2);
        const EntityId f = d.create("shell");
        d.set(f, "body", doc::Ref{body});
        d.set(f, "faces", faces);
        d.set(f, "thickness", r.size() / 8);
      } else if (what == 11 && solid.size() > 1) {
        const EntityId f = d.create("combine");
        d.set(f, "body", doc::Ref{solid[0]});
        d.set(f, "tool", doc::Ref{solid[1]});
        d.set(f, "result", std::string(r.byte() % 2 ? "add" : "cut"));
        d.set(f, "keep_tool", r.byte() % 2 == 1);
      } else if (what == 12) {
        for (const EntityId id : steps) {  // a number of the first step that has one from there on
          const auto e = d.get(id);
          if (r.byte() % 2) continue;
          for (const char* p : {"length", "radius", "thickness", "offset", "angle"}) {
            if (e->props.contains(p)) return d.set(id, p, r.size());
          }
        }
      } else if (what == 13) {
        const EntityId id = r.of(steps);
        d.set(id, "suppressed", !std::get<bool>(d.get(id)->props.at("suppressed")));
      } else if (what == 14) {
        const uint8_t k = r.byte();
        if (k % 2) {
          doc::steps::rollTo(d, k % 4 == 1 ? doc::kNoEntity : r.of(steps));
        } else {
          const EntityId step = r.of(steps);
          doc::steps::move(d, step, r.of(steps));
        }
      } else {
        doc::steps::remove(d, {r.of(steps)});
      }
    });
    if (r.byte() % 8 == 0 && d.canUndo()) {
      d.undo();
      state = builder.build(d.snapshot());
      check(*state, *Builder().build(d.snapshot()));
    }
  }
  return 0;
}
