// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/document_view.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

#include "document/geometry.h"
#include "draw2d/index.h"
#include "draw2d/linetypes.h"
#include "error.h"
#include "geom/mesh.h"
#include "plan/drawing.h"
#include "plan/mesh.h"
#include "plan/walk.h"

namespace aiocad::render {

namespace {

struct BoxShape {
  double x = 0, y = 0, z = 0, width = 0, depth = 0, height = 0;
  bool operator==(const BoxShape&) const = default;
};

struct Shown {
  BoxShape shape;
  ItemStyle style;
  uint64_t generation = 0;  // the mesh job whose result is wanted
  bool meshed = false;      // a mesh for `shape` is in the viewport
};

double number(const doc::Entity& e, const char* prop) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<double>(it->second) ? std::get<double>(it->second) : 0.0;
}

uint32_t colourOf(const doc::Entity& e) {
  auto it = e.props.find(std::string_view("colour"));
  return it != e.props.end() && std::holds_alternative<doc::Colour>(it->second)
             ? std::get<doc::Colour>(it->second).rgba
             : 0;
}

doc::EntityId refOf(const doc::Entity& e, const char* prop) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<doc::Ref>(it->second) ? std::get<doc::Ref>(it->second).id
                                                                            : doc::kNoEntity;
}

bool boolOf(const doc::Entity& e, const char* prop, bool fallback) {
  auto it = e.props.find(std::string_view(prop));
  return it != e.props.end() && std::holds_alternative<bool>(it->second) ? std::get<bool>(it->second) : fallback;
}

// ---- 2D

// Entities drawn on their own (block members are drawn through their inserts).
bool drawnType(std::string_view type) {
  return doc::isCurveType(type) || type == "point" || type == "text" || type == "insert" || type == "dimension" ||
         type == "hatch";
}
bool topLevel(const doc::Entity& e) { return refOf(e, "owner") == doc::kNoEntity; }
// Plan objects (ADR-019) are drawn together: a wall's drawing depends on the walls it joins.
bool planType(std::string_view type) {
  return type == "wall" || type == "opening" || type == "column" || type == "room" || type == "plot" ||
         type == "north_arrow";
}
bool straight(std::string_view type) { return type == "line" || type == "point"; }

struct Drawn {
  draw2d::Item item;
  doc::EntityId layer = 0;  // the entity's own layer (locking)
  bool area = false;        // text: picked anywhere inside its bounds
  double behind = 0;        // picked this much later (of the tolerance) than objects as near
  bool curved = false;      // regenerated when the tolerance changes
  draw2d::SnapGeometry snap;  // exact geometry
  uint32_t tint = 0;          // drawn in this colour instead (0: its own)

  draw2d::BatchKey batch(const draw2d::Part& p) const {
    draw2d::BatchKey key{p.layer, p.style};
    if (tint) key.style.rgba = tint;
    return key;
  }
};

struct LayerState {
  bool visible = true;
  bool locked = false;
};

// Draft mode shows 0.25 mm (the default weight) as one pixel.
constexpr float kMmPerPixelWeight = 0.25f;
constexpr int kMinLevel = -14, kMaxLevel = 10;  // tolerance 2^level mm
constexpr uint64_t kSelectionKey = UINT64_MAX - 1, kHoverKey = UINT64_MAX - 2;
// The plan's 3D preview: one viewport item per surface (walls, glass, ...), after the entities' ids.
constexpr uint64_t kPlanItemKey = UINT64_MAX - 100;

LineStyle lineStyleOf(const draw2d::BatchKey& key, bool visible, double ltscale) {
  LineStyle st;
  const uint32_t c = key.style.rgba;
  st.rgba[0] = float((c >> 24) & 0xFF) / 255.0f;
  st.rgba[1] = float((c >> 16) & 0xFF) / 255.0f;
  st.rgba[2] = float((c >> 8) & 0xFF) / 255.0f;
  st.rgba[3] = float(c & 0xFF) / 255.0f;
  st.widthPx = std::max(1.0f, key.style.weight / kMmPerPixelWeight);
  const auto& types = draw2d::lineTypes();
  if (key.style.lineType < types.size()) {
    const auto& pat = types[key.style.lineType].pattern;
    st.patternCount = int(std::min<size_t>(pat.size(), draw2d::kMaxPatternEntries));
    for (int k = 0; k < st.patternCount; ++k) st.pattern[k] = float(pat[size_t(k)] * ltscale);
  }
  st.visible = visible;
  return st;
}

