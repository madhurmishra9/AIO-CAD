// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes buildings (ADR-023): random floors with walls, stairs, slabs, beams and roofs. Meshes are
// finite, a roof covers its eaves exactly or says why not, walkers stay finite, and the drawing of
// it all is a valid document.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include "document/document.h"
#include "error.h"
#include "plan/building.h"
#include "plan/mesh.h"
#include "plan/to_drawing.h"
#include "plan/walk.h"

using namespace aiocad;
using plan::Vec2;

namespace {

struct Reader {
  const uint8_t* p;
  size_t n;
  int byte() { return n ? (--n, *p++) : 0; }
  double coord() {
    const int hi = byte(), lo = byte();
    return double(int16_t(hi << 8 | lo));
  }
  // On a grid mostly, where symmetry makes events coincide.
  Vec2 point() {
    const int k = byte();
    if (k % 4) return {double(k / 4 % 8) * 1500, double(byte() % 8) * 1500};
    return {coord(), coord()};
  }
};

void must(bool ok) {
  if (!ok) __builtin_trap();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > 2048) return 0;
  Reader r{data, size};
  doc::Document d;
  try {
    d.begin("fuzz");
    std::vector<doc::EntityId> on{0};
    const int levels = r.byte() % 4;
    for (int i = 0; i < levels; ++i) {
      const doc::EntityId l = d.create("level");
      const int order = r.byte() % 7 - 3;
      d.set(l, "order", int64_t(order ? order : 1));
      d.set(l, "height", 100.0 + r.byte() * 20);
      d.set(l, "slab_thickness", r.byte() * 2.0);
      on.push_back(l);
    }
    const auto place = [&](const char* type) {
      const doc::EntityId e = d.create(type);
      d.set(e, "owner", doc::Ref{on[size_t(r.byte()) % on.size()]});
      return e;
    };
    const auto outline = [&](doc::EntityId e, int most) {
      doc::Points v;
      for (int i = 3 + r.byte() % most; i > 0; --i) {
        const Vec2 q = r.point();
        v.push_back({q.x, q.y, 0});
      }
      d.set(e, "vertices", std::move(v));
    };
    for (int count = 0; r.n && count < 24; ++count) {
      switch (r.byte() % 6) {
        case 0:
        case 1: {
          const doc::EntityId e = place("wall");
          const Vec2 a = r.point(), b = r.point();
          d.set(e, "start", doc::Point{a.x, a.y});
          d.set(e, "end", doc::Point{b.x, b.y});
          d.set(e, "height", r.byte() * 20.0);
          break;
        }
        case 2: {
          const doc::EntityId e = place("stair");
          static const char* kinds[] = {"straight", "l", "u"};
          const Vec2 a = r.point();
          d.set(e, "kind", std::string(kinds[r.byte() % 3]));
          d.set(e, "position", doc::Point{a.x, a.y});
          d.set(e, "rotation", r.byte() * 360.0 / 256);
          d.set(e, "width", 1 + r.byte() * 10.0);
          d.set(e, "going", 1 + r.byte() * 3.0);
          d.set(e, "gap", r.byte() * 5.0);
          const int steps = r.byte() % 40, first = r.byte() % 40;
          d.set(e, "steps", int64_t(steps == 1 ? 2 : steps));
          d.set(e, "first", int64_t(steps ? std::min(first, std::max(steps, 2) - 1) : first));
          d.set(e, "turn", std::string(r.byte() % 2 ? "left" : "right"));
          d.set(e, "height", r.byte() * 30.0);
          break;
        }
        case 3: {
          const doc::EntityId e = place("slab");
          outline(e, 8);
          d.set(e, "top", r.byte() * 10.0 - 1000);
          d.set(e, "opening", bool(r.byte() % 2));
          break;
        }
        case 4: {
          const doc::EntityId e = place("beam");
          const Vec2 a = r.point(), b = r.point();
          d.set(e, "start", doc::Point{a.x, a.y});
          d.set(e, "end", doc::Point{b.x, b.y});
          break;
        }
        default: {
          const doc::EntityId e = place("roof");
          static const char* kinds[] = {"flat", "shed", "gable", "hip"};
          d.set(e, "kind", std::string(kinds[r.byte() % 4]));
          int corners = 0;
          if (r.byte() % 2) {
            outline(e, 12);
            corners = int(std::get<doc::Points>(d.getPending(e)->props.at("vertices")).size());
          }
          d.set(e, "pitch", 1 + r.byte() * 79.0 / 255);
          d.set(e, "overhang", r.byte() * 5.0);
          doc::Numbers gables;
          for (int i = r.byte() % 4; i > 0; --i) {
            const int g = r.byte();
            gables.push_back(corners ? g % corners : g % 12);
          }
          d.set(e, "gables", gables);
        }
      }
    }
    d.commit();
  } catch (const Error&) {
    return 0;  // not valid: two ends in one point, an outline without area...
  }

  const auto floors = plan::Floors().build(d.snapshot());
  for (const auto& f : floors) {
    for (const auto& g : f->roofs) {
      must(std::isfinite(g.top) && std::isfinite(g.base));
      double sum = 0, eaves = 0;
      for (const auto& face : g.faces) {
        const double a = plan::area(face.ring);
        must(std::isfinite(a) && a > -1);
        sum += a;
      }
      for (const auto& ring : g.eaves) eaves += plan::area(ring);
      must(std::fabs(sum - eaves) <= 1e-4 * eaves + 100);
    }
    const plan::Model3D m = plan::model3d(*f, {});
    for (const auto& [key, mesh] : m.parts) {
      must(mesh.indices.size() % 3 == 0 && mesh.positions.size() == mesh.normals.size());
      for (float v : mesh.positions) must(std::isfinite(v));
      for (float v : mesh.normals) must(std::isfinite(v));
      for (uint32_t i : mesh.indices) must(size_t(i) * 3 < mesh.positions.size());
    }
  }
  const plan::Walkway way = plan::walkwayOf(floors);
  for (const auto& f : floors) {
    plan::Walker w{plan::walkStart(f->plan), f->storey.floor};
    for (Vec2 step : {Vec2{3000, 0}, {0, 3000}, {-2500, -2500}, {1, 0}}) {
      w = plan::walkStep(way, w, step);
      must(std::isfinite(w.at.x) && std::isfinite(w.at.y) && std::isfinite(w.feet));
    }
  }
  const plan::DrawingExport x = plan::asDrawing(d);
  must(!plan::hasPlanObjects(x.document->snapshot()));
  return 0;
}
