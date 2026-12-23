// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes constraints (ADR-020): a small drawing on a coarse grid (so points meet and lines line up
// often), then constraints, driving dimensions, edits, drags and undo in any order. An edit either
// commits, and then every constraint holds and every number is finite, or it is refused with an
// aiocad::Error and changes nothing.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "document/anchors.h"
#include "document/constraints.h"
#include "document/document.h"
#include "document/drag.h"
#include "document/edit.h"
#include "document/infer.h"
#include "document/rule_state.h"
#include "document/suggest.h"
#include "error.h"

using namespace aiocad::doc;

namespace {

struct Reader {
  const uint8_t* p;
  size_t n;
  uint8_t byte() { return n ? (--n, *p++) : 0; }
  bool more() const { return n > 0; }
  // A 10 mm grid most of the time, sometimes a little off it.
  double coord() {
    const uint8_t k = byte();
    double v = (k % 16) * 10.0 - 80;
    if (k & 0x80) v += (int(byte()) - 128) / 64.0;
    return v;
  }
  double size() { return 1 + (byte() % 100); }
  Point point() {
    const double x = coord();
    return {x, coord()};
  }
};

void finite(const Entity& e) {
  for (const auto& [name, v] : e.props) {
    bool ok = true;
    if (const auto* d = std::get_if<double>(&v)) ok = std::isfinite(*d);
    if (const auto* q = std::get_if<Point>(&v)) ok = std::isfinite(q->x) && std::isfinite(q->y);
    if (const auto* vs = std::get_if<Points>(&v)) {
      for (const auto& w : *vs) ok = ok && std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.w);
    }
    if (!ok) __builtin_trap();
  }
}

void check(const Document& d) {
  const auto all = d.snapshot();
  std::map<EntityId, const Entity*> byId;
  for (const auto& e : all) byId[e.id] = &e;
  const RuleView view{[&](EntityId id) {
                        const auto it = byId.find(id);
                        return it == byId.end() ? nullptr : it->second;
                      },
                      {}};
  for (const auto& e : all) {
    finite(e);
    if ((e.type == "constraint" || e.type == "dimension") && isRule(e) && !ruleHolds(view, e.id)) __builtin_trap();
  }
}

// Runs one edit. True if it was committed.
template <class F>
bool change(Document& d, bool strict, F&& f) {
  const auto before = d.snapshot();
  try {
    d.begin("fuzz");
    if (strict) d.strictRules();
    f();
    d.commit();
  } catch (const aiocad::Error&) {
    if (d.inTransaction()) d.abort();
    if (d.snapshot() != before) __builtin_trap();
    return false;
  }
  check(d);
  return true;
}

const char* const kKinds[] = {"coincident", "point_on_curve", "horizontal", "vertical",   "parallel", "perpendicular",
                              "tangent",    "equal",          "concentric", "symmetric", "midpoint", "fixed"};
