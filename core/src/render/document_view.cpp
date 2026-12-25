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
#include "document/sheets.h"
#include "draw2d/index.h"
#include "draw2d/linetypes.h"
#include "error.h"
#include "geom/mesh_data.h"
#include "part/pick.h"
#include "plan/drawing.h"
#include "plan/mesh.h"
#include "plan/walk.h"
#include "sheet/drawing.h"

namespace aiocad::render {

namespace {

// A body or sketch in the viewport.
struct Shown {
  part::BodyMeshPtr mesh;
  ItemStyle style;
};

PictureMesh meshOf(const draw2d::Placed& p) {
  PictureMesh m;
  for (const geom2d::Vec2 q : p.outline) m.bounds.add(q);
  m.origin = {std::round(m.bounds.centre().x), std::round(m.bounds.centre().y)};
  for (const geom2d::Vec2 q : p.outline) {
    const geom2d::Vec2 at = q - m.origin, uv = p.uv(q);
    m.corners.insert(m.corners.end(), {float(at.x), float(at.y), float(uv.x), float(1 - uv.y)});
  }
  for (uint32_t i = 2; i < p.outline.size(); ++i) m.indices.insert(m.indices.end(), {0, i - 1, i});
  return m;
}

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
  return doc::isCurveType(type) || type == "point" || type == "text" || type == "image" || type == "insert" || type == "dimension" ||
         type == "hatch";
}
// Plan objects (ADR-019) are drawn together: a wall's drawing depends on the walls it joins.
bool planType(std::string_view type) {
  const doc::TypeSpec* t = doc::findType(type);
  return t && t->plan;
}
bool straight(std::string_view type) { return type == "line" || type == "point" || type == "image"; }

// What pictures may take on the graphics card: a side at most, and pixels of all together.
constexpr int kPictureSide = 4096;
constexpr int64_t kPicturePixels = 64'000'000;

struct Drawn {
  draw2d::Item item;
  doc::EntityId layer = 0;  // the entity's own layer (locking)
  bool area = false;        // text: picked anywhere inside its bounds
  double behind = 0;        // picked this much later (of the tolerance) than objects as near
  bool curved = false;      // regenerated when the tolerance changes
  draw2d::SnapGeometry snap;  // exact geometry
  uint32_t tint = 0;          // drawn in this colour instead (0: its own)
  std::shared_ptr<const sheet::Shown> onSheet;  // null: it isn't on a sheet
  geom2d::Box2 frame;  // of a view on a sheet: picked anywhere inside, and highlighted as this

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
constexpr uint64_t kSelectionKey = UINT64_MAX - 1, kHoverKey = UINT64_MAX - 2, kPaperKey = UINT64_MAX - 3;
// The item with what is on the floor below, faintly: not an entity.
constexpr doc::EntityId kFloorBelow = UINT64_MAX - 10;
// The plan's 3D preview: one viewport item per surface (walls, glass, ...) and colour, after the entities' ids.
constexpr uint64_t kPlanItemKey = uint64_t(1) << 61;
// Highlights in 3D.
// The faces a section cut are items of their own, in another colour: this and the body's id.
constexpr uint64_t kCutKey = uint64_t(1) << 62;
constexpr uint64_t kSelectedShapesKey = UINT64_MAX - 201, kHoveredShapesKey = UINT64_MAX - 202;

constexpr float kMinDashRepeat = 14;  // logical pixels

// `trueWidth`: on paper, where lines are as wide, and dashes as long, as they are printed.
LineStyle lineStyleOf(const draw2d::BatchKey& key, bool visible, double ltscale, bool trueWidth) {
  LineStyle st;
  const uint32_t c = key.style.rgba;
  st.rgba[0] = float((c >> 24) & 0xFF) / 255.0f;
  st.rgba[1] = float((c >> 16) & 0xFF) / 255.0f;
  st.rgba[2] = float((c >> 8) & 0xFF) / 255.0f;
  st.rgba[3] = float(c & 0xFF) / 255.0f;
  st.widthPx = std::max(1.0f, key.style.weight / kMmPerPixelWeight);
  if (trueWidth) {
    st.widthMm = std::max(0.05f, key.style.weight);
  } else {
    st.minRepeatPx = kMinDashRepeat;
  }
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
  std::shared_ptr<part::Engine> parts;
  part::PartPtr shownParts;  // the state that was synced last
  doc::Shapes selectedShapes, hoveredShapes;
  doc::EntityId sketch = 0;        // the one shown in 2D
  doc::EntityId syncedSketch = 0;  // by the last sync
  doc::EntityId sheet = 0, syncedSheet = 0;  // the same for sheets; never both
  doc::EntityId assembly = 0, shownAssembly = 0, framedAssembly = 0;  // the one 3D shows, by the last sync
  doc::EntityId floor = 0, syncedFloor = 0;  // the level the drawing shows; 0: the ground floor
  bool byLayer = false, syncedByLayer = false;  // the plan in 3D is in the colours of its layers
  size_t planItems = 0;                         // of the plan in 3D
  bool upTo = false, syncedUpTo = false;     // 3D leaves out the floors above it
  uint64_t syncedRevision = UINT64_MAX;  // revision the last sync read
  bool syncQueued = false;
  bool syncAgain = false;
  bool fitted = false;  // framed since the scene last became non-empty
  doc::EntityId framed = 0;  // the sketch or sheet the 2D view was framed for

  // ---- 2D, under `mutex` unless noted
  draw2d::Scene scene2d;  // sync only (one sync at a time)
  uint64_t synced2d = 0;   // sync only
  bool first2d = true;     // sync only
  doc::EntityId space2d = 0;           // sync only: what is drawn, the drawing (0) or a sketch
  int drawnLevel = INT_MIN;           // sync only: tolerance level of the drawn curves
  std::atomic<int> wantedLevel{-2};   // from the 2D view (0.25 px at 1 mm per pixel)
  double ltscale = 1;                 // sync only
  sheet::Drawer sheets;               // sync only
  plan::Floors floors;                // sync only
  struct Built {
    plan::FloorPtr floor;
    std::vector<plan::Furniture> furniture;
    plan::Look look;
    std::shared_ptr<const plan::Model3D> model;
  };
  std::vector<Built> built;           // sync only: the floors as they are in 3D
  sheet::PartViewsPtr sheetParts;     // sync only: what the views on the sheet were drawn from
  std::map<doc::EntityId, std::shared_ptr<const sheet::Shown>> sheetItems;  // sync only
  bool paper = false;                 // what is drawn is a sheet
  std::unordered_map<doc::EntityId, Drawn> drawn;
  std::map<draw2d::BatchKey, std::set<doc::EntityId>> batchMembers;
  std::map<draw2d::BatchKey, uint64_t> batchHandles;
  uint64_t nextHandle = 1;
  std::map<doc::EntityId, std::vector<uint64_t>> pictureHandles;  // as many as the drawn item has
  std::map<std::string, int64_t> pixels;  // pictures the viewport has, and how many pixels of them
  std::unordered_map<doc::EntityId, LayerState> layerStates;
  mutable draw2d::Index index;
  mutable bool indexDirty = true;
  std::vector<doc::EntityId> selection;
  doc::EntityId hover = doc::kNoEntity;
  std::unordered_map<doc::EntityId, uint32_t> tints;
  // Walking (under `mutex`): what blocks the walker, where a walk starts, and the walker.
  plan::Walkway way;
  plan::Walker walkStart;
  DocumentView::Walk walk;
  bool walkFresh = false;  // hasn't moved yet

  bool busy() const { return syncQueued; }

  bool layerVisible(doc::EntityId layer) const {
    auto it = layerStates.find(layer);
    return it == layerStates.end() || it->second.visible;
  }
  // Drawn, but nothing one can pick: the automatic dimensions, the frame of a sheet, the floor below.
  bool isNote(doc::EntityId id) const {
    return id == doc::kDocumentEntity || id == kFloorBelow || (id != 0 && (id == sheet || id == floor));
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
    for (const auto& [id, d] : drawn) {
      geom2d::Box2 b = d.item.bounds;
      b.add(d.frame);
      boxes.emplace_back(id, b);
    }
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
    std::optional<plan::Walkway> way;  // with the model
    plan::Walker walkStart;
    std::optional<geom2d::Vec2> paper;  // a sheet of this size is shown
    std::vector<std::pair<std::string, media::Pixels>> pixels;  // of pictures not shown before
    bool any() const { return full || restyle || !removed.empty() || !items.empty(); }
  };

  // Sync thread: reads the changes since the last 2D sync and draws what they affect.
  static Update2D prepare2d(State& s, uint64_t revision, doc::EntityId space, bool upTo, bool byLayer, const sheet::PartViewsPtr& parts) {
    Update2D u;
    const int level = std::clamp(s.wantedLevel.load(), kMinLevel, kMaxLevel);
    const bool regen = s.drawnLevel != INT_MIN && (level < s.drawnLevel || level > s.drawnLevel + 2);
    bool complete = !s.first2d;
    std::vector<doc::EntityId> changed;
    if (complete) changed = s.doc->changedSince(s.synced2d, &complete);
    bool redrawAll = space != s.space2d, replan = false, furnish = false, rehide = false;
    s.space2d = space;
    const auto here = [&](const doc::Entity& e) { return refOf(e, "owner") == space; };
    bool modelChanged = !complete, sheetChanged = redrawAll || !complete || parts != s.sheetParts;
    // On another sketch or sheet, which doesn't show.
    const auto elsewhere = [&](const doc::Entity* e) {
      const doc::EntityId owner = e ? refOf(*e, "owner") : 0;
      if (owner == 0 || owner == space) return false;
      const doc::Entity* o = s.scene2d.find(owner);
      return o && (o->type == "sketch" || o->type == "sheet");
    };
    const auto isLevel = [&](doc::EntityId id) {
      const doc::Entity* e = id ? s.scene2d.find(id) : nullptr;
      return e && e->type == "level";
    };
    // On a floor other than the one that shows: only the 3D view and what shows through can change.
    const auto onOtherFloor = [&](const doc::Entity* e) {
      const doc::EntityId owner = e ? refOf(*e, "owner") : space;
      return owner != space && (owner == 0 || isLevel(owner)) && (space == 0 || isLevel(space));
    };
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
        const doc::EntityId owner = now ? refOf(*now, "owner") : old ? refOf(*old, "owner") : 0;
        const doc::Entity* o = owner ? s.scene2d.find(owner) : nullptr;
        if (type != "sheet" && type != "view" && !(o && o->type == "sheet")) modelChanged = true;
        sheetChanged = true;
        // In a block, or it changes places.
        const bool member = (old && !here(*old)) || (now && !here(*now));
        if (type == "layer") {
          // Visibility changes only the plan in 3D, locking nothing; anything else restyles its entities.
          if (!old || !now || old->props.size() != now->props.size()) {
            redrawAll = true;
          } else {
            for (const auto& [k, v] : now->props) {
              if (k == "locked") continue;
              auto o = old->props.find(k);
              if (o != old->props.end() && o->second == v) continue;
              (k == "visible" ? rehide : redrawAll) = true;
            }
          }
        } else if ((!old || elsewhere(old)) && (!now || elsewhere(&*now))) {
          // Nothing to see here.
        } else if ((drawnType(type) || planType(type)) && (!old || onOtherFloor(old)) && (!now || onOtherFloor(now ? &*now : nullptr))) {
          replan = replan || planType(type);
          furnish = furnish || type == "insert";
        } else if (type == "block" || (member && type != "level")) {
          redrawAll = true;  // inserts show it (M2: all redrawn; blocks are rarely edited)
        } else if (type == "dim_style" || type == "font") {
          redrawAll = true;
        } else if (type == "document") {
          redrawAll = redrawAll || !old || !now || !(old->props == now->props);
        } else if (type == "level") {
          replan = true;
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
    if (modelChanged) s.sheets.modelChanged();
    const doc::Entity* page = space ? s.scene2d.find(space) : nullptr;
    if (page && page->type != "sheet") page = nullptr;
    if (page) {
      u.paper = doc::sheetSize(*page);
      if (redrawAll) u.full = true;
      if (u.full) s.sheetItems.clear();
      if (sheetChanged || regen) {
        sheet::Options sopt;
        sopt.tolerance = std::min(opt.tolerance, 0.05);
        sopt.parts = parts;
        const doc::Entity* document = s.scene2d.find(doc::kDocumentEntity);
        sopt.texts["document"] = document ? document->name : "";
        std::map<doc::EntityId, std::shared_ptr<const sheet::Shown>> now;
        for (auto& shown : s.sheets.draw(s.scene2d, space, sopt)) {
          now[shown->id] = shown;
          const auto was = s.sheetItems.find(shown->id);
          if (was != s.sheetItems.end() && was->second == shown) continue;
          const doc::Entity* e = s.scene2d.find(shown->id);
          Drawn d;
          d.item = shown->item;
          d.layer = e ? refOf(*e, "layer") : doc::kNoEntity;
          d.area = e && (e->type == "text" || e->type == "field" || e->type == "table");
          d.behind = !e ? 0 : e->type == "view" ? 2 : e->type == "dimension" ? 0.25 : e->type == "hatch" ? 1 : 0;
          if (e && e->type == "view") d.frame = shown->area;
          d.onSheet = std::move(shown);
          u.items.emplace_back(d.onSheet->id, std::move(d));
        }
        for (const auto& [id, _] : s.sheetItems) {
          if (!now.count(id)) u.removed.push_back(id);
        }
        s.sheetItems = std::move(now);
        s.sheetParts = parts;
      }
    } else if (redrawAll) {
      u.full = true;
      s.scene2d.forEach([&](const doc::Entity& e) {
        if (drawnType(e.type) && here(e)) drawOne(e);
      });
    } else {
      // A new level of detail redraws what is curved, besides what changed since the last time.
      if (regen) {
        s.scene2d.forEach([&](const doc::Entity& e) {
          if (drawnType(e.type) && here(e) && !straight(e.type)) redraw.push_back(e.id);
        });
      }
      std::sort(redraw.begin(), redraw.end());
      redraw.erase(std::unique(redraw.begin(), redraw.end()), redraw.end());
      for (doc::EntityId id : redraw) {
        const doc::Entity* e = s.scene2d.find(id);
        if (!e) continue;
        if (here(*e)) {
          drawOne(*e);
        } else {
          u.removed.push_back(id);
        }
      }
    }
    if (!page) s.sheetItems.clear();
    // The plan: rebuilt whole when any plan object, layer or setting changes (7 ms for 200 walls).
    if (replan || redrawAll || regen || furnish || rehide || upTo != s.syncedUpTo || byLayer != s.syncedByLayer) {
      s.syncedUpTo = upTo;
      s.syncedByLayer = byLayer;
      std::vector<doc::Entity> objects;
      s.scene2d.forEach([&](const doc::Entity& e) {
        if (plan::isPlanInput(e.type)) objects.push_back(e);
      });
      std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
      const bool onFloor = space == 0 || isLevel(space);
      const std::vector<plan::FloorPtr> floors = s.floors.build(objects);
      const plan::FloorPtr shownFloor = plan::floorAt(floors, onFloor ? space : 0);
      // In 3D: each floor at its height. One that didn't change is only copied.
      std::vector<State::Built> now;
      std::vector<const doc::Entity*> all;
      s.scene2d.forEach([&](const doc::Entity& e) { all.push_back(&e); });
      const plan::Look look = plan::lookOf(all, byLayer);
      u.model.emplace();
      for (const plan::FloorPtr& f : floors) {
        State::Built b{f, plan::furnitureOf(s.scene2d, f->in.floor), look, nullptr};
        for (const State::Built& was : s.built) {
          if (was.floor == f && was.furniture == b.furniture && was.look == look) b.model = was.model;
        }
        if (!b.model) b.model = std::make_shared<plan::Model3D>(plan::model3d(*f, b.furniture, look));
        if (!upTo || f->storey.floor <= shownFloor->storey.floor) plan::append(*u.model, *b.model, f->storey.floor);
        now.push_back(std::move(b));
      }
      s.built = std::move(now);
      u.way = plan::walkwayOf(floors);
      u.walkStart = {plan::walkStart(shownFloor->plan), shownFloor->storey.floor};
      if (onFloor && (replan || redrawAll || regen)) {
        // Redrawn below: the notes (automatic dimensions, stairs from below) and the floor below.
        u.removed.push_back(space ? space : doc::kDocumentEntity);
        u.removed.push_back(kFloorBelow);
        plan::DrawOptions popt;
        popt.tolerance = opt.tolerance;
        const auto at = std::find(floors.begin(), floors.end(), shownFloor);
        if (shownFloor->storey.below && at != floors.begin()) {
          const plan::Floor& f = **std::prev(at);
          Drawn d;
          d.item.id = kFloorBelow;
          d.layer = doc::kNoEntity;
          for (auto& pd : plan::draw(s.scene2d, f.in, f.plan, popt)) {
            const doc::Entity* e = s.scene2d.find(pd.id);
            if (!e || !planType(e->type) || e->type == "room" || e->type == "stair" || e->type == "roof") continue;
            for (auto& part : pd.item.parts) {
              part.style.rgba = (part.style.rgba & 0xFFFFFF00u) | (part.style.rgba & 0xFF) / 4;
              part.style.weight = std::min(part.style.weight, 0.18f);
              d.item.parts.push_back(std::move(part));
            }
            d.item.bounds.add(pd.item.bounds);
            d.snap.curves.insert(d.snap.curves.end(), pd.snap.curves.begin(), pd.snap.curves.end());
            d.snap.points.insert(d.snap.points.end(), pd.snap.points.begin(), pd.snap.points.end());
          }
          u.items.emplace_back(kFloorBelow, std::move(d));
        }
        for (auto& pd : plan::draw(s.scene2d, shownFloor->in, shownFloor->plan, popt)) {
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
    for (const auto& [id, d] : u.items) {
      for (const draw2d::Placed& p : d.item.pictures) {
        if (s.pixels.count(p.media)) continue;
        const media::PicturePtr picture = s.doc->picture(p.media);
        if (!picture) continue;
        int64_t used = 0;
        for (const auto& [_, n] : s.pixels) used += n;
        const auto needs = [&](int side) {
          const double k = std::min(1.0, double(side) / std::max(picture->width, picture->height));
          return int64_t(k * picture->width * k * picture->height);
        };
        int side = kPictureSide;
        while (side > 256 && used + needs(side) > kPicturePixels) side /= 2;
        media::Pixels pixels;
        try {
          pixels = media::decode(*picture, side);
          media::multiplyAlpha(pixels);
        } catch (const Error&) {  // damaged: only its frame shows
        }
        s.pixels[p.media] = int64_t(pixels.width) * pixels.height;
        u.pixels.emplace_back(p.media, std::move(pixels));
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
    bool pictures = false;
    auto forgetPictures = [&](doc::EntityId id) {
      const auto it = s.pictureHandles.find(id);
      if (it == s.pictureHandles.end()) return;
      for (const uint64_t handle : it->second) s.viewport->removePicture(handle);
      s.pictureHandles.erase(it);
      pictures = true;
    };
    for (auto& [name, pixels] : u.pixels) s.viewport->setPixels(name, std::move(pixels));
    auto forget = [&](doc::EntityId id) {
      auto it = s.drawn.find(id);
      if (it == s.drawn.end()) return;
      for (const auto& part : it->second.item.parts) {
        const draw2d::BatchKey key = it->second.batch(part);
        s.batchMembers[key].erase(id);
        dirty.insert(key);
      }
      forgetPictures(id);
      s.drawn.erase(it);
    };
    if (u.full) {
      for (auto& [key, members] : s.batchMembers) dirty.insert(key);
      s.batchMembers.clear();
      while (!s.pictureHandles.empty()) forgetPictures(s.pictureHandles.begin()->first);
      s.drawn.clear();
    }
    if (u.paper) {
      const geom2d::Vec2 size = *u.paper;
      const draw2d::Stroke edge{{0, 0}, {size.x, 0}, size, {0, size.y}, {0, 0}};
      draw2d::FillMesh fill;
      fill.append({{edge.begin(), edge.end() - 1}});
      FillStyle white;
      white.rgba[0] = white.rgba[1] = white.rgba[2] = 0.988f;  // pure white stands for the foreground
      white.priority = 1;
      s.viewport->setFills(kPaperKey, std::move(fill), white);
      draw2d::LineMesh lines;
      lines.append(edge);
      LineStyle grey;
      grey.rgba[0] = grey.rgba[1] = grey.rgba[2] = 0.62f;
      grey.priority = 1;
      s.viewport->setLines(kPaperKey, std::move(lines), grey);
    } else if (s.paper) {
      s.viewport->removeFills(kPaperKey);
      s.viewport->removeLines(kPaperKey);
    }
    s.paper = u.paper.has_value();
    const double ltscale = s.paper ? sheet::kPatternScale : s.ltscale;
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
      if (d.item.parts.empty() && d.item.pictures.empty()) continue;
      const auto tint = s.tints.find(id);
      d.tint = tint == s.tints.end() ? 0 : tint->second;
      for (const auto& part : d.item.parts) {
        const draw2d::BatchKey key = d.batch(part);
        s.batchMembers[key].insert(id);
        dirty.insert(key);
      }
      for (const draw2d::Placed& p : d.item.pictures) {
        s.pictureHandles[id].push_back(s.nextHandle);
        s.viewport->setPicture(s.nextHandle++, meshOf(p), p.media, {});
        pictures = true;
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
    if (pictures) {
      std::set<std::string> shown;
      for (const auto& [id, handles] : s.pictureHandles) {
        for (const draw2d::Placed& p : s.drawn.at(id).item.pictures) shown.insert(p.media);
      }
      std::erase_if(s.pixels, [&](const auto& p) {
        if (shown.count(p.first)) return false;
        s.viewport->removePixels(p.first);
        return true;
      });
    }
    if (pictures || layersChanged || u.restyle) {
      uint16_t order = 0;
      for (const auto& [id, handles] : s.pictureHandles) {
        const draw2d::Item& item = s.drawn.at(id).item;
        for (size_t k = 0; k < handles.size(); ++k) {
          const draw2d::Placed& p = item.pictures[k];
          s.viewport->setPictureStyle(handles[k], {p.opacity, s.layerVisible(p.layer), order});
          if (order < 20000) ++order;
        }
      }
    }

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
        s.viewport->setLines(handle->second, std::move(mesh), lineStyleOf(key, s.layerVisible(key.layer), ltscale, s.paper));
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
        s.viewport->setLineStyle(handle, lineStyleOf(key, s.layerVisible(key.layer), ltscale, s.paper));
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
        if (const geom2d::Box2& f = it->second.frame; !f.empty()) {
          mesh.append({f.min, {f.max.x, f.min.y}, f.max, {f.min.x, f.max.y}, f.min});
          continue;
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
      doc::EntityId sketch = 0, sheet = 0, floor = 0;
      bool upTo = false, byLayer = false;
      {
        std::lock_guard lock(s->mutex);
        sketch = s->sketch;
        sheet = s->sheet;
        floor = s->floor;
        upTo = s->upTo;
        byLayer = s->byLayer;
      }
      const part::PartPtr parts = s->parts->state();
      std::vector<std::pair<doc::Entity, part::BodyMeshPtr>> solids;  // and sketches
      const auto add = [&](const std::map<doc::EntityId, part::BodyMeshPtr>& all) {
        for (const auto& [id, mesh] : all) {
          if (auto e = s->doc->get(id)) solids.emplace_back(std::move(*e), mesh);
        }
      };
      // Until the engine has got to the assembly, or back from it, what it has.
      const doc::EntityId assembly = parts->assembly;
      const bool together = sketch == 0 && assembly != 0;
      if (sketch != 0 && parts->sketch == sketch) add(parts->behind);
      else if (parts->section && parts->section->assembly == (together ? assembly : 0)) add(parts->section->meshes);
      else add(together ? parts->placed : parts->meshes);
      if (sketch == 0 && !together) add(parts->sketches);
      std::map<doc::EntityId, doc::Entity> bodies;  // that instances are of
      if (together) {
        for (const auto& [i, _] : solids) {
          const doc::EntityId body = refOf(i, "body");
          if (auto e = bodies.contains(body) ? std::nullopt : s->doc->get(body)) bodies.emplace(body, std::move(*e));
        }
      }
      std::optional<Viewport::Plane> plane;
      if (const part::StepState* st = sketch ? parts->step(sketch) : nullptr; st && st->sketch) {
        const gp_Ax3& a = st->sketch->frame.axes;
        plane.emplace();
        for (int k = 0; k < 3; ++k) {
          plane->origin[k] = a.Location().Coord(k + 1);
          plane->x[k] = a.XDirection().Coord(k + 1);
          plane->y[k] = a.YDirection().Coord(k + 1);
        }
      }
      Update2D update = prepare2d(*s, revision, sheet ? sheet : sketch ? sketch : floor, upTo, byLayer, parts->views);

      std::unique_lock lock(s->mutex);
      if (!s->viewport) return;
      s->viewport->setPlane(plane);
      std::optional<plan::Model3D> model = std::move(update.model);
      if (update.way) {
        s->way = std::move(*update.way);
        s->walkStart = update.walkStart;
        // Begun before the floor it belongs to was here.
        if (s->walk.active && s->walkFresh) placeWalker(*s);
      }
      apply2d(*s, std::move(update));  // also layer visibility, which needs no redraw
      if (model) show3d(*s, std::move(*model));
      std::set<doc::EntityId> present;
      bool changed = parts != s->shownParts;
      for (const auto& [b, mesh] : solids) {
        present.insert(b.id);
        ItemStyle style;
        style.visible = boolOf(b, "visible", true);
        if (b.type == "sketch") {
          style.overlay = true;
          style.alpha = 0.12f;
          style.rgb[0] = style.edgeRgb[0] = 0.10f;
          style.rgb[1] = style.edgeRgb[1] = 0.45f;
          style.rgb[2] = style.edgeRgb[2] = 0.85f;
          style.edgeWidthPx = 1.6f;
        } else {
          uint32_t rgba = colourOf(b);
          const auto of = b.type == "instance" ? bodies.find(refOf(b, "body")) : bodies.end();
          if (rgba == 0 && of != bodies.end()) rgba = colourOf(of->second);
          auto layer = layers.find(refOf(of != bodies.end() ? of->second : b, "layer"));
          if (layer != layers.end()) {
            if (rgba == 0) rgba = colourOf(layer->second);
            style.visible = style.visible && boolOf(layer->second, "visible", true);
          }
          if (rgba != 0) {
            for (int c = 0; c < 3; ++c) style.rgb[c] = float((rgba >> (24 - 8 * c)) & 0xFF) / 255.0f;
          }
        }
        Shown& sh = s->shown[b.id];
        changed = changed || sh.style.visible != style.visible;
        const bool open = std::find(mesh->cut.begin(), mesh->cut.end(), true) != mesh->cut.end();
        const ItemStyle inside = insideOf(style);
        if (sh.mesh != mesh) {
          s->viewport->setItem(b.id, open ? facesOf(*mesh, false) : mesh->mesh, style);
          if (open) s->viewport->setItem(kCutKey + b.id, facesOf(*mesh, true), inside);
          else s->viewport->removeItem(kCutKey + b.id);
        } else if (!(sh.style == style)) {
          s->viewport->setItemStyle(b.id, style);
          if (open) s->viewport->setItemStyle(kCutKey + b.id, inside);
        }
        sh = {mesh, style};
      }
      for (auto it = s->shown.begin(); it != s->shown.end();) {
        if (present.contains(it->first)) {
          ++it;
          continue;
        }
        s->viewport->removeItem(it->first);
        s->viewport->removeItem(kCutKey + it->first);
        it = s->shown.erase(it);
      }
      s->shownParts = parts;
      if (changed) highlightShapes(*s);
      if (s->shown.empty() && s->drawn.empty()) s->fitted = false;
      s->syncedRevision = revision;
      s->syncedSketch = sketch;
      s->syncedSheet = sheet;
      s->syncedFloor = floor;
      s->shownAssembly = together ? assembly : 0;
      if (s->syncAgain) {
        s->syncAgain = false;
        continue;
      }
      s->syncQueued = false;
      maybeSettle(*s);
      return;
    }
  }

  // What a section cut, or what it left as it was, of a mesh that was cut open.
  static geom::Mesh facesOf(const part::BodyMesh& m, bool cut) {
    geom::Mesh out;
    if (!cut) out = m.mesh, out.indices.clear();
    else out.positions = m.mesh.positions, out.normals = m.mesh.normals;
    for (int k = 0; k < 3; ++k) out.boundsMin[k] = m.mesh.boundsMin[k], out.boundsMax[k] = m.mesh.boundsMax[k];
    for (size_t f = 0; f < m.mesh.faceEnds.size(); ++f) {
      if (m.cut.at(f) != cut) continue;
      out.indices.insert(out.indices.end(), m.mesh.indices.begin() + 3 * ptrdiff_t(f ? m.mesh.faceEnds[f - 1] : 0),
                         m.mesh.indices.begin() + 3 * ptrdiff_t(m.mesh.faceEnds[f]));
    }
    return out;
  }
  // Its colour, clearly redder.
  static ItemStyle insideOf(ItemStyle style) {
    constexpr float red[3] = {0.80f, 0.20f, 0.12f};
    for (int c = 0; c < 3; ++c) style.rgb[c] = 0.45f * style.rgb[c] + 0.55f * red[c];
    return style;
  }

  // Under the lock: the walker, where a walk starts.
  static void placeWalker(State& s) {
    s.walk = {true, s.walkStart.at.x, s.walkStart.at.y, s.walkStart.feet + plan::kEyeHeight, 90, 0};
    s.walkFresh = true;
    if (s.viewport) s.viewport->setWalkCamera(s.walk.x, s.walk.y, s.walk.z, s.walk.yaw, s.walk.pitch);
  }

  // Under the lock: the plan's 3D preview, one item per surface and colour.
  static void show3d(State& s, plan::Model3D&& model) {
    size_t shown = 0;
    for (auto& [part, m] : model.parts) {
      const uint64_t key = kPlanItemKey + shown++;
      const uint32_t rgba = plan::colourOf(part);
      ItemStyle style;
      for (int c = 0; c < 3; ++c) style.rgb[c] = float((rgba >> (24 - 8 * c)) & 0xFF) / 255.0f;
      style.alpha = float(rgba & 0xFF) / 255.0f;
      if (part.first == plan::Surface::Glass) m.edgePositions.clear();  // panes without outlines
      s.viewport->setItem(key, std::move(m), style);
    }
    for (size_t k = shown; k < s.planItems; ++k) s.viewport->removeItem(kPlanItemKey + k);
    s.planItems = shown;
  }

  // Under the lock.
  static void highlightShapes(State& s) {
    const auto build = [&](uint64_t key, const doc::Shapes& refs, float alpha, float width) {
      geom::Mesh m;
      const auto grow = [&](const float* p) {
        for (int k = 0; k < 3; ++k) {
          const bool first = m.positions.empty() && m.edgePositions.empty();
          m.boundsMin[k] = first ? p[k] : std::min(m.boundsMin[k], p[k]);
          m.boundsMax[k] = first ? p[k] : std::max(m.boundsMax[k], p[k]);
        }
      };
      const auto face = [&](const geom::Mesh& from, size_t f) {
        for (uint32_t t = f ? from.faceEnds[f - 1] : 0; t < from.faceEnds[f]; ++t) {
          for (uint32_t c = 0; c < 3; ++c) {
            const size_t v = 3 * size_t(from.indices[3 * t + c]);
            grow(&from.positions[v]);
            m.indices.push_back(uint32_t(m.positions.size() / 3));
            m.positions.insert(m.positions.end(), &from.positions[v], &from.positions[v] + 3);
            m.normals.insert(m.normals.end(), &from.normals[v], &from.normals[v] + 3);
          }
        }
      };
      const auto edge = [&](const geom::Mesh& from, size_t e) {
        const size_t a = 6 * size_t(e ? from.edgeEnds[e - 1] : 0), b = 6 * size_t(from.edgeEnds[e]);
        for (size_t i = a; i < b; i += 3) grow(&from.edgePositions[i]);
        m.edgePositions.insert(m.edgePositions.end(), from.edgePositions.begin() + ptrdiff_t(a), from.edgePositions.begin() + ptrdiff_t(b));
      };
      // A face is outlined by the edges named after it.
      const auto outline = [&](const part::BodyMesh& mesh, const std::string& name) {
        for (size_t e = 0; e < mesh.edges.size(); ++e) {
          const std::string& n = mesh.edges[e].name;
          if (n == name || n.starts_with(name + "&") || n.ends_with("&" + name)) edge(mesh.mesh, e);
        }
      };
      for (const auto& ref : refs) {
        for (const auto& [id, sh] : s.shown) {
          if (!sh.style.visible) continue;
          if (ref.kind == "body" || ref.kind == "sketch") {
            if (ref.of != id) continue;
            for (size_t f = 0; f < sh.mesh->mesh.faceEnds.size(); ++f) face(sh.mesh->mesh, f);
            for (size_t e = 0; e < sh.mesh->mesh.edgeEnds.size(); ++e) edge(sh.mesh->mesh, e);
          } else if (const int i = part::indexOf(*sh.mesh, ref); i >= 0) {
            if (ref.kind == "edge" || ref.kind == "curve") {
              edge(sh.mesh->mesh, size_t(i));
            } else {
              face(sh.mesh->mesh, size_t(i));
              if (ref.kind == "face") outline(*sh.mesh, ref.name);
            }
          }
        }
      }
      if (m.positions.empty() && m.edgePositions.empty()) {
        s.viewport->removeItem(key);
        return;
      }
      ItemStyle st;
      st.overlay = true;
      st.alpha = alpha;
      st.rgb[0] = st.edgeRgb[0] = 1.0f;  // orange: no layer's default, and clear of the sketches' blue
      st.rgb[1] = st.edgeRgb[1] = 0.55f;
      st.rgb[2] = st.edgeRgb[2] = 0.05f;
      st.edgeWidthPx = width;
      s.viewport->setItem(key, std::move(m), st);
    };
    build(kSelectedShapesKey, s.selectedShapes, 0.45f, 3.5f);
    build(kHoveredShapesKey, s.hoveredShapes, 0.22f, 3.0f);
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
    // Its parts may be anywhere.
    if (s.viewport && s.framedAssembly != s.shownAssembly && s.assembly == s.shownAssembly && !s.shown.empty()) {
      if (s.fitted) s.viewport->fitAll();
      s.framedAssembly = s.shownAssembly;
    }
    // A sketch is framed once its solids are behind it; after it, the drawing is as it was left.
    const doc::EntityId space = s.sheet ? s.sheet : s.sketch;
    if (s.viewport && s.framed != space && s.syncedSketch == s.sketch && s.syncedSheet == s.sheet &&
        (!s.sketch || (s.shownParts && s.shownParts->sketch == s.sketch))) {
      s.viewport->frameAside(space != 0);
      s.framed = space;
    }
    s.idle.notify_all();
  }
};

DocumentView::DocumentView(Viewport& viewport, std::shared_ptr<doc::Document> doc, std::shared_ptr<part::Engine> parts,
                           jobs::Pool& pool)
    : state_(std::make_shared<State>()) {
  if (!doc || !parts) throw Error(ErrorKind::InvalidArgument, "null document");
  state_->viewport = &viewport;
  state_->doc = std::move(doc);
  state_->parts = std::move(parts);
  state_->pool = &pool;
  viewport.clearItems();
  std::weak_ptr<State> weak = state_;
  listener_ = state_->doc->addListener([weak](uint64_t, const std::vector<doc::EntityId>&) {
    if (auto s = weak.lock()) State::requestSync(s);
  });
  partListener_ = state_->parts->addListener([weak](const part::PartPtr&) {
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
  state_->doc->removeListener(listener_);  // no new syncs after these
  state_->parts->removeListener(partListener_);
  Viewport* vp = nullptr;
  {
    std::lock_guard lock(state_->mutex);
    vp = state_->viewport;
  }
  if (vp) vp->setView2DListener({});  // waits for the render thread: not under our lock
  if (vp && state_->framed) vp->frameAside(false);
  std::lock_guard lock(state_->mutex);
  state_->viewport = nullptr;
  state_->idle.notify_all();
}

bool DocumentView::waitIdle(std::chrono::milliseconds timeout) {
  const auto until = std::chrono::steady_clock::now() + timeout;
  if (!state_->parts->waitIdle(timeout)) return false;
  std::unique_lock lock(state_->mutex);
  return state_->idle.wait_until(lock, until, [this] {
    return !state_->viewport || (!state_->busy() && state_->syncedRevision == state_->doc->revision() &&
                                 state_->syncedSketch == state_->sketch && state_->syncedSheet == state_->sheet &&
                                 state_->syncedFloor == state_->floor && state_->syncedUpTo == state_->upTo && state_->syncedByLayer == state_->byLayer &&
                                 state_->shownParts == state_->parts->state());
  });
}

void DocumentView::setSketch(doc::EntityId sketch) {
  {
    std::lock_guard lock(state_->mutex);
    if (state_->sketch == sketch) return;
    state_->sketch = sketch;
    if (sketch) state_->sheet = 0;
  }
  state_->parts->setSketch(sketch);
  if (sketch) state_->parts->setSheets({});
  State::requestSync(state_);
}

void DocumentView::setSheet(doc::EntityId sheet) {
  {
    std::lock_guard lock(state_->mutex);
    if (state_->sheet == sheet) return;
    state_->sheet = sheet;
    if (sheet) state_->sketch = 0;
  }
  if (sheet) state_->parts->setSketch(0);
  state_->parts->setSheets(sheet ? std::vector<doc::EntityId>{sheet} : std::vector<doc::EntityId>{});
  State::requestSync(state_);
}

void DocumentView::setAssembly(doc::EntityId assembly) {
  {
    std::lock_guard lock(state_->mutex);
    if (state_->assembly == assembly) return;
    state_->assembly = assembly;
  }
  state_->parts->setAssembly(assembly);
  State::requestSync(state_);
}

void DocumentView::setFloor(doc::EntityId level, bool upTo) {
  {
    std::lock_guard lock(state_->mutex);
    if (state_->floor == level && state_->upTo == upTo) return;
    state_->floor = level;
    state_->upTo = upTo;
  }
  State::requestSync(state_);
}

void DocumentView::setPlanByLayer(bool on) {
  {
    std::lock_guard lock(state_->mutex);
    if (state_->byLayer == on) return;
    state_->byLayer = on;
  }
  State::requestSync(state_);
}

void DocumentView::walkBegin() {
  std::lock_guard lock(state_->mutex);
  State::placeWalker(*state_);
}

void DocumentView::walk(double forward, double right, double turnDeg, double lookDeg) {
  if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(turnDeg) || !std::isfinite(lookDeg)) {
    throw Error(ErrorKind::InvalidArgument, "walk steps must be finite");
  }
  std::lock_guard lock(state_->mutex);
  State& s = *state_;
  if (!s.walk.active) throw Error(ErrorKind::State, "not walking");
  s.walkFresh = false;
  const double y = s.walk.yaw * doc::kDegToRad;
  const geom2d::Vec2 ahead{std::cos(y), std::sin(y)}, rightward{std::sin(y), -std::cos(y)};
  const plan::Walker p = plan::walkStep(s.way, {{s.walk.x, s.walk.y}, s.walk.z - plan::kEyeHeight}, ahead * forward + rightward * right);
  s.walk.x = p.at.x;
  s.walk.y = p.at.y;
  s.walk.z = p.feet + plan::kEyeHeight;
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
    if (s.isNote(id) || !s.pickable(d)) return;
    double dist = !d.frame.empty() && d.frame.contains(p) ? 0 : draw2d::distanceTo(d.item, p, d.area, filter);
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
    if (s.isNote(id) || !s.pickable(d)) return;
    // A view is as large as what is on it: only all of it means the view.
    if (!d.frame.empty()) {
      if (box.contains(d.frame.min) && box.contains(d.frame.max)) out.push_back(id);
      return;
    }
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
  std::vector<draw2d::SnapCandidate> close;
  s.index.query(geom2d::Box2{q.cursor, q.cursor}.inflated(q.aperture), [&](doc::EntityId id, const geom2d::Box2&) {
    const Drawn& d = s.drawn.at(id);
    if (d.onSheet) {
      for (const auto& on : d.onSheet->snaps) {
        if (on.bounds.inflated(q.aperture).contains(q.cursor)) close.push_back({on.of, &on.geometry});
      }
    } else if (s.layerVisible(d.layer)) {
      close.push_back({id == kFloorBelow || id == s.floor ? doc::kNoEntity : id, &d.snap});
    }
  });
  std::sort(close.begin(), close.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
  // A sketch's origin, after what is drawn there.
  static const draw2d::SnapGeometry origin{{}, {{{0, 0}, draw2d::kSnapEndpoint}}};
  if (s.sketch) close.push_back({s.sketch, &origin});
  return draw2d::snap(close, q);
}

doc::EntityId DocumentView::viewAt(double x, double y) const {
  std::lock_guard lock(state_->mutex);
  doc::EntityId best = doc::kNoEntity;
  double size = HUGE_VAL;
  for (const auto& [id, d] : state_->drawn) {
    if (d.frame.empty() || !d.frame.contains({x, y})) continue;
    const double a = (d.frame.max.x - d.frame.min.x) * (d.frame.max.y - d.frame.min.y);
    if (a < size || (a == size && id > best)) best = id, size = a;
  }
  return best;
}

std::optional<DocumentView::SheetHit> DocumentView::shapeAt(double x, double y, double tolerance) const {
  sheet::PartViewsPtr parts;
  std::vector<doc::EntityId> close;
  {
    std::lock_guard lock(state_->mutex);
    if (!state_->sheet || !state_->shownParts) return std::nullopt;
    parts = state_->shownParts->views;
    for (const auto& [id, d] : state_->drawn) {
      if (!d.frame.empty() && d.frame.inflated(tolerance).contains({x, y})) close.push_back(id);
    }
  }
  if (!parts) return std::nullopt;
  std::sort(close.begin(), close.end());
  std::optional<SheetHit> best;
  for (doc::EntityId id : close) {
    const auto view = state_->doc->get(id);
    const auto part = parts->views.find(id);
    if (!view || view->type != "view" || part == parts->views.end()) continue;
    if (auto hit = sheet::shapeAt(*view, *part->second, {x, y}, tolerance); hit && (!best || hit->distance < best->distance)) {
      best = SheetHit{id, std::move(hit->ref), hit->distance, hit->target};
    }
  }
  return best;
}

std::vector<geom2d::Vec2> DocumentView::drawnPoints(doc::EntityId id) const {
  std::lock_guard lock(state_->mutex);
  const auto it = state_->drawn.find(id);
  return it != state_->drawn.end() && it->second.onSheet ? it->second.onSheet->points : std::vector<geom2d::Vec2>();
}

size_t DocumentView::drawnCount() const {
  std::lock_guard lock(state_->mutex);
  return state_->drawn.size();
}

std::vector<DocumentView::Hit> DocumentView::pick3d(double x, double y, double tolerance) const {
  if (!std::isfinite(x) || !std::isfinite(y) || !(tolerance >= 0) || !std::isfinite(tolerance)) {
    throw Error(ErrorKind::InvalidArgument, "bad pick point or tolerance");
  }
  std::map<doc::EntityId, part::BodyMeshPtr> meshes;
  part::Camera camera;
  {
    std::lock_guard lock(state_->mutex);
    if (!state_->viewport) return {};
    camera = state_->viewport->camera();
    for (const auto& [id, sh] : state_->shown) {
      if (sh.style.visible) meshes[id] = sh.mesh;
    }
  }
  std::vector<Hit> out;
  for (const part::Pick& p : part::pick(meshes, camera, x, y, tolerance)) {
    const part::BodyMesh& m = *meshes.at(p.body);
    Hit h{p.edge ? m.edges[p.index] : m.faces[p.index], p.body, {p.point[0], p.point[1], p.point[2]}, p.pixels};
    out.push_back(std::move(h));
  }
  return out;
}

void DocumentView::setShapes(doc::Shapes selected, doc::Shapes hovered) {
  std::lock_guard lock(state_->mutex);
  if (state_->selectedShapes == selected && state_->hoveredShapes == hovered) return;
  state_->selectedShapes = std::move(selected);
  state_->hoveredShapes = std::move(hovered);
  if (state_->viewport) State::highlightShapes(*state_);
}

}  // namespace aiocad::render