FillStyle fillStyleOf(const draw2d::BatchKey& key, bool visible) {
  FillStyle st;
  const uint32_t c = key.style.rgba;
  st.rgba[0] = float((c >> 24) & 0xFF) / 255.0f;
  st.rgba[1] = float((c >> 16) & 0xFF) / 255.0f;
  st.rgba[2] = float((c >> 8) & 0xFF) / 255.0f;
  st.rgba[3] = float(c & 0xFF) / 255.0f;
  st.visible = visible;
  return st;
}

}  // namespace

struct DocumentView::State {
  std::mutex mutex;
  std::condition_variable idle;
  Viewport* viewport = nullptr;  // null once detached
  std::shared_ptr<doc::Document> doc;
  jobs::Pool* pool = nullptr;

  std::map<doc::EntityId, Shown> shown;
  std::map<doc::EntityId, std::shared_ptr<jobs::Job>> meshing;
  uint64_t nextGeneration = 1;
  uint64_t syncedRevision = UINT64_MAX;  // revision the last sync read
  bool syncQueued = false;
  bool syncAgain = false;
  bool fitted = false;  // framed since the scene last became non-empty
  uint64_t failures = 0;

  // ---- 2D, under `mutex` unless noted
  draw2d::Scene scene2d;  // sync only (one sync at a time)
  uint64_t synced2d = 0;   // sync only
  bool first2d = true;     // sync only
  int drawnLevel = INT_MIN;           // sync only: tolerance level of the drawn curves
  std::atomic<int> wantedLevel{-2};   // from the 2D view (0.25 px at 1 mm per pixel)
  double ltscale = 1;                 // sync only
  std::unordered_map<doc::EntityId, Drawn> drawn;
  std::map<draw2d::BatchKey, std::set<doc::EntityId>> batchMembers;
  std::map<draw2d::BatchKey, uint64_t> batchHandles;
  uint64_t nextHandle = 1;
  std::unordered_map<doc::EntityId, LayerState> layerStates;
  mutable draw2d::Index index;
  mutable bool indexDirty = true;
  std::vector<doc::EntityId> selection;
  doc::EntityId hover = doc::kNoEntity;
  std::unordered_map<doc::EntityId, uint32_t> tints;
  // Walking (under `mutex`): what blocks the walker, where a walk starts, and the walker.
  plan::Obstacles obstacles;
  geom2d::Vec2 walkStart;
  DocumentView::Walk walk;

  bool busy() const { return syncQueued || !meshing.empty(); }

  bool layerVisible(doc::EntityId layer) const {
    auto it = layerStates.find(layer);
    return it == layerStates.end() || it->second.visible;
  }
  bool pickable(const Drawn& d) const {
    auto it = layerStates.find(d.layer);
    return it == layerStates.end() || (it->second.visible && !it->second.locked);
  }
  draw2d::PartFilter partFilter() const {
    return [this](const draw2d::Part& p) { return layerVisible(p.layer); };
  }
  void ensureIndex() const {
    if (!indexDirty) return;
    std::vector<std::pair<doc::EntityId, geom2d::Box2>> boxes;
    boxes.reserve(drawn.size());
    for (const auto& [id, d] : drawn) boxes.emplace_back(id, d.item.bounds);
    index.build(std::move(boxes));
    indexDirty = false;
  }

  // What a 2D sync found, computed outside the lock.
  struct Update2D {
    bool full = false;          // replace everything
    std::vector<doc::EntityId> removed;
    std::vector<std::pair<doc::EntityId, Drawn>> items;
    std::unordered_map<doc::EntityId, LayerState> layers;
    bool restyle = false;  // ltscale changed: every batch's pattern
    std::optional<plan::Model3D> model;  // the plan's 3D preview, when it changed
    std::optional<plan::Obstacles> obstacles;  // with the model
    geom2d::Vec2 walkStart;
    bool any() const { return full || restyle || !removed.empty() || !items.empty(); }
  };

