// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the edits of version 1.1: chamfer, break, join, array, match properties, copy and paste, among
// the older ones, on a small drawing with constraints, groups, blocks, walls and variables. An edit either
// commits, and then everything is finite and every constraint holds, or it is refused with an
// aiocad::Error and changes nothing. What is pasted in its original place is what was copied.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "document/constraints.h"
#include "document/document.h"
#include "document/edit.h"
#include "error.h"
#include "plan/clipboard.h"
#include "plan/outline.h"

using namespace aiocad::doc;
using aiocad::geom2d::Affine;
using aiocad::geom2d::Vec2;

namespace {

void must(bool ok) {
  if (!ok) __builtin_trap();
}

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
  Vec2 vec() {
    const Point q = point();
    return {q.x, q.y};
  }
};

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
    for (const auto& [name, v] : e.props) {
      if (const auto* x = std::get_if<double>(&v)) must(std::isfinite(*x));
      if (const auto* q = std::get_if<Point>(&v)) must(std::isfinite(q->x) && std::isfinite(q->y));
      if (const auto* vs = std::get_if<Points>(&v)) {
        for (const auto& w : *vs) must(std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.w));
      }
    }
    if ((e.type == "constraint" || e.type == "dimension") && isRule(e)) must(ruleHolds(view, e.id));
  }
}

template <class F>
bool change(Document& d, F&& f) {
  const auto before = d.snapshot();
  try {
    f();
  } catch (const aiocad::Error&) {
    must(!d.inTransaction() && d.snapshot() == before);
    return false;
  }
  must(!d.inTransaction());
  check(d);
  return true;
}

template <class F>
EntityId make(Document& d, const char* type, F&& f, const std::string& name = {}) {
  EntityId id = kNoEntity;
  try {
    d.begin("make");
    id = d.create(type, name);
    f(id);
    d.commit();
  } catch (const aiocad::Error&) {
    if (d.inTransaction()) d.abort();
    return kNoEntity;
  }
  return id;
}

struct Places {
  EntityId floor = 0, sheet = 0, sketch = 0;
};
// Two drawings of these have the same names, and in them the same or something else.
Places furnish(Document& d, Reader& r) {
  Places at;
  const uint8_t k = r.byte();
  d.begin("things");
  const EntityId layer = d.create("layer", k & 1 ? "Walls" : "WALLS"), bolt = d.create("block", "Bolt"),
                 plate = d.create("block", "Plate"), style = d.create("dim_style", "Fine");
  const EntityId c = d.create("circle"), in = d.create("insert");
  d.set(c, "owner", Ref{bolt});
  d.set(c, "radius", k & 2 ? 5.0 : 6.0);
  d.set(c, "layer", Ref{layer});
  d.set(in, "owner", Ref{plate});
  d.set(in, "block", Ref{bolt});
  d.set(style, "dim_text_height", k & 4 ? 2.0 : 3.0);
  if (k & 8) d.set(d.create("variable", "w"), "expression", std::string(k & 16 ? "20" : "30"));
  if (k & 32) d.set(kDocumentEntity, "units", std::string("cm"));
  at.floor = d.create("level", "First");
  at.sheet = d.create("sheet", "Sheet");
  at.sketch = d.create("sketch", "Sketch");
  d.commit();
  return at;
}

