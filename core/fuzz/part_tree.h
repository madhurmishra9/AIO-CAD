// SPDX-License-Identifier: GPL-3.0-or-later
// Random feature trees for the part fuzzers: sketches on a coarse grid (so faces and edges meet
// often), then features on whatever faces and edges there are, changed numbers, suppressed and
// moved steps, the rollback bar, deletions and undo, in any order.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/steps.h"
#include "part/build.h"

namespace aiocad::part {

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

// Reads up to `edits` edits from `r`. `change` is given each of them to run in a transaction and
// keeps `state` up to date; `undone` is told of an undo.
template <class Change, class Undone>
void makeTree(Reader& r, doc::Document& d, Builder& builder, PartPtr& state, int edits, Change change, Undone undone) {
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
  // A sketch with one outline, or a path, or some points.
  enum Drawn { Outline, Path, Points };
  const auto sketched = [&](Drawn what, const std::string& plane, double offset) {
    const EntityId sketch = d.create("sketch");
    d.set(sketch, "plane", plane);
    d.set(sketch, "offset", offset);
    const auto own = [&](const char* type) {
      const EntityId id = d.create(type);
      d.set(id, "owner", doc::Ref{sketch});
      return id;
    };
    if (what == Outline && r.byte() % 2) {
      const EntityId c = own("circle");
      d.set(c, "centre", doc::Point{r.coord() / 4, r.coord() / 4});
      d.set(c, "radius", r.size() / 4);
    } else if (what == Outline) {
      const double w = r.size() / 4, h = r.size() / 4, bulge = r.byte() % 4 ? 0 : 0.5;
      const EntityId c = own("polyline");
      d.set(c, "vertices", doc::Points{{-w, -h, bulge}, {w, -h, 0}, {w, h, 0}, {-w, h, 0}});
      d.set(c, "closed", true);
    } else if (what == Path) {
      doc::Points p{{0, 0, 0}};
      for (int k = 0, n = 1 + r.byte() % 4; k < n; ++k) {
        p.back().w = r.byte() % 3 ? 0 : 0.3;
        p.push_back({r.coord(), r.coord(), 0});
      }
      const EntityId c = own("polyline");
      d.set(c, "vertices", p);
      d.set(c, "closed", r.byte() % 4 == 0);
    } else {
      for (int k = 0, n = 1 + r.byte() % 4; k < n; ++k) d.set(own("point"), "position", doc::Point{r.coord(), r.coord()});
    }
    return sketch;
  };
  const auto plane = [&] { return std::string(std::array{"xy", "xz", "yz"}[r.byte() % 3]); };
  const auto more = [&](EntityId body, uint8_t what, const std::vector<EntityId>& steps) {
    const auto joined = [&](EntityId f) {
      const bool fresh = r.byte() % 4 == 0;
      const EntityId on = fresh ? d.create("body") : body;
      d.set(f, "body", doc::Ref{on});
      d.set(f, "result", std::string(fresh ? "new" : r.byte() % 2 ? "add" : "cut"));
    };
    if (what == 0) {
      const EntityId at = sketched(Points, plane(), r.coord()), f = d.create("hole");
      d.set(f, "sketch", doc::Ref{at});
      d.set(f, "body", doc::Ref{body});
      const uint8_t how = r.byte();
      d.set(f, "diameter", r.size() / 4);
      d.set(f, "head_diameter", r.size() / 2);
      d.set(f, "head_depth", r.size() / 8);
      d.set(f, "depth", r.size());
      d.set(f, "tip", how % 5 ? 118.0 : 180.0);
      d.set(f, "kind", std::string(std::array{"plain", "counterbore", "countersink"}[how % 3]));
      d.set(f, "extent", std::string(how % 2 ? "through" : "depth"));
      d.set(f, "reverse", how % 7 < 3);
    } else if (what <= 3) {
      const EntityId f = d.create(what == 3 ? "mirror" : "pattern");
      d.set(f, "body", doc::Ref{body});
      doc::Refs of;
      for (const EntityId id : steps) {
        const auto e = d.get(id);
        const auto b = e->props.find("body");
        if (e->type != "sketch" && b != e->props.end() && std::get<doc::Ref>(b->second).id == body && e->props.contains("sketch") &&
            r.byte() % 3 == 0) {
          of.push_back(id);
        }
      }
      d.set(f, "steps", of);
      if (what == 3) {
        d.set(f, "plane", plane());
        d.set(f, "offset", r.coord());
        return;
      }
      const auto axis = [&](const char* named, const char* shape) {
        const uint8_t a = r.byte();
        d.set(f, named, std::string(std::array{"x", "y", "z", "shape"}[a % 4]));
        if (a % 4 == 3) d.set(f, shape, references(body, a % 8 == 3 ? TopAbs_FACE : TopAbs_EDGE, 1));
      };
      axis("axis", "along");
      d.set(f, "kind", std::string(what == 1 ? "linear" : "circular"));
      d.set(f, "count", int64_t(1 + r.byte() % 4));
      d.set(f, "distance", r.size());
      d.set(f, "angle", r.byte() % 2 ? 360.0 : 10.0 + r.byte());
      if (what == 1 && r.byte() % 2) {
        axis("axis2", "along2");
        d.set(f, "count2", int64_t(1 + r.byte() % 2));
        d.set(f, "distance2", r.size());
      }
    } else if (what <= 5) {
      const EntityId outline = sketched(Outline, plane(), r.coord()), path = sketched(Path, plane(), r.coord()), f = d.create("sweep");
      d.set(f, "sketch", doc::Ref{outline});
      d.set(f, "path", doc::Ref{path});
      joined(f);
    } else if (what == 6) {
      doc::Refs sections;
      const std::string on = plane();
      double at = r.coord();
      for (int k = 0, n = 2 + r.byte() % 3; k < n; ++k, at += r.size()) sections.push_back(sketched(Outline, on, at));
      const EntityId f = d.create("loft");
      d.set(f, "sections", sections);
      d.set(f, "ruled", r.byte() % 2 == 1);
      joined(f);
    } else {
      const auto faces = references(body, TopAbs_FACE, 1 + r.byte() % 3);
      const EntityId f = d.create("draft");
      d.set(f, "body", doc::Ref{body});
      d.set(f, "faces", faces);
      const bool onFace = r.byte() % 2;
      d.set(f, "plane", onFace ? std::string("face") : plane());
      if (onFace) d.set(f, "neutral", references(body, TopAbs_FACE, 1));
      d.set(f, "offset", r.coord());
      d.set(f, "angle", r.size() / 2);
      d.set(f, "reverse", r.byte() % 2 == 1);
    }
  };
  for (int i = 0; i < edits && r.more(); ++i) {
    change([&] {
      const auto solid = bodies();
      const auto steps = doc::steps::inOrder(d);
      const uint8_t choice = r.byte(), what = choice % 16;
      if (choice >= 224 && !solid.empty() && !steps.empty()) {  // M7's steps
        more(r.of(solid), choice % 8, steps);
      } else if (what < 7 || solid.empty()) {  // a sketch and what is made of it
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
          for (const char* p : {"length", "radius", "thickness", "offset", "angle", "distance", "diameter"}) {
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
      undone();
    }
  }
}

}  // namespace aiocad::part