  // Sync thread: reads the changes since the last 2D sync and draws what they affect.
  static Update2D prepare2d(State& s, uint64_t revision) {
    Update2D u;
    const int level = std::clamp(s.wantedLevel.load(), kMinLevel, kMaxLevel);
    const bool regen = s.drawnLevel != INT_MIN && (level < s.drawnLevel || level > s.drawnLevel + 2);
    bool complete = !s.first2d;
    std::vector<doc::EntityId> changed;
    if (complete) changed = s.doc->changedSince(s.synced2d, &complete);
    bool redrawAll = false, replan = false, furnish = false;
    std::vector<doc::EntityId> redraw;
    if (!complete) {
      u.full = redrawAll = true;
      s.scene2d = {};
      for (auto& e : s.doc->snapshot()) s.scene2d.put(e);
    } else {
      for (doc::EntityId id : changed) {
        const doc::Entity* old = s.scene2d.find(id);
        std::optional<doc::Entity> now = s.doc->get(id);
        const std::string_view type = now ? std::string_view(now->type) : old ? std::string_view(old->type) : "";
        const bool member = (old && !topLevel(*old)) || (now && !topLevel(*now));
        if (type == "layer") {
          // Visibility and locking need no redraw; anything else restyles its entities.
          if (!old || !now || old->props.size() != now->props.size()) {
            redrawAll = true;
          } else {
            for (const auto& [k, v] : now->props) {
              if (k == "visible" || k == "locked") continue;
              auto o = old->props.find(k);
              if (o == old->props.end() || !(o->second == v)) redrawAll = true;
            }
          }
        } else if (type == "block" || member) {
          redrawAll = true;  // inserts show it (M2: all redrawn; blocks are rarely edited)
        } else if (type == "document") {
          redrawAll = redrawAll || !old || !now || !(old->props == now->props);
        } else if (drawnType(type)) {
          redraw.push_back(id);
          furnish = furnish || type == "insert";
        } else if (planType(type)) {
          replan = true;
        }
        if (now) {
          s.scene2d.put(*now);
        } else {
          s.scene2d.erase(id);
          if (drawnType(type) || planType(type)) u.removed.push_back(id);
        }
      }
    }
    if (const doc::Entity* d = s.scene2d.find(doc::kDocumentEntity)) {
      const double lt = number(*d, "ltscale");
      if (lt > 0 && lt != s.ltscale) {
        s.ltscale = lt;
        u.restyle = true;
      }
    }
    s.scene2d.forEach([&](const doc::Entity& e) {
      if (e.type == "layer") u.layers[e.id] = {boolOf(e, "visible", true), boolOf(e, "locked", false)};
    });
    // Partial redraws keep the level the rest was drawn at; a regeneration or full redraw moves it.
    const bool relevel = regen || redrawAll || s.drawnLevel == INT_MIN;
    const int drawLevel = relevel ? level : s.drawnLevel;
    draw2d::DrawOptions opt;
    opt.tolerance = std::ldexp(1.0, drawLevel);
    opt.ltscale = s.ltscale;
    auto drawOne = [&](const doc::Entity& e) {
      Drawn d;
      d.item = draw2d::draw(s.scene2d, e, opt);
      d.layer = refOf(e, "layer");
      d.area = e.type == "text";
      // A dimension's lines often run along what it measures, and a hatch touches its boundary:
      // the object is meant unless the dimension is clearly nearer, or there is only the hatch.
      d.behind = e.type == "dimension" ? 0.25 : e.type == "hatch" ? 1 : 0;
      d.curved = !straight(e.type);
      d.snap = draw2d::snapGeometry(s.scene2d, e);
      u.items.emplace_back(e.id, std::move(d));
    };
    if (redrawAll || regen) {
      if (redrawAll) u.full = true;
      s.scene2d.forEach([&](const doc::Entity& e) {
        if (!drawnType(e.type) || !topLevel(e)) return;
        if (redrawAll || !straight(e.type)) drawOne(e);
      });
    } else {
      std::sort(redraw.begin(), redraw.end());
      redraw.erase(std::unique(redraw.begin(), redraw.end()), redraw.end());
      for (doc::EntityId id : redraw) {
        const doc::Entity* e = s.scene2d.find(id);
        if (!e) continue;
        if (topLevel(*e)) {
          drawOne(*e);
        } else {
          u.removed.push_back(id);
        }
      }
    }
    // The plan: rebuilt whole when any plan object, layer or setting changes (7 ms for 200 walls).
    if (replan || redrawAll || regen || furnish) {
      std::vector<doc::Entity> objects;
      s.scene2d.forEach([&](const doc::Entity& e) {
        if (planType(e.type)) objects.push_back(e);
      });
      std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
      const plan::Input in = plan::inputFrom(objects);
      const plan::Plan built = plan::build(in);
      const doc::Entity* document = s.scene2d.find(doc::kDocumentEntity);
      const double* slab = nullptr;
      if (document) {
        if (auto it = document->props.find("slab_thickness"); it != document->props.end()) slab = std::get_if<double>(&it->second);
      }
      u.model = plan::model3d(in, built, plan::furnitureOf(s.scene2d), slab ? *slab : 0);
      u.obstacles = plan::obstaclesOf(in, built);
      u.walkStart = plan::walkStart(built);
      if ((replan || redrawAll || regen) && (!objects.empty() || replan)) {
        u.removed.push_back(doc::kDocumentEntity);  // the automatic dimensions, redrawn below
        plan::DrawOptions popt;
        popt.tolerance = opt.tolerance;
        for (auto& pd : plan::draw(s.scene2d, in, built, popt)) {
          Drawn d;
          const doc::Entity* e = s.scene2d.find(pd.id);
          d.item = std::move(pd.item);
          d.layer = e ? refOf(*e, "layer") : doc::kNoEntity;
          d.area = e && e->type == "room";
          d.curved = false;
          d.snap = std::move(pd.snap);
          u.items.emplace_back(pd.id, std::move(d));
        }
      }
    }
    s.drawnLevel = drawLevel;
    s.first2d = false;
    s.synced2d = revision;
    return u;
  }