EntityId draw(Document& d, Reader& r, EntityId on) {
  const auto pick = [&](const char* type) {
    const auto ids = d.list(type);
    return ids.empty() ? kNoEntity : ids[r.byte() % ids.size()];
  };
  const uint8_t kind = r.byte() % 12;
  static const char* const kTypes[] = {"line", "line", "line", "arc", "circle", "polyline",
                                       "polyline", "ellipse", "insert", "dimension", "wall", "text"};
  return make(d, kTypes[kind], [&](EntityId id) {
    d.set(id, "owner", Ref{on});
    const uint8_t look = r.byte();
    if (look & 1) d.set(id, "layer", Ref{pick("layer")});
    if (look & 2) d.set(id, "lineweight", int64_t(r.size()));
    switch (kind) {
      case 0:
      case 1:
      case 2:
      case 10:
        d.set(id, "start", r.point());
        d.set(id, "end", r.point());
        break;
      case 3:
        d.set(id, "start_angle", r.byte() * 1.5);
        d.set(id, "end_angle", r.byte() * 1.5);
        [[fallthrough]];
      case 4:
        d.set(id, "centre", r.point());
        d.set(id, "radius", r.size());
        if (look & 4 && !d.list("variable").empty()) d.setExpression(id, "radius", "w / 2");
        break;
      case 5:
      case 6: {
        Points v;
        for (int k = 2 + r.byte() % 5; k > 0; --k) {
          const Point q = r.point();
          v.push_back({q.x, q.y, r.byte() % 4 == 0 ? 0.5 : 0});
        }
        d.set(id, "vertices", v);
        d.set(id, "closed", (look & 8) != 0);
        break;
      }
      case 7:
        d.set(id, "centre", r.point());
        d.set(id, "major_axis", r.point());
        d.set(id, "ratio", (1 + r.byte() % 10) / 10.0);
        if (look & 8) {
          d.set(id, "start_param", r.byte() * 1.4);
          d.set(id, "end_param", r.byte() * 1.4);
        }
        break;
      case 8:
        d.set(id, "block", Ref{pick("block")});
        d.set(id, "position", r.point());
        d.set(id, "rotation", r.byte() * 1.5);
        break;
      case 9:
        if (look & 8) d.set(id, "style", Ref{pick("dim_style")});
        break;
      default: d.set(id, "text", std::string("Abc")); d.set(id, "position", r.point());
    }
  });
}

const char* const kKinds[] = {"coincident", "point_on_curve", "horizontal", "vertical",   "parallel", "perpendicular",
                              "tangent",    "equal",          "concentric", "symmetric", "midpoint", "fixed"};
const char* const kParts[] = {"", "start", "end", "centre", "mid", "v0", "v1", "v2", "s0", "s1", "s2"};