const char* const kDims[] = {"linear", "aligned", "angular", "radius", "diameter"};
const char* const kParts[] = {"", "start", "end", "centre", "mid", "v0", "v1", "v2", "s0", "s1", "s2"};
const char* const kGrips[] = {"start", "end", "centre", "mid", "radius", "v0", "v1", "v2"};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader r{data, size};
  Document d;
  std::vector<EntityId> shapes;
  const int count = 2 + r.byte() % 6;
  for (int i = 0; i < count; ++i) {
    EntityId id = kNoEntity;
    const bool made = change(d, false, [&] {
      switch (r.byte() % 6) {
        case 0:
        case 1:
        case 2:
          id = d.create("line");
          d.set(id, "start", r.point());
          d.set(id, "end", r.point());
          break;
        case 3:
          id = d.create("circle");
          d.set(id, "centre", r.point());
          d.set(id, "radius", r.size());
          break;
        case 4:
          id = d.create("arc");
          d.set(id, "centre", r.point());
          d.set(id, "radius", r.size());
          d.set(id, "start_angle", r.byte() * 1.5);
          d.set(id, "end_angle", r.byte() * 1.5);
          break;
        default: {
          id = d.create("polyline");
          Points v;
          for (int k = 0; k < 3; ++k) {
            const Point q = r.point();
            v.push_back({q.x, q.y, r.byte() % 4 == 0 ? 0.5 : 0});
          }
          d.set(id, "vertices", v);
          d.set(id, "closed", (r.byte() & 1) != 0);
        }
      }
    });
    if (made) shapes.push_back(id);
  }
  if (shapes.empty()) return 0;

  auto shape = [&] { return shapes[r.byte() % shapes.size()]; };
  auto anchors = [&](int n) {
    Anchors as;
    for (int i = 0; i < n; ++i) {
      const EntityId id = shape();
      as.push_back({id, kParts[r.byte() % std::size(kParts)]});
    }
    return as;
  };
  bool searched = false;
  for (int step = 0; step < 16 && r.more(); ++step) {
    switch (r.byte() % 10) {
      case 0:
      case 1:
      case 2: {  // a constraint that may or may not fit
        const char* kind = kKinds[r.byte() % std::size(kKinds)];
        const Anchors as = anchors(1 + r.byte() % 3);
        change(d, r.byte() & 1, [&] {
          const EntityId id = d.create("constraint");
          d.set(id, "kind", std::string(kind));
          d.set(id, "anchors", as);
        });
        break;
      }
      case 3: {  // one the app would offer
        std::vector<EntityId> pick{shape()};
        const EntityId other = shape();
        if (other != pick[0]) pick.push_back(other);
        const auto offers = suggestRules(d, pick);
        if (offers.empty()) break;
        const auto& s = offers[r.byte() % offers.size()];
        change(d, true, [&] {
          for (const auto& as : s.each) {
            const EntityId id = d.create("constraint");
            d.set(id, "kind", s.kind);
            d.set(id, "anchors", as);
          }
        });
        break;
      }
      case 4: {  // a driving dimension
        const char* kind = kDims[r.byte() % std::size(kDims)];
        const Anchors as = anchors(1 + r.byte() % 2);
        const double value = r.size();
        change(d, r.byte() & 1, [&] {
          const EntityId id = d.create("dimension");
          d.set(id, "kind", std::string(kind));
          d.set(id, "anchors", as);
          d.set(id, "driving", true);
          d.set(id, std::string(kind) == "angular" ? "angle" : "length", value);
        });
        break;
      }
      case 5: {  // move something
        const EntityId id = shape();
        const Point by = r.point();
        change(d, false, [&] { edit::transform(d, {id}, aiocad::geom2d::Affine::translate({by.x, by.y}), false); });
        break;
      }
      case 6: {  // drag a grip, and keep where it went
        const EntityId id = shape();
        const char* grip = kGrips[r.byte() % std::size(kGrips)];
        std::map<EntityId, Entity> last;
        try {
          RuleDrag drag(d, id, grip);
          for (int k = 0; k < 3; ++k) {
            const Point to = r.point();
            last = drag.move({to.x, to.y});
            for (const auto& [eid, e] : last) finite(e);
          }
        } catch (const aiocad::Error&) {
          break;
        }
        change(d, false, [&] {
          for (const auto& [eid, e] : last) {
            for (const auto& [name, v] : e.props) {
              if (d.get(eid)->props.at(name) != v) d.set(eid, name, v);
            }
          }
        });
        break;
      }
      case 7: {  // erase
        const EntityId id = shape();
        if (change(d, false, [&] { d.remove(id); })) std::erase(shapes, id);
        if (shapes.empty()) return 0;
        break;
      }
      case 8: {  // undo gives back what was there, and redo what came after
        if (!d.canUndo()) break;
        const auto after = d.snapshot();
        d.undo();
        check(d);
        d.redo();
        if (d.snapshot() != after) __builtin_trap();
        break;
      }
      default: {  // find constraints in it (once: slow under the sanitizers)
        if (searched) break;
        searched = true;
        for (const auto& rule : inferRules(d, shapes, {})) {
          change(d, true, [&] {
            const EntityId id = d.create("constraint");
            d.set(id, "kind", rule.kind);
            d.set(id, "anchors", rule.anchors);
          });
        }
      }
    }
  }
  const RuleState s = RuleStates().analyse(d);
  if (s.dof < 0 || !s.broken.empty()) __builtin_trap();
  for (const auto& g : s.glyphs) {
    if (!std::isfinite(g.at.x) || !std::isfinite(g.at.y)) __builtin_trap();
  }
  return 0;
}