  // Under the lock: brings drawn items, batches and highlights in line with `u`.
  static void apply2d(State& s, Update2D&& u) {
    std::set<draw2d::BatchKey> dirty;
    auto forget = [&](doc::EntityId id) {
      auto it = s.drawn.find(id);
      if (it == s.drawn.end()) return;
      for (const auto& part : it->second.item.parts) {
        const draw2d::BatchKey key = it->second.batch(part);
        s.batchMembers[key].erase(id);
        dirty.insert(key);
      }
      s.drawn.erase(it);
    };
    if (u.full) {
      for (auto& [key, members] : s.batchMembers) dirty.insert(key);
      s.batchMembers.clear();
      s.drawn.clear();
    }
    bool highlight = false;
    auto touchesHighlight = [&](doc::EntityId id) {
      if (id == s.hover || std::binary_search(s.selection.begin(), s.selection.end(), id)) highlight = true;
    };
    for (doc::EntityId id : u.removed) {
      forget(id);
      touchesHighlight(id);
    }
    for (auto& [id, d] : u.items) {
      forget(id);
      touchesHighlight(id);
      if (d.item.parts.empty()) continue;
      const auto tint = s.tints.find(id);
      d.tint = tint == s.tints.end() ? 0 : tint->second;
      for (const auto& part : d.item.parts) {
        const draw2d::BatchKey key = d.batch(part);
        s.batchMembers[key].insert(id);
        dirty.insert(key);
      }
      s.drawn.emplace(id, std::move(d));
    }
    if (u.full) highlight = true;
    const bool layersChanged = u.layers.size() != s.layerStates.size() ||
                               !std::equal(u.layers.begin(), u.layers.end(), s.layerStates.begin(), [&](const auto& a, const auto&) {
                                 auto o = s.layerStates.find(a.first);
                                 return o != s.layerStates.end() && o->second.visible == a.second.visible &&
                                        o->second.locked == a.second.locked;
                               });
    s.layerStates = std::move(u.layers);
    if (!u.items.empty() || !u.removed.empty() || u.full) s.indexDirty = true;

    for (const auto& key : dirty) {
      auto members = s.batchMembers.find(key);
      auto handle = s.batchHandles.find(key);
      if (members == s.batchMembers.end() || members->second.empty()) {
        if (members != s.batchMembers.end()) s.batchMembers.erase(members);
        if (handle != s.batchHandles.end()) {
          s.viewport->removeLines(handle->second);
          s.viewport->removeFills(handle->second);
          s.batchHandles.erase(handle);
        }
        continue;
      }
      if (handle == s.batchHandles.end()) handle = s.batchHandles.emplace(key, s.nextHandle++).first;
      draw2d::LineMesh mesh;
      geom2d::Box2 b;
      for (doc::EntityId id : members->second) b.add(s.drawn.at(id).item.bounds);
      // A round origin near the batch: float vertices stay small and exact for grid-aligned input.
      mesh.origin = b.empty() ? geom2d::Vec2{} : geom2d::Vec2{std::round(b.centre().x), std::round(b.centre().y)};
      draw2d::FillMesh fills;
      fills.origin = mesh.origin;
      for (doc::EntityId id : members->second) {
        for (const auto& part : s.drawn.at(id).item.parts) {
          if (const auto k = s.drawn.at(id).batch(part); k.layer != key.layer || !(k.style == key.style)) continue;
          for (const auto& st : part.strokes) mesh.append(st);
          for (const auto& f : part.fills) fills.append(f);
        }
      }
      if (mesh.vertices.empty()) {
        s.viewport->removeLines(handle->second);
      } else {
        s.viewport->setLines(handle->second, std::move(mesh), lineStyleOf(key, s.layerVisible(key.layer), s.ltscale));
      }
      if (fills.indices.empty()) {
        s.viewport->removeFills(handle->second);
      } else {
        s.viewport->setFills(handle->second, std::move(fills), fillStyleOf(key, s.layerVisible(key.layer)));
      }
    }
    if (layersChanged || u.restyle) {
      for (const auto& [key, handle] : s.batchHandles) {
        if (dirty.count(key)) continue;
        s.viewport->setLineStyle(handle, lineStyleOf(key, s.layerVisible(key.layer), s.ltscale));
        s.viewport->setFillStyle(handle, fillStyleOf(key, s.layerVisible(key.layer)));
      }
      highlight = true;
    }
    if (highlight) updateHighlights(s);
  }