// The same but for ids, and for what depends on objects that weren't copied.
bool alike(const Entity& a, const Entity& b) {
  if (a.type != b.type || a.name != b.name) return false;
  for (const auto& [k, v] : a.props) {
    if (std::holds_alternative<Ref>(v) || std::holds_alternative<Anchors>(v) || k == "driving") continue;
    if (b.props.at(k) != v) return false;
  }
  return true;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > 1024) return 0;
  Reader r{data, size};
  Document docs[2];
  Places places[2];
  for (int i = 0; i < 2; ++i) places[i] = furnish(docs[i], r);
  for (int i = 2 + r.byte() % 7; i > 0; --i) draw(docs[0], r, kNoEntity);
  std::unique_ptr<Document> clip;

  for (int step = 0; step < 14 && r.more(); ++step) {
    const uint8_t what = r.byte();
    Document& d = docs[what >> 7];
    const Places& at = places[what >> 7];
    std::vector<EntityId> shapes;
    for (const auto& e : d.snapshot()) {
      if (e.type != "sketch" && e.type != "view" && e.props.contains("owner") && !std::get<Ref>(e.props.at("owner")).id) shapes.push_back(e.id);
    }
    if (shapes.empty() && what % 16 != 0) continue;
    const auto shape = [&] { return shapes[r.byte() % shapes.size()]; };
    const auto some = [&] {
      std::vector<EntityId> ids;
      const unsigned bits = r.byte() | unsigned(r.byte()) << 8;
      for (size_t i = 0; i < shapes.size(); ++i) {
        if (bits >> (i % 16) & 1) ids.push_back(shapes[i]);
      }
      return ids;
    };
    switch (what % 16) {
      case 0:
        draw(d, r, kNoEntity);
        break;
      case 1:
      case 2: {
        const char* kind = kKinds[r.byte() % std::size(kKinds)];
        Anchors as;
        for (int i = 1 + r.byte() % 3; i > 0; --i) {
          const EntityId id = shape();
          as.push_back({id, kParts[r.byte() % std::size(kParts)]});
        }
        make(d, "constraint", [&](EntityId id) {
          d.set(id, "kind", std::string(kind));
          d.set(id, "anchors", as);
        });
        break;
      }
      case 3: {
        const EntityId on = shape();
        make(d, "dimension", [&](EntityId id) {
          const std::string type = d.get(on)->type;
          d.set(id, "kind", std::string(type == "arc" || type == "circle" ? "radius" : "aligned"));
          d.set(id, "anchors", Anchors{{on, ""}});
          d.set(id, "driving", true);
          d.set(id, "length", r.size());
        });
        break;
      }
      case 4:
        make(d, "group", [&](EntityId id) { d.set(id, "members", Refs(some())); });
        break;
      case 5: {
        const EntityId a = shape(), b = r.byte() % 2 ? a : shape();
        const Point pa = r.point(), pb = r.point();
        const double da = r.byte() % 40, db = r.byte() % 40;
        change(d, [&] { edit::chamfer(d, a, pa, b, pb, da, db); });
        break;
      }
      case 6: {
        const EntityId a = shape();
        const double da = r.byte() % 40, db = r.byte() % 40;
        change(d, [&] { edit::chamferAll(d, a, da, db); });
        break;
      }
      case 7: {
        const EntityId a = shape();
        const Point p = r.point(), q = r.byte() % 3 ? r.point() : p;
        change(d, [&] {
          const auto left = edit::breakAt(d, a, p, q);
          for (EntityId id : left) must(d.get(id).has_value());
        });
        break;
      }
      case 8:
      case 9: {
        const auto ids = some();
        change(d, [&] {
          const auto joined = edit::join(d, ids);
          must(joined.left < ids.size());
          for (EntityId id : joined.objects) must(d.get(id).has_value());
        });
        break;
      }
      case 10: {
        const auto ids = some();
        std::vector<Affine> maps;
        for (int i = r.byte() % 4; i > 0; --i) {
          maps.push_back(r.byte() % 2 ? Affine::translate(r.vec()) : Affine::rotate(r.byte() * 0.1, r.vec()));
        }
        change(d, [&] { edit::array(d, ids, maps); });
        break;
      }
      case 11: {
        const EntityId from = shape();
        const auto to = some();
        change(d, [&] { edit::match(d, from, to); });
        break;
      }
      case 12:
      case 13: {
        const auto ids = some();
        const auto before = d.snapshot();
        try {
          auto c = aiocad::plan::copyObjects(d, ids);
          must(c.objects.size() + c.left <= ids.size() && !c.clip->dirty() && !c.clip->canUndo());
          clip = std::move(c.clip);
          check(*clip);
          (void)aiocad::plan::outlineOf(*clip, {});
        } catch (const aiocad::Error&) {
        }
        must(d.snapshot() == before);
        break;
      }
      case 14: {
        if (!clip) break;
        const EntityId spaces[] = {kNoEntity, kNoEntity, at.floor, at.sheet, at.sketch};
        const EntityId on = spaces[r.byte() % 5];
        const Vec2 by = r.byte() % 2 ? r.vec() : Vec2{};
        const auto copied = clip->snapshot();
        change(d, [&] {
          const auto pasted = aiocad::plan::paste(d, *clip, on, by);
          must(clip->snapshot() == copied);
          if (by.x != 0 || by.y != 0) return;
          // In the original place: exactly what was copied, in the same order.
          size_t i = 0;
          for (EntityId id : pasted.objects) {
            const Entity now = *d.get(id);
            while (i < copied.size() && !alike(copied[i], now)) ++i;
            must(i++ < copied.size());
          }
          // And again: its blocks, layers and styles are here now.
          const size_t names = d.list("block").size() + d.list("layer").size() + d.list("dim_style").size();
          (void)aiocad::plan::paste(d, *clip, on, by);
          must(names == d.list("block").size() + d.list("layer").size() + d.list("dim_style").size());
        });
        break;
      }
      default: {
        if (!d.canUndo()) break;
        const auto after = d.snapshot();
        d.undo();
        check(d);
        d.redo();
        must(d.snapshot() == after);
      }
    }
    if (d.list().size() > 400) return 0;
  }
  // Both can be saved and read again.
  for (const Document& d : docs) must(Document::fromEntities(d.snapshot(), d.nextId())->snapshot() == d.snapshot());
  return 0;
}