  // Under the lock.
  static void updateHighlights(State& s) {
    auto build = [&](uint64_t key, const std::vector<doc::EntityId>& ids, float alpha) {
      draw2d::LineMesh mesh;
      bool originSet = false;
      for (doc::EntityId id : ids) {
        auto it = s.drawn.find(id);
        if (it == s.drawn.end()) continue;
        if (!originSet && !it->second.item.bounds.empty()) {
          mesh.origin = {std::round(it->second.item.bounds.centre().x), std::round(it->second.item.bounds.centre().y)};
          originSet = true;
        }
        for (const auto& part : it->second.item.parts) {
          if (!s.layerVisible(part.layer)) continue;
          for (const auto& st : part.strokes) mesh.append(st);
          for (const auto& f : part.fills) {  // fills are outlined
            for (draw2d::Stroke r : f) {
              if (!r.empty()) r.push_back(r.front());
              mesh.append(r);
            }
          }
        }
      }
      if (mesh.vertices.empty()) {
        s.viewport->removeLines(key);
        return;
      }
      LineStyle st;
      st.rgba[0] = 0.10f;
      st.rgba[1] = 0.45f;
      st.rgba[2] = 0.95f;
      st.rgba[3] = alpha;
      st.widthPx = 7;
      st.priority = 3;
      s.viewport->setLines(key, std::move(mesh), st);
    };
    build(kSelectionKey, s.selection, 0.45f);
    std::vector<doc::EntityId> hover;
    if (s.hover != doc::kNoEntity) hover.push_back(s.hover);
    build(kHoverKey, hover, 0.25f);
  }

  static void requestSync(const std::shared_ptr<State>& s) {
    {
      std::lock_guard lock(s->mutex);
      if (!s->viewport) return;
      if (s->syncQueued) {
        s->syncAgain = true;
        return;
      }
      s->syncQueued = true;
    }
    std::weak_ptr<State> weak = s;
    jobs::Job::start([weak](Progress&) {
      if (auto st = weak.lock()) sync(st);
    }, nullptr, *s->pool);
  }

  // Reads the committed document and brings the viewport in line. Runs on the pool, one at a
  // time (syncQueued); a request arriving meanwhile runs another pass.
  static void sync(const std::shared_ptr<State>& s) {
    for (;;) {
      // Committed state only, read outside our lock (document locks are independent).
      const uint64_t revision = s->doc->revision();
      std::map<doc::EntityId, doc::Entity> layers;
      for (doc::EntityId id : s->doc->list("layer")) {
        if (auto e = s->doc->get(id)) layers.emplace(id, std::move(*e));
      }
      std::vector<doc::Entity> boxes;
      for (doc::EntityId id : s->doc->list("box")) {
        if (auto e = s->doc->get(id)) boxes.push_back(std::move(*e));
      }
      Update2D update = prepare2d(*s, revision);

      std::unique_lock lock(s->mutex);
      if (!s->viewport) return;
      std::optional<plan::Model3D> model = std::move(update.model);
      if (update.obstacles) {
        s->obstacles = std::move(*update.obstacles);
        s->walkStart = update.walkStart;
      }
      apply2d(*s, std::move(update));  // also layer visibility, which needs no redraw
      if (model) show3d(*s, std::move(*model));
      std::map<doc::EntityId, bool> present;
      for (const doc::Entity& b : boxes) {
        present[b.id] = true;
        const BoxShape shape{number(b, "x"), number(b, "y"), number(b, "z"),
                             number(b, "width"), number(b, "depth"), number(b, "height")};
        ItemStyle style;
        uint32_t rgba = colourOf(b);
        auto layer = layers.find(refOf(b, "layer"));
        if (layer != layers.end()) {
          if (rgba == 0) rgba = colourOf(layer->second);
          style.visible = boolOf(layer->second, "visible", true);
        }
        if (rgba != 0) {
          style.rgb[0] = float((rgba >> 24) & 0xFF) / 255.0f;
          style.rgb[1] = float((rgba >> 16) & 0xFF) / 255.0f;
          style.rgb[2] = float((rgba >> 8) & 0xFF) / 255.0f;
        }
        auto [it, inserted] = s->shown.try_emplace(b.id);
        Shown& sh = it->second;
        const bool reshape = inserted || !(sh.shape == shape);
        sh.style = style;
        if (reshape) {
          sh.shape = shape;
          sh.meshed = false;
          startMesh(s, b.id, sh);
        } else if (sh.meshed) {
          s->viewport->setItemStyle(b.id, style);
        }
      }
      for (auto it = s->shown.begin(); it != s->shown.end();) {
        if (present.count(it->first)) {
          ++it;
          continue;
        }
        s->viewport->removeItem(it->first);
        if (auto job = s->meshing.find(it->first); job != s->meshing.end()) {
          job->second->cancel();
          s->meshing.erase(job);
        }
        it = s->shown.erase(it);
      }
      if (s->shown.empty() && s->drawn.empty()) s->fitted = false;
      s->syncedRevision = revision;
      if (s->syncAgain) {
        s->syncAgain = false;
        continue;
      }
      s->syncQueued = false;
      maybeSettle(*s);
      return;
    }
  }

  // Under the lock: the plan's 3D preview, one item per surface.
  static void show3d(State& s, plan::Model3D&& model) {
    for (int k = 0; k < plan::kSurfaceCount; ++k) {
      const uint64_t key = kPlanItemKey + uint64_t(k);
      geom::Mesh& m = model.parts[k];
      if (m.indices.empty()) {
        s.viewport->removeItem(key);
        continue;
      }
      const uint32_t rgba = plan::surfaceColour(plan::Surface(k));
      ItemStyle style;
      for (int c = 0; c < 3; ++c) style.rgb[c] = float((rgba >> (24 - 8 * c)) & 0xFF) / 255.0f;
      style.alpha = float(rgba & 0xFF) / 255.0f;
      if (plan::Surface(k) == plan::Surface::Glass) m.edgePositions.clear();  // panes without outlines
      s.viewport->setItem(key, std::move(m), style);
    }
  }

  // Under the lock.
  static void startMesh(const std::shared_ptr<State>& s, doc::EntityId id, Shown& sh) {
    if (auto old = s->meshing.find(id); old != s->meshing.end()) old->second->cancel();
    const uint64_t gen = sh.generation = s->nextGeneration++;
    const BoxShape shape = sh.shape;
    auto result = std::make_shared<geom::Mesh>();
    std::weak_ptr<State> weak = s;
    s->meshing[id] = jobs::Job::start(
        [shape, result](Progress& p) {
          *result = geom::meshShape(geom::makeBoxAt(shape.x, shape.y, shape.z, shape.width, shape.depth, shape.height),
                                    {}, &p);
        },
        [weak, id, gen, result](jobs::Job& job) {
          auto st = weak.lock();
          if (!st) return;
          std::lock_guard lock(st->mutex);
          auto running = st->meshing.find(id);
          auto sh = st->shown.find(id);
          const bool current = sh != st->shown.end() && sh->second.generation == gen;
          if (current && running != st->meshing.end()) st->meshing.erase(running);
          if (!st->viewport || !current) {
            maybeSettle(*st);
            return;
          }
          if (job.error()) {
            try {
              std::rethrow_exception(job.error());
            } catch (const Error& e) {
              if (e.kind() != ErrorKind::Cancelled) ++st->failures;
            } catch (...) {
              ++st->failures;
            }
            st->viewport->removeItem(id);
          } else {
            st->viewport->setItem(id, std::move(*result), sh->second.style);
            sh->second.meshed = true;
          }
          maybeSettle(*st);
        },
        *s->pool);
  }

  // Under the lock: frame the scene once the first complete picture is in, and wake waiters.
  static void maybeSettle(State& s) {
    if (s.busy()) return;
    if (!s.fitted && s.viewport) {
      // Frame the first complete picture; an empty scene stays unframed, so the first boxes
      // added to a new document are framed too.
      s.viewport->fitAll();
      s.fitted = !s.shown.empty() || !s.drawn.empty();
    }
    s.idle.notify_all();
  }
};

DocumentView::DocumentView(Viewport& viewport, std::shared_ptr<doc::Document> doc, jobs::Pool& pool)
    : state_(std::make_shared<State>()) {
  if (!doc) throw Error(ErrorKind::InvalidArgument, "null document");
  state_->viewport = &viewport;
  state_->doc = std::move(doc);
  state_->pool = &pool;
  viewport.clearItems();
  std::weak_ptr<State> weak = state_;
  listener_ = state_->doc->addListener([weak](uint64_t, const std::vector<doc::EntityId>&) {
    if (auto s = weak.lock()) State::requestSync(s);
  });
  // Zooming in past the drawn curves' tolerance (or far out) regenerates them.
  viewport.setView2DListener([weak](const View2D& v) {
    auto s = weak.lock();
    if (!s) return;
    const int level = std::clamp(int(std::floor(std::log2(std::max(1e-12, 0.25 * v.mmPerPixel)))), kMinLevel, kMaxLevel);
    const int old = s->wantedLevel.exchange(level);
    if (old != level) State::requestSync(s);
  });
  State::requestSync(state_);
}

DocumentView::~DocumentView() {
  state_->doc->removeListener(listener_);  // no new syncs after this
  Viewport* vp = nullptr;
  {
    std::lock_guard lock(state_->mutex);
    vp = state_->viewport;
  }
  if (vp) vp->setView2DListener({});  // waits for the render thread: not under our lock
  std::lock_guard lock(state_->mutex);
  state_->viewport = nullptr;
  for (auto& [id, job] : state_->meshing) job->cancel();
  state_->meshing.clear();
  state_->idle.notify_all();
}

bool DocumentView::waitIdle(std::chrono::milliseconds timeout) {
  std::unique_lock lock(state_->mutex);
  return state_->idle.wait_for(lock, timeout, [this] {
    return !state_->viewport || (!state_->busy() && state_->syncedRevision == state_->doc->revision());
  });
}

void DocumentView::walkBegin() {
  std::lock_guard lock(state_->mutex);
  State& s = *state_;
  s.walk = {true, s.walkStart.x, s.walkStart.y, plan::kEyeHeight, 90, 0};
  if (s.viewport) s.viewport->setWalkCamera(s.walk.x, s.walk.y, s.walk.z, s.walk.yaw, s.walk.pitch);
}

void DocumentView::walk(double forward, double right, double turnDeg, double lookDeg) {
  if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(turnDeg) || !std::isfinite(lookDeg)) {
    throw Error(ErrorKind::InvalidArgument, "walk steps must be finite");
  }
  std::lock_guard lock(state_->mutex);
  State& s = *state_;
  if (!s.walk.active) throw Error(ErrorKind::State, "not walking");
  const double y = s.walk.yaw * doc::kDegToRad;
  const geom2d::Vec2 ahead{std::cos(y), std::sin(y)}, rightward{std::sin(y), -std::cos(y)};
  const geom2d::Vec2 p = plan::walkStep(s.obstacles, {s.walk.x, s.walk.y}, ahead * forward + rightward * right);
  s.walk.x = p.x;
  s.walk.y = p.y;
  s.walk.yaw = std::fmod(s.walk.yaw + turnDeg, 360.0);
  if (s.walk.yaw < 0) s.walk.yaw += 360;
  s.walk.pitch = std::clamp(s.walk.pitch + lookDeg, -80.0, 80.0);
  if (s.viewport) s.viewport->setWalkCamera(s.walk.x, s.walk.y, s.walk.z, s.walk.yaw, s.walk.pitch);
}

void DocumentView::walkEnd() {
  std::lock_guard lock(state_->mutex);
  state_->walk.active = false;
  if (state_->viewport) state_->viewport->endWalk();
}

DocumentView::Walk DocumentView::walkState() const {
  std::lock_guard lock(state_->mutex);
  return state_->walk;
}

doc::EntityId DocumentView::pick(double x, double y, double tolerance) const {
  std::lock_guard lock(state_->mutex);
  const State& s = *state_;
  s.ensureIndex();
  const geom2d::Vec2 p{x, y};
  const auto filter = s.partFilter();
  doc::EntityId best = doc::kNoEntity;
  double bestD = HUGE_VAL;
  s.index.query(geom2d::Box2{p, p}.inflated(tolerance), [&](doc::EntityId id, const geom2d::Box2&) {
    const Drawn& d = s.drawn.at(id);
    if (id == doc::kDocumentEntity || !s.pickable(d)) return;  // the automatic dimensions
    double dist = draw2d::distanceTo(d.item, p, d.area, filter);
    if (dist >= tolerance) return;
    dist += d.behind * tolerance;
    // Ties (overlapping entities) go to the newest, which is drawn on top.
    if (dist < bestD || (dist == bestD && best != doc::kNoEntity && id > best)) {
      bestD = dist;
      best = id;
    }
  });
  return best;
}

std::vector<doc::EntityId> DocumentView::pickBox(const geom2d::Box2& box, bool crossing) const {
  std::lock_guard lock(state_->mutex);
  const State& s = *state_;
  s.ensureIndex();
  const auto filter = s.partFilter();
  std::vector<doc::EntityId> out;
  s.index.query(box, [&](doc::EntityId id, const geom2d::Box2&) {
    const Drawn& d = s.drawn.at(id);
    if (id == doc::kDocumentEntity || !s.pickable(d)) return;  // the automatic dimensions
    if (crossing ? draw2d::crosses(d.item, box, filter) : draw2d::inside(d.item, box, filter)) out.push_back(id);
  });
  std::sort(out.begin(), out.end());
  return out;
}

void DocumentView::setSelection(std::vector<doc::EntityId> ids) {
  std::sort(ids.begin(), ids.end());
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  std::lock_guard lock(state_->mutex);
  if (!state_->viewport || ids == state_->selection) return;
  state_->selection = std::move(ids);
  State::updateHighlights(*state_);
}

void DocumentView::setTints(std::unordered_map<doc::EntityId, uint32_t> tints) {
  std::lock_guard lock(state_->mutex);
  State& s = *state_;
  if (!s.viewport || tints == s.tints) return;
  s.tints = std::move(tints);
  State::Update2D u;
  for (const auto& [id, d] : s.drawn) {
    const auto t = s.tints.find(id);
    if (d.tint != (t == s.tints.end() ? 0 : t->second)) u.items.emplace_back(id, d);
  }
  if (u.items.empty()) return;
  u.layers = s.layerStates;
  State::apply2d(s, std::move(u));
}

void DocumentView::setHover(doc::EntityId id) {
  std::lock_guard lock(state_->mutex);
  if (!state_->viewport || id == state_->hover) return;
  state_->hover = id;
  State::updateHighlights(*state_);
}

void DocumentView::visit(const geom2d::Box2& box,
                         const std::function<void(doc::EntityId, const draw2d::Item&)>& f) const {
  std::lock_guard lock(state_->mutex);
  const State& s = *state_;
  s.ensureIndex();
  s.index.query(box, [&](doc::EntityId id, const geom2d::Box2&) {
    const Drawn& d = s.drawn.at(id);
    if (s.layerVisible(d.layer)) f(id, d.item);
  });
}

draw2d::SnapResult DocumentView::snap(const draw2d::SnapQuery& q) const {
  std::lock_guard lock(state_->mutex);
  const State& s = *state_;
  s.ensureIndex();
  std::vector<draw2d::SnapCandidate> near;
  s.index.query(geom2d::Box2{q.cursor, q.cursor}.inflated(q.aperture), [&](doc::EntityId id, const geom2d::Box2&) {
    const Drawn& d = s.drawn.at(id);
    if (s.layerVisible(d.layer)) near.push_back({id, &d.snap});
  });
  std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
  return draw2d::snap(near, q);
}

size_t DocumentView::drawnCount() const {
  std::lock_guard lock(state_->mutex);
  return state_->drawn.size();
}

uint64_t DocumentView::failures() const {
  std::lock_guard lock(state_->mutex);
  return state_->failures;
}

}  // namespace aiocad::render
