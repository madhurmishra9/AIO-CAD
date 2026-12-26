// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/edit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

#include "document/anchors.h"
#include "document/attachments.h"
#include "document/hatching.h"
#include "document/sheets.h"
#include "document/geometry.h"
#include "error.h"
#include "geom2d/edit.h"
#include "geom2d/region.h"

namespace aiocad::doc::edit {

namespace {

using geom2d::Affine;
using geom2d::Vec2;

constexpr double kRadToDeg = 180.0 / geom2d::kPi;

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

template <class F>
auto inTransaction(Document& d, const std::string& label, F&& f) {
  if (d.inTransaction()) return f();
  d.begin(label);
  try {
    auto r = f();
    d.commit();
    return r;
  } catch (...) {
    d.abort();
    throw;
  }
}

Entity current(const Document& d, EntityId id) {
  auto e = d.getPending(id);
  if (!e) throw Error(ErrorKind::NotFound, "no entity #" + std::to_string(id));
  return *e;
}

// Sets a property only if it changes, so unchanged properties keep their expression bindings.
void put(Document& d, EntityId id, const Entity& e, const std::string& prop, Value v) {
  auto it = e.props.find(prop);
  if (it != e.props.end() && it->second == v) return;
  d.set(id, prop, std::move(v));
}

void putAll(Document& d, EntityId id, const GeometryProps& props) {
  const Entity e = current(d, id);
  for (const auto& [k, v] : props) put(d, id, e, k, v);
}

// A new entity of `type` with the common drawing properties of `like` and the geometry `props`.
EntityId createLike(Document& d, const Entity& like, const std::string& type, const GeometryProps& props) {
  const EntityId id = d.create(type);
  for (const auto& k : commonDrawingProps()) {
    auto it = like.props.find(k);
    if (it != like.props.end()) d.set(id, k, it->second);
  }
  for (const auto& [k, v] : props) d.set(id, k, v);
  return id;
}

// Writes a curve into `e` if the types match, else replaces `e` by a new entity. Returns the id.
EntityId writeCurve(Document& d, const Entity& e, const geom2d::Curve& c) {
  const std::string type = curveTypeOf(c);
  if (type == e.type) {
    putAll(d, e.id, propsOf(c));
    return e.id;
  }
  const EntityId id = createLike(d, e, type, propsOf(c));
  d.remove(e.id);
  return id;
}

bool isDrawing(const Entity& e) {
  const TypeSpec* t = findType(e.type);
  return t && t->drawable2d;
}

bool isPlanObject(const Entity& e) {
  const TypeSpec* t = findType(e.type);
  return t && t->plan;
}

// The openings in these walls, in id order.
std::vector<EntityId> openingsIn(const Document& d, const std::set<EntityId>& walls) {
  std::vector<EntityId> out;
  for (EntityId id : d.list("opening")) {
    auto e = d.getPending(id);
    if (e && e->type == "opening" && walls.count(std::get<Ref>(e->props.at("wall")).id)) out.push_back(id);
  }
  return out;
}

double rotationOf(const Affine& m) { return std::atan2(m.c, m.a); }  // the image of +X

Point apply(const Affine& m, const Point& p) { return pointOf(m.apply(vec(p))); }

// Transforms one entity's geometry in place.
void transformEntity(Document& d, const Entity& e, const Affine& m) {
  const double s = m.scaleFactor();
  const bool mirrored = m.det() < 0;
  const double rot = rotationOf(m);  // radians
  auto num = [&](const char* k) { return std::get<double>(e.props.at(k)); };
  auto pt = [&](const char* k) { return std::get<Point>(e.props.at(k)); };
  if (e.type == "polyline") {
    geom2d::Polyline pl = geom2d::transform(toPolyline(e), m);
    putAll(d, e.id, propsOf(pl));
    put(d, e.id, e, "width", num("width") * s);
    return;
  }
  if (e.type == "hatch") {
    // Each loop transforms like a closed polyline (a mirror flips its bulges). A direction at angle
    // a goes to rot + a, or rot - a through a mirror.
    auto direction = [&](double deg) { return (mirrored ? -deg : deg) + rot / kDegToRad; };
    const Points& v = std::get<Points>(e.props.at("vertices"));
    Points out;
    size_t at = 0;
    for (double n : std::get<Numbers>(e.props.at("loops"))) {
      geom2d::Polyline pl;
      for (size_t i = at; i < at + size_t(n); ++i) pl.vertices.push_back({{v[i].x, v[i].y}, v[i].w});
      pl.closed = true;
      for (const auto& q : geom2d::transform(pl, m).vertices) out.push_back({q.p.x, q.p.y, q.bulge});
      at += size_t(n);
    }
    Numbers lines = std::get<Numbers>(e.props.at("pattern_lines"));
    for (size_t i = 0; i + 6 <= lines.size(); i += 6 + size_t(lines[i + 5])) {
      lines[i] = direction(lines[i]);
      const Vec2 base = m.apply({lines[i + 1], lines[i + 2]});
      const Vec2 o = m.applyVector({lines[i + 3], lines[i + 4]});
      lines[i + 1] = base.x;
      lines[i + 2] = base.y;
      lines[i + 3] = o.x;
      lines[i + 4] = o.y;
      for (size_t k = 0; k < size_t(lines[i + 5]); ++k) lines[i + 6 + k] *= s;
    }
    putAll(d, e.id, {{"vertices", out}, {"pattern_lines", lines}});
    put(d, e.id, e, "scale", num("scale") * s);
    put(d, e.id, e, "angle", direction(num("angle")));
    return;
  }
  if (e.type == "spline") {
    putAll(d, e.id, {{"poles", [&] {
                        Points p = std::get<Points>(e.props.at("poles"));
                        for (auto& q : p) {
                          const Vec2 v = m.apply({q.x, q.y});
                          q.x = v.x;
                          q.y = v.y;
                        }
                        return p;
                      }()},
                     {"fit", [&] {
                        Points p = std::get<Points>(e.props.at("fit"));
                        for (auto& q : p) {
                          const Vec2 v = m.apply({q.x, q.y});
                          q.x = v.x;
                          q.y = v.y;
                        }
                        return p;
                      }()}});
    return;
  }
  if (isCurveType(e.type)) {
    putAll(d, e.id, propsOf(geom2d::transform(toCurve(e), m)));
    return;
  }
  if (e.type == "point") {
    put(d, e.id, e, "position", apply(m, pt("position")));
    return;
  }
  if (e.type == "view") {
    put(d, e.id, e, "position", apply(m, pt("position")));  // its scale is its own
    return;
  }
  if (e.type == "leader" || e.type == "centre_mark") {
    // An attached one stays where it is attached: only the rest of it moves.
    Points p = std::get<Points>(e.props.at("points"));
    const bool attached = !std::get<Shapes>(e.props.at("shapes")).empty();
    for (size_t i = attached ? 1 : 0; i < p.size(); ++i) {
      if (attached && e.type == "centre_mark") break;
      const Vec2 v = m.apply({p[i].x, p[i].y});
      p[i].x = v.x, p[i].y = v.y;
    }
    put(d, e.id, e, "points", p);
    if (e.type == "leader") put(d, e.id, e, "height", num("height") * s);
    return;
  }
  if (e.type == "table") {
    // It stays upright and readable.
    Numbers columns = std::get<Numbers>(e.props.at("columns")), rows = std::get<Numbers>(e.props.at("rows"));
    for (double& x : columns) x *= s;
    for (double& x : rows) x *= s;
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "columns", columns);
    put(d, e.id, e, "rows", rows);
    put(d, e.id, e, "height", num("height") * s);
    return;
  }
  if (e.type == "text" || e.type == "field") {
    // Mirrored text stays readable (AutoCAD's MIRRTEXT = 0): only its position and direction move.
    const double th = num("rotation") * kDegToRad;
    double r = geom2d::angleOf(m.applyVector({std::cos(th), std::sin(th)}));
    if (mirrored && std::cos(r) < -1e-9) r += geom2d::kPi;
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "rotation", geom2d::normAngle(r) * kRadToDeg);
    put(d, e.id, e, "height", num("height") * s);
    put(d, e.id, e, "width", num("width") * s);
    return;
  }
  if (e.type == "dimension") {
    Points p = std::get<Points>(e.props.at("points"));
    // What an attached one on a view of a part measures stays: its dimension line and text move.
    const size_t fixed = std::get<Shapes>(e.props.at("shapes")).empty() ? 0 : p.size() - 1;
    for (size_t i = fixed; i < p.size(); ++i) {
      const Vec2 v = m.apply({p[i].x, p[i].y});
      p[i].x = v.x;
      p[i].y = v.y;
    }
    put(d, e.id, e, "points", p);
    if (fixed) return;
    const double th = num("rotation") * kDegToRad;
    const double r = geom2d::angleOf(m.applyVector({std::cos(th), std::sin(th)}));
    double deg = std::fmod(geom2d::normAngle(r) * kRadToDeg, 180.0);  // a direction
    // Exactly horizontal or vertical where rounding alone is in the way: only those can drive.
    if (const double right = 90 * std::round(deg / 90); std::fabs(deg - right) < 1e-9) deg = std::fmod(right, 180.0);
    put(d, e.id, e, "rotation", deg);
    return;
  }
  if (e.type == "insert") {
    // M·R(θ)·S = s·R(β ± θ)·diag(sx, ±sy) (see the ADR-017 notes on mirrored blocks).
    const double th = num("rotation") * kDegToRad;
    const double r = mirrored ? rot - th : rot + th;
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "rotation", geom2d::normAngle(r) * kRadToDeg);
    put(d, e.id, e, "scale_x", num("scale_x") * s);
    put(d, e.id, e, "scale_y", num("scale_y") * s * (mirrored ? -1 : 1));
    return;
  }
  // Plan objects (ADR-019). Heights are vertical: a plan scale leaves them.
  if (e.type == "wall") {
    put(d, e.id, e, "start", apply(m, pt("start")));
    put(d, e.id, e, "end", apply(m, pt("end")));
    put(d, e.id, e, "thickness", num("thickness") * s);
    put(d, e.id, e, "fill_scale", num("fill_scale") * s);
    // A mirror swaps the sides of the drawn line.
    const std::string j = std::get<std::string>(e.props.at("justification"));
    if (mirrored && j != "centre") put(d, e.id, e, "justification", std::string(j == "left" ? "right" : "left"));
    return;
  }
  if (e.type == "opening") {
    // It sits along its wall, which moves with it: the offset and sizes scale, a mirror swaps
    // the side it opens to.
    put(d, e.id, e, "offset", num("offset") * s);
    put(d, e.id, e, "width", num("width") * s);
    put(d, e.id, e, "frame", num("frame") * s);
    if (mirrored) {
      const std::string side = std::get<std::string>(e.props.at("side"));
      put(d, e.id, e, "side", std::string(side == "left" ? "right" : "left"));
    }
    return;
  }
  if (e.type == "column") {
    const double th = num("rotation") * kDegToRad;
    const double r = mirrored ? rot - th : rot + th;
    put(d, e.id, e, "centre", apply(m, pt("centre")));
    put(d, e.id, e, "rotation", geom2d::normAngle(r) * kRadToDeg);
    put(d, e.id, e, "width", num("width") * s);
    put(d, e.id, e, "depth", num("depth") * s);
    return;
  }
  if (e.type == "room") {
    put(d, e.id, e, "label", apply(m, pt("label")));
    return;
  }
  if (e.type == "plot") {
    Points p = std::get<Points>(e.props.at("vertices"));
    for (auto& q : p) {
      const Vec2 v = m.apply({q.x, q.y});
      q.x = v.x;
      q.y = v.y;
    }
    Numbers setbacks = std::get<Numbers>(e.props.at("setbacks"));
    for (double& x : setbacks) x *= s;
    put(d, e.id, e, "vertices", p);
    put(d, e.id, e, "setbacks", setbacks);
    return;
  }
  const auto turned = [&](const char* k) {
    const double th = num(k) * kDegToRad;
    return geom2d::normAngle(mirrored ? rot - th : rot + th) * kRadToDeg;
  };
  if (e.type == "stair") {
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "rotation", turned("rotation"));
    put(d, e.id, e, "width", num("width") * s);
    put(d, e.id, e, "going", num("going") * s);
    put(d, e.id, e, "gap", num("gap") * s);
    const std::string turn = std::get<std::string>(e.props.at("turn"));
    if (mirrored) put(d, e.id, e, "turn", std::string(turn == "left" ? "right" : "left"));
    return;
  }
  if (e.type == "beam") {
    put(d, e.id, e, "start", apply(m, pt("start")));
    put(d, e.id, e, "end", apply(m, pt("end")));
    put(d, e.id, e, "width", num("width") * s);
    return;
  }
  if (e.type == "slab" || e.type == "roof") {
    Points p = std::get<Points>(e.props.at("vertices"));
    for (auto& q : p) {
      const Vec2 v = m.apply({q.x, q.y});
      q.x = v.x, q.y = v.y;
    }
    put(d, e.id, e, "vertices", p);
    if (e.type == "slab") return;
    put(d, e.id, e, "fall", turned("fall"));
    put(d, e.id, e, "overhang", num("overhang") * s);
    return;
  }
  if (e.type == "image") {
    // A mirrored picture stays readable, as text does: what it covers is mirrored.
    const double w = num("width"), h = num("height"), th = num("rotation") * kDegToRad;
    const Vec2 u{std::cos(th), std::sin(th)};
    const Point at = pt("position");
    const Vec2 middle = m.apply({at.x + u.x * w / 2 - u.y * h / 2, at.y + u.y * w / 2 + u.x * h / 2});
    double to = geom2d::angleOf(m.applyVector(u));
    if (mirrored && std::cos(to) < -1e-9) to += geom2d::kPi;
    const Vec2 t{std::cos(to), std::sin(to)};
    put(d, e.id, e, "position", Point{middle.x - (t.x * w - t.y * h) * s / 2, middle.y - (t.y * w + t.x * h) * s / 2});
    put(d, e.id, e, "rotation", geom2d::normAngle(to) * kRadToDeg);
    put(d, e.id, e, "width", w * s);
    put(d, e.id, e, "height", h * s);
    return;
  }
  if (e.type == "north_arrow") {
    // It points to the document's north, which doesn't turn with it.
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "size", num("size") * s);
    return;
  }
  bad(e.type + " can't be transformed");
}

EntityId copyEntity(Document& d, const Entity& e) {
  const EntityId id = d.create(e.type, isPlanObject(e) ? e.name : std::string());  // a room's
  for (const auto& [k, v] : e.props) {
    // A copy isn't attached to what the original is (copyAttachments attaches it to copies).
    if (k != "anchors" && k != "driving") d.set(id, k, v);
  }
  for (const auto& [k, x] : e.exprs) {
    if (e.type != "dimension" || (k != "length" && k != "angle")) d.setExpression(id, k, x);
  }
  return id;
}

bool layerVisible(const Document& d, const Entity& e) {
  auto it = e.props.find("layer");
  if (it == e.props.end()) return true;
  auto l = d.getPending(std::get<Ref>(it->second).id);
  return !l || std::get<bool>(l->props.at("visible"));
}

// Constraints and dimensions on `old` move to what an edit left of it, which stays as it is.
void settle(Document& d, const Entity& old, const std::vector<EntityId>& pieces) {
  for (EntityId id : pieces) d.keepExact(id);
  reattach(d, old, pieces);
  // They stay in its group.
  if (std::all_of(pieces.begin(), pieces.end(), [&](EntityId id) { return id == old.id; })) return;
  for (EntityId g : d.list("group")) {
    const auto e = d.getPending(g);
    if (!e || e->type != "group") continue;
    Refs m = std::get<Refs>(e->props.at("members"));
    if (std::find(m.begin(), m.end(), old.id) == m.end()) continue;
    for (EntityId id : pieces) {
      if (id != old.id) m.push_back(id);
    }
    d.set(g, "members", std::move(m));
  }
}

// The groups that are wholly among `ids`.
std::vector<Entity> groupsIn(const Document& d, const std::set<EntityId>& ids) {
  std::vector<Entity> out;
  if (ids.size() < 2) return out;
  for (EntityId g : d.list("group")) {
    auto e = d.getPending(g);
    if (!e || e->type != "group") continue;
    const Refs& m = std::get<Refs>(e->props.at("members"));
    if (std::all_of(m.begin(), m.end(), [&](EntityId id) { return ids.count(id) > 0; })) out.push_back(std::move(*e));
  }
  return out;
}

// The ends of a and b that are in the same place.
std::optional<std::pair<Anchor, Anchor>> touchingEnds(const Entity& a, const Entity& b) {
  for (const char* i : {"start", "end"}) {
    for (const char* j : {"start", "end"}) {
      const auto p = anchorPoint(a, *parsePart(i)), q = anchorPoint(b, *parsePart(j));
      if (p && q && geom2d::norm(*p - *q) < 1e-7) return std::pair{Anchor{a.id, i}, Anchor{b.id, j}};
    }
  }
  return std::nullopt;
}

const Entity requireCurve(const Document& d, EntityId id) {
  Entity e = current(d, id);
  if (!isCurveType(e.type)) bad(e.type + " has no curve to edit");
  return e;
}

}  // namespace

namespace {

// The entities behind edges(). Without ids: every visible curve of the sketch that `exclude` is in.
std::vector<Entity> edgeObjects(const Document& d, const std::vector<EntityId>& ids, EntityId exclude) {
  std::vector<Entity> out;
  if (!ids.empty()) {
    for (EntityId id : ids) {
      if (id != exclude) out.push_back(current(d, id));
    }
    return out;
  }
  const EntityId space = exclude == kNoEntity ? kNoEntity : spaceOf(current(d, exclude));
  for (EntityId id : d.list()) {
    if (id == exclude) continue;
    auto e = d.getPending(id);
    if (!e || !isCurveType(e->type)) continue;
    if (spaceOf(*e) != space || !layerVisible(d, *e)) continue;
    out.push_back(std::move(*e));
  }
  return out;
}

}  // namespace

std::vector<geom2d::Curve> edges(const Document& d, const std::vector<EntityId>& ids, EntityId exclude) {
  std::vector<geom2d::Curve> out;
  for (const Entity& e : edgeObjects(d, ids, exclude)) {
    for (auto& c : curvesOf(e)) out.push_back(std::move(c));
  }
  return out;
}

namespace {

// Transforms the entities, or makes copies of them by each map. In the open transaction.
std::vector<EntityId> transformAll(Document& d, const std::vector<EntityId>& ids, const std::vector<Affine>& maps, bool copy) {
  for (const Affine& m : maps) {
    if (!m.similarity(1e-9)) bad("only moves, rotations, uniform scales and mirrors are supported");
    if (!(m.scaleFactor() > 0) || !std::isfinite(m.scaleFactor())) bad("the scale must be > 0");
  }
  // A wall takes its openings with it. An opening without its wall stays on its wall: it is
  // moved along it by its offset.
  std::vector<EntityId> order;
  size_t views = 0;
  std::vector<EntityId> hosted;
  const std::set<EntityId> chosen(ids.begin(), ids.end());
  std::set<EntityId> walls;
  for (EntityId id : ids) {
    const Entity e = current(d, id);
    if (!isDrawing(e) && !isPlanObject(e) && e.type != "view") bad(e.type + " can't be transformed");
    if (e.type == "opening") {
      if (!chosen.count(std::get<Ref>(e.props.at("wall")).id)) {
        bad("an opening moves with its wall: select the wall too, or change the opening's offset");
      }
      continue;  // with its wall, below
    }
    // Views first: what is on them is copied to the copies.
    e.type == "view" ? void(order.insert(order.begin() + ptrdiff_t(views++), id)) : order.push_back(id);
    if (e.type == "wall") walls.insert(id);
  }
  if (!walls.empty()) hosted = openingsIn(d, walls);
  // What the copies are to have too, looked up once.
  Attached attached;
  std::vector<Entity> groups;
  if (copy) {
    std::set<EntityId> all = chosen;
    all.insert(hosted.begin(), hosted.end());
    attached = attachmentsOf(d, all);
    groups = groupsIn(d, all);
  }
  std::vector<EntityId> out;
  for (const Affine& m : maps) {
    std::map<EntityId, EntityId> copies;  // what was transformed -> itself, or its copy
    if (!copy && m.scaleFactor() != 1) scaleDrivers(d, chosen, m.scaleFactor());
    for (EntityId id : order) {
      const Entity e = current(d, id);
      const EntityId target = copy ? copyEntity(d, e) : id;
      const auto view = e.type == "view" ? e.props.end() : e.props.find("view");
      const EntityId on = view == e.props.end() ? kNoEntity : std::get<Ref>(view->second).id;
      if (on != kNoEntity && chosen.count(on)) {  // it goes with its view
        if (copy) d.set(target, "view", Ref{copies.at(on)});
      } else if (on != kNoEntity) {
        const ViewMap map = mapOf(current(d, on));
        const Affine there = Affine::translate(-map.target).then(Affine::scale(1 / map.scale, 1 / map.scale)).then(Affine::translate(map.position));
        const Affine back = Affine::translate(-map.position).then(Affine::scale(map.scale, map.scale)).then(Affine::translate(map.target));
        transformEntity(d, current(d, target), there.then(m).then(back));
        const auto shapes = e.props.find("shapes");
        if (shapes != e.props.end() && !std::get<Shapes>(shapes->second).empty()) {
          // What it is on stays: only the text and its line move.
          Points p = std::get<Points>(current(d, target).props.at("points"));
          const Points& old = std::get<Points>(e.props.at("points"));
          const size_t keep = e.type == "leader" ? 1 : e.type == "dimension" ? old.size() - 1 : old.size();
          if (p.size() == old.size()) std::copy_n(old.begin(), std::min(keep, old.size()), p.begin());
          d.set(target, "points", std::move(p));
        }
      } else {
        transformEntity(d, current(d, target), m);
      }
      d.keepExact(target);
      copies[id] = target;
      out.push_back(target);
    }
    for (EntityId id : hosted) {
      const Entity e = current(d, id);
      EntityId target = id;
      if (copy) {
        target = copyEntity(d, e);
        d.set(target, "wall", Ref{copies.at(std::get<Ref>(e.props.at("wall")).id)});
        copies[id] = target;
      }
      transformEntity(d, current(d, target), m);
      if (chosen.count(id) || copy) out.push_back(target);
    }
    if (copy) {
      copyAttachments(d, attached, copies, m);
      for (const Entity& g : groups) {  // a copy of a whole group is a group too
        Refs members = std::get<Refs>(g.props.at("members"));
        for (EntityId& id : members) id = copies.at(id);
        d.set(d.create("group", g.name), "members", std::move(members));
      }
    }
  }
  return out;
}

}  // namespace

std::vector<EntityId> transform(Document& d, const std::vector<EntityId>& ids, const Affine& m, bool copy,
                                const std::string& label) {
  return inTransaction(d, label, [&] { return transformAll(d, ids, {m}, copy); });
}

std::vector<EntityId> array(Document& d, const std::vector<EntityId>& ids, const std::vector<Affine>& maps,
                            const std::string& label) {
  if (ids.empty()) bad("select what to copy");
  if (maps.empty()) bad("an array needs at least two places");
  if (maps.size() > kMaxCopies / ids.size()) {
    bad("this would make " + std::to_string(maps.size() * ids.size()) + " objects at once; " +
        std::to_string(kMaxCopies) + " is the most");
  }
  return inTransaction(d, label, [&] { return transformAll(d, ids, maps, true); });
}

namespace {

// What an edit left of `e`: the first piece in its place, the others beside it.
std::vector<EntityId> keepPieces(Document& d, const Entity& e, const std::vector<geom2d::Polyline>& pieces) {
  putAll(d, e.id, propsOf(pieces[0]));
  std::vector<EntityId> out{e.id};
  for (size_t i = 1; i < pieces.size(); ++i) {
    out.push_back(createLike(d, e, "polyline", propsOf(pieces[i])));
    d.set(out.back(), "width", e.props.at("width"));
  }
  settle(d, e, out);
  return out;
}
std::vector<EntityId> keepPieces(Document& d, const Entity& e, const std::vector<geom2d::Curve>& pieces) {
  std::vector<EntityId> out{writeCurve(d, e, pieces[0])};
  for (size_t i = 1; i < pieces.size(); ++i) out.push_back(createLike(d, e, curveTypeOf(pieces[i]), propsOf(pieces[i])));
  settle(d, e, out);
  return out;
}

}  // namespace

std::vector<EntityId> trim(Document& d, EntityId target, const std::vector<EntityId>& cutters, Point pick,
                           const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = requireCurve(d, target);
    auto cuts = edges(d, cutters, target);
    // Only cutting edges near the target matter.
    geom2d::Box2 box;
    for (const auto& c : curvesOf(e)) box.add(geom2d::bounds(c));
    box = box.inflated(box.diagonal() * 1e-9 + 1e-9);
    cuts.erase(std::remove_if(cuts.begin(), cuts.end(),
                              [&](const geom2d::Curve& c) { return !geom2d::bounds(c).overlaps(box); }),
               cuts.end());
    std::vector<EntityId> out;
    if (e.type == "polyline") {
      const auto pieces = geom2d::trim(toPolyline(e), cuts, vec(pick));
      if (pieces.empty()) {
        d.remove(target);
        return out;
      }
      return keepPieces(d, e, pieces);
    }
    const auto pieces = geom2d::trim(toCurve(e), cuts, vec(pick));
    if (pieces.empty()) {
      d.remove(target);
      return out;
    }
    return keepPieces(d, e, pieces);
  });
}

std::vector<EntityId> breakAt(Document& d, EntityId target, Point first, Point second, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = requireCurve(d, target);
    if (e.type == "polyline") return keepPieces(d, e, geom2d::breakAt(toPolyline(e), vec(first), vec(second)));
    return keepPieces(d, e, geom2d::breakAt(toCurve(e), vec(first), vec(second)));
  });
}

bool extend(Document& d, EntityId target, const std::vector<EntityId>& boundaries, Point pick,
            const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = requireCurve(d, target);
    const auto bounds = edges(d, boundaries, target);
    if (e.type == "polyline") {
      auto pl = geom2d::extend(toPolyline(e), bounds, vec(pick));
      if (!pl) return false;
      putAll(d, target, propsOf(*pl));
      settle(d, e, {target});
      return true;
    }
    auto c = geom2d::extend(toCurve(e), bounds, vec(pick));
    if (!c) return false;
    settle(d, e, {writeCurve(d, e, *c)});
    return true;
  });
}

EntityId offset(Document& d, EntityId source, double distance, Point side, const std::string& label) {
  if (!std::isfinite(distance) || !(distance > 0)) bad("the offset distance must be > 0");
  return inTransaction(d, label, [&] {
    const Entity e = requireCurve(d, source);
    if (e.type == "polyline") {
      const auto pl = toPolyline(e);
      EntityId first = kNoEntity;
      for (const auto& o : geom2d::offset(pl, distance * geom2d::offsetSide(pl, vec(side)))) {
        const EntityId id = createLike(d, e, "polyline", propsOf(o));
        d.set(id, "width", e.props.at("width"));
        if (first == kNoEntity) first = id;
      }
      return first;
    }
    const auto c = toCurve(e);
    const auto o = geom2d::offset(c, distance * geom2d::offsetSide(c, vec(side)));
    return createLike(d, e, curveTypeOf(o), propsOf(o));
  });
}

namespace {

using Now = std::vector<std::optional<size_t>>;
void putFilleted(Document& d, const Entity& e, const geom2d::Polyline& pl, const Now& vertexNow, const Now& sideNow) {
  putAll(d, e.id, propsOf(pl));
  d.keepExact(e.id);
  reattach(d, e, [&](const Part& p) -> std::optional<Anchor> {
    Part now = p;
    if (p.kind == PartKind::Vertex || p.kind == PartKind::Segment) {
      const auto to = (p.kind == PartKind::Segment ? sideNow : vertexNow).at(p.index);
      if (!to) return std::nullopt;
      now.index = *to;
    }
    return Anchor{e.id, partName(now)};
  }, {e.id});
}

// The corner between the two sides of a polyline that were picked: `corner(polyline, side, side)`.
template <class F>
void changeCorner(Document& d, const Entity& e, Point pickA, Point pickB, F&& corner) {
  if (e.type != "polyline") bad("pick two different curves");
  const auto pl = toPolyline(e);
  const size_t sides = pl.closed ? pl.vertices.size() : pl.vertices.size() - 1;
  auto sideAt = [&](Point p) { return std::min(size_t(geom2d::closestParam(pl, vec(p))), sides - 1); };
  const geom2d::CornerFillet f = corner(pl, sideAt(pickA), sideAt(pickB));
  auto sideNow = f.vertexNow;
  sideNow.at(f.b) = f.bNow;
  putFilleted(d, e, f.polyline, f.vertexNow, sideNow);
}

// Two curves without a joint now meet: if they are constrained, they stay joined.
void joinEnds(Document& d, EntityId a, EntityId b, bool ruled) {
  const auto ends = touchingEnds(current(d, a), current(d, b));
  if (ruled && ends) addRule(d, "coincident", {ends->first, ends->second});
}

// The new curve between two others: on their layer if they share one, else on the current layer.
EntityId newJoint(Document& d, const Entity& a, const Entity& b, const geom2d::Curve& c) {
  if (a.props.at("layer") == b.props.at("layer")) return createLike(d, a, curveTypeOf(c), propsOf(c));
  const EntityId id = d.create(curveTypeOf(c));
  for (const auto& [k, v] : propsOf(c)) d.set(id, k, v);
  d.set(id, "owner", a.props.at("owner"));
  return id;
}

std::pair<size_t, size_t> changeCorners(Document& d, const Entity& e, const geom2d::AllCorners& f, const char* tooLarge) {
  if (f.rounded == 0) bad(f.left ? tooLarge : "this polyline has no sharp corners");
  putFilleted(d, e, f.polyline, f.vertexNow, f.sideNow);
  return {f.rounded, f.left};
}

}  // namespace

std::pair<size_t, size_t> filletAll(Document& d, EntityId polyline, double r, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = current(d, polyline);
    if (e.type != "polyline") bad("pick a polyline to round all of its corners");
    return changeCorners(d, e, geom2d::filletCorners(toPolyline(e), r), "the radius is too large for these corners");
  });
}

std::pair<size_t, size_t> chamferAll(Document& d, EntityId polyline, double da, double db, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = current(d, polyline);
    if (e.type != "polyline") bad("pick a polyline to cut all of its corners");
    return changeCorners(d, e, geom2d::chamferCorners(toPolyline(e), da, db), "the distances are too large for these corners");
  });
}

EntityId chamfer(Document& d, EntityId a, Point pickA, EntityId b, Point pickB, double da, double db, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity ea = current(d, a), eb = current(d, b);
    if (a == b) {
      changeCorner(d, ea, pickA, pickB, [&](const geom2d::Polyline& pl, size_t i, size_t j) { return geom2d::chamferCorner(pl, i, j, da, db); });
      return kNoEntity;
    }
    if (ea.type != "line" || eb.type != "line") bad("chamfer works on two lines, or on two sides of one polyline");
    if (spaceOf(ea) != spaceOf(eb)) bad("these lines aren't in the same drawing");
    const auto c = geom2d::chamfer(std::get<geom2d::Line>(toCurve(ea)), vec(pickA), std::get<geom2d::Line>(toCurve(eb)), vec(pickB), da, db);
    const bool ruled = constrained(d, a) || constrained(d, b);
    putAll(d, a, propsOf(c.a));
    putAll(d, b, propsOf(c.b));
    settle(d, ea, {a});
    settle(d, eb, {b});
    if (!c.edge) {
      joinEnds(d, a, b, ruled);
      return kNoEntity;
    }
    const EntityId id = newJoint(d, ea, eb, *c.edge);
    extendBoundaries(d, a, b, id);
    if (!ruled) return id;
    d.keepExact(id);
    joinEnds(d, id, a, true);
    joinEnds(d, id, b, true);
    return id;
  });
}

EntityId fillet(Document& d, EntityId a, Point pickA, EntityId b, Point pickB, double r, const std::string& label) {
  if (a == b) {
    return inTransaction(d, label, [&] {
      const Entity e = current(d, a);
      changeCorner(d, e, pickA, pickB, [&](const geom2d::Polyline& pl, size_t i, size_t j) { return geom2d::filletCorner(pl, i, j, r); });
      return kNoEntity;
    });
  }
  return inTransaction(d, label, [&] {
    const Entity ea = current(d, a), eb = current(d, b);
    for (const Entity* e : {&ea, &eb}) {
      if (e->type != "line" && e->type != "arc" && e->type != "circle") bad("fillet works on lines, arcs and circles, or on two sides of one polyline");
    }
    const auto f = geom2d::fillet(toCurve(ea), vec(pickA), toCurve(eb), vec(pickB), r);
    const bool ruled = constrained(d, a) || constrained(d, b);
    const EntityId na = f.a ? writeCurve(d, ea, *f.a) : a, nb = f.b ? writeCurve(d, eb, *f.b) : b;
    if (f.a) settle(d, ea, {na});
    if (f.b) settle(d, eb, {nb});
    if (!f.arc) {
      joinEnds(d, na, nb, ruled);
      return kNoEntity;
    }
    const EntityId id = newJoint(d, ea, eb, *f.arc);
    extendBoundaries(d, na, nb, id);
    if (!ruled) return id;
    // Constrained curves stay joined and tangent.
    d.keepExact(id);
    for (EntityId side : {na, nb}) {
      const Entity arc = current(d, id), e = current(d, side);
      if (const auto ends = touchingEnds(arc, e)) {
        addRule(d, "coincident", {ends->first, ends->second});
      } else {  // a circle
        const auto c = toCurve(e);
        const auto off = [&](const char* part) {
          const Vec2 p = *anchorPoint(arc, *parsePart(part));
          return geom2d::norm(geom2d::closest(c, p).point - p);
        };
        addRule(d, "point_on_curve", {{id, off("start") < off("end") ? "start" : "end"}, {side, ""}});
      }
      addRule(d, "tangent", {{id, ""}, {side, ""}});
    }
    return id;
  });
}

namespace {

// An open line, arc or polyline as a polyline; nullopt: something else.
std::optional<geom2d::Polyline> asPiece(const Entity& e) {
  if (e.type == "line") {
    const auto l = std::get<geom2d::Line>(toCurve(e));
    return geom2d::Polyline{{{l.a}, {l.b}}, false};
  }
  if (e.type == "arc") {
    const geom2d::Curve c = toCurve(e);
    return geom2d::Polyline{{{geom2d::start(c), geom2d::bulgeOf(std::get<geom2d::Arc>(c), false)}, {geom2d::end(c)}}, false};
  }
  if (e.type != "polyline") return std::nullopt;
  auto pl = toPolyline(e);
  if (pl.closed) return std::nullopt;
  return pl;
}

// The parts of `olds`, which are parts of `main` now, stay what constraints and dimensions are on.
void becomeOne(Document& d, const std::vector<EntityId>& groups, const std::vector<Entity>& olds, EntityId main, const std::function<std::optional<Anchor>(size_t, const Part&)>& now) {
  std::map<EntityId, size_t> index;
  std::vector<EntityId> ids;
  for (size_t i = 0; i < olds.size(); ++i) index[olds[i].id] = i, ids.push_back(olds[i].id);
  d.keepExact(main);
  dropImplied(d, ids, [&](const Anchor& a) -> std::optional<Anchor> {
    const auto at = index.find(a.id);
    const auto part = parsePart(a.part);
    if (at == index.end() || !part) return a;
    return now(at->second, *part);
  });
  // The one that keeps its id first: its anchors get new names only once.
  for (size_t i = 0; i < olds.size(); ++i) reattach(d, olds[i], [&](const Part& p) { return now(i, p); }, {main});
  // It is in the group of the first.
  if (main != ids[0]) {
    for (EntityId g : groups) {
      const auto e = d.getPending(g);
      if (!e || e->type != "group") continue;
      Refs m = std::get<Refs>(e->props.at("members"));
      if (std::find(m.begin(), m.end(), ids[0]) == m.end()) continue;
      m.push_back(main);
      d.set(g, "members", std::move(m));
    }
  }
  for (EntityId id : ids) {
    if (id != main) d.remove(id);
  }
}

}  // namespace

Joined join(Document& d, const std::vector<EntityId>& given, const std::string& label) {
  std::vector<EntityId> ids;
  std::set<EntityId> seen;
  for (EntityId id : given) {
    if (seen.insert(id).second) ids.push_back(id);
  }
  if (ids.size() < 2) bad("select two or more objects to join");
  return inTransaction(d, label, [&] {
    std::vector<Entity> all;
    for (EntityId id : ids) all.push_back(current(d, id));
    for (const Entity& e : all) {
      if (isCurveType(e.type) && isCurveType(all[0].type) && spaceOf(e) != spaceOf(all[0])) bad("these objects aren't in the same drawing");
    }
    Joined out;
    const std::vector<EntityId> groups = d.list("group");
    const auto simple = [](const Entity& e) { return e.type == "line" || e.type == "arc" || e.type == "ellipse"; };
    if (std::all_of(all.begin(), all.end(), simple)) {
      std::vector<geom2d::Curve> curves;
      for (const Entity& e : all) curves.push_back(toCurve(e));
      if (const auto one = geom2d::joinInLine(curves)) {
        const Entity& first = all[0];
        const bool stays = curveTypeOf(*one) == first.type;
        const EntityId main = stays ? first.id : createLike(d, first, curveTypeOf(*one), propsOf(*one));
        if (stays) putAll(d, main, propsOf(*one));
        const Entity is = current(d, main);
        becomeOne(d, groups, all, main, [&](size_t i, const Part& p) -> std::optional<Anchor> {
          if (p.kind == PartKind::Whole) return Anchor{main, ""};
          const auto was = anchorPoint(all[i], p);
          if (!was) return std::nullopt;
          for (const PartKind k : {PartKind::Start, PartKind::End, PartKind::Centre, PartKind::Mid}) {
            const auto at = anchorPoint(is, {k});
            if (at && geom2d::norm(*at - *was) < 1e-6) return Anchor{main, partName({k})};
          }
          return std::nullopt;
        });
        out.objects.push_back(main);
        return out;
      }
    }
    std::vector<geom2d::Polyline> pieces;
    std::vector<size_t> of;  // which entity each is
    for (size_t i = 0; i < all.size(); ++i) {
      if (auto p = asPiece(all[i])) pieces.push_back(std::move(*p)), of.push_back(i);
    }
    size_t joined = 0;
    for (const geom2d::Chain& chain : geom2d::joinTouching(pieces)) {
      std::vector<geom2d::ChainLink> links = chain.links;
      std::sort(links.begin(), links.end(), [](const auto& a, const auto& b) { return a.piece < b.piece; });  // as they were given
      std::vector<Entity> olds;
      for (const auto& l : links) olds.push_back(all[of[l.piece]]);
      joined += olds.size();
      const Entity& first = olds[0];
      const bool stays = first.type == "polyline";
      const EntityId main = stays ? first.id : createLike(d, first, "polyline", propsOf(chain.polyline));
      if (stays) putAll(d, main, propsOf(chain.polyline));
      const size_t vertices = chain.polyline.vertices.size();
      becomeOne(d, groups, olds, main, [&](size_t i, const Part& p) -> std::optional<Anchor> {
        const geom2d::ChainLink& l = links[i];
        const size_t n = pieces[l.piece].vertices.size();
        const auto vertex = [&](size_t k) { return Anchor{main, partName({PartKind::Vertex, (l.at + (l.reversed ? n - 1 - k : k)) % vertices})}; };
        const auto side = [&](size_t k) { return Anchor{main, partName({PartKind::Segment, l.at + (l.reversed ? n - 2 - k : k)})}; };
        const bool pl = olds[i].type == "polyline";
        switch (p.kind) {
          case PartKind::Start: return vertex(0);
          case PartKind::End: return vertex(n - 1);
          case PartKind::Vertex: return vertex(p.index);
          case PartKind::Segment: return side(p.index);
          case PartKind::Whole: return pl ? Anchor{main, ""} : side(0);
          default: return std::nullopt;
        }
      });
      out.objects.push_back(main);
    }
    out.left = all.size() - joined;
    if (out.objects.empty()) bad("nothing here can be joined: lines in line, arcs of one circle, or lines, arcs and polylines whose ends touch");
    return out;
  });
}

size_t match(Document& d, EntityId source, const std::vector<EntityId>& targets, const std::string& label) {
  static const std::map<std::string, std::vector<std::string>> own{
      {"text", {"height", "font"}},
      {"field", {"height", "font"}},
      {"dimension", {"style"}},
      {"hatch", {"pattern", "scale", "angle", "pattern_lines"}},
      {"polyline", {"width"}},
      {"leader", {"height", "font", "tip"}},
      {"table", {"height", "font"}},
      {"wall", {"thickness", "height", "fill", "fill_scale"}},
      {"column", {"width", "depth", "height"}},
      {"beam", {"width", "depth", "drop"}},
      {"image", {"opacity"}},
  };
  return inTransaction(d, label, [&] {
    const Entity from = current(d, source);
    if (!isDrawing(from) && !isPlanObject(from)) bad(from.type + " has no look to give");
    size_t changed = 0;
    for (EntityId id : targets) {
      const Entity e = current(d, id);
      if (id == source || (!isDrawing(e) && !isPlanObject(e))) continue;
      std::vector<std::string> props{"layer", "colour", "linetype", "lineweight"};
      const auto mine = own.find(from.type);
      const auto written = [](const std::string& type) { return type == "text" || type == "field"; };
      if (mine != own.end() && (e.type == from.type || (written(e.type) && written(from.type)))) {
        props.insert(props.end(), mine->second.begin(), mine->second.end());
      }
      bool any = false;
      for (const auto& p : props) {
        const auto a = from.props.find(p), b = e.props.find(p);
        if (a == from.props.end() || b == e.props.end() || a->second == b->second || e.exprs.count(p)) continue;
        d.set(id, p, a->second);
        any = true;
      }
      changed += any ? 1 : 0;
    }
    return changed;
  });
}

namespace {

std::vector<EntityId> explodePolyline(Document& d, const Entity& e) {
  const Points& v = std::get<Points>(e.props.at("vertices"));
  const size_t n = v.size();
  struct Piece {
    EntityId id = kNoEntity;
    bool reversed = false;
    const char* from() const { return reversed ? "end" : "start"; }
    const char* to() const { return reversed ? "start" : "end"; }
  };
  std::vector<Piece> pieces(n);  // by segment; kNoEntity: no length
  std::vector<EntityId> out;
  for (size_t i = 0; i < n; ++i) {
    bool reversed = false;
    const auto c = anchorCurve(e, {PartKind::Segment, i}, &reversed);
    if (!c) continue;
    pieces[i] = {createLike(d, e, curveTypeOf(*c), propsOf(*c)), reversed};
    out.push_back(pieces[i].id);
    d.keepExact(pieces[i].id);
  }
  if (out.empty()) bad("the polyline has no length");
  const bool ruled = constrained(d, e.id);
  // The piece that starts at vertex i or, at the end of an open polyline, the one that ends there.
  const auto corner = [&](size_t i) -> std::optional<Anchor> {
    for (size_t k = 0; k < n; ++k) {  // past segments without length
      const Piece& p = pieces[(i + k) % n];
      if (p.id != kNoEntity) return Anchor{p.id, p.from()};
      if (i + k + 1 == n && !std::get<bool>(e.props.at("closed"))) break;
      if (!samePlace(v[(i + k) % n], v[(i + k + 1) % n])) break;
    }
    for (size_t k = 1; k <= n; ++k) {
      const Piece& p = pieces[(i + n - k) % n];
      if (p.id != kNoEntity) return Anchor{p.id, p.to()};
    }
    return std::nullopt;
  };
  reattach(d, e, [&](const Part& p) -> std::optional<Anchor> {
    if (p.kind == PartKind::Vertex) return corner(p.index);
    if (p.kind == PartKind::Segment && pieces[p.index].id != kNoEntity) return Anchor{pieces[p.index].id, ""};
    return std::nullopt;
  }, out);
  if (ruled) {
    std::vector<Piece> chain;
    for (const Piece& p : pieces) {
      if (p.id != kNoEntity) chain.push_back(p);
    }
    const bool closed = std::get<bool>(e.props.at("closed"));
    for (size_t i = 0; i + (closed ? 0 : 1) < chain.size() && chain.size() > 1; ++i) {
      const Piece &a = chain[i], &b = chain[(i + 1) % chain.size()];
      addRule(d, "coincident", {{a.id, a.to()}, {b.id, b.from()}});
    }
  }
  d.remove(e.id);
  return out;
}

std::vector<EntityId> explodeInsert(Document& d, const Entity& e) {
  const auto num = [&](const char* k) { return std::get<double>(e.props.at(k)); };
  const double sx = num("scale_x"), sy = num("scale_y");
  if (std::fabs(std::fabs(sx) - std::fabs(sy)) > 1e-9 * std::fabs(sx)) {
    bad("this block is stretched more one way than the other, so it can't be exploded");
  }
  const EntityId block = std::get<Ref>(e.props.at("block")).id;
  const Entity b = current(d, block);
  if (std::get<std::string>(b.props.at("source")).starts_with("link:")) {
    bad("this is another file's drawing: make it part of this one before exploding it");
  }
  const Affine m = Affine::translate(-vec(std::get<Point>(b.props.at("base"))))
                       .then(Affine::scale(sx, sy))
                       .then(Affine::rotate(num("rotation") * kDegToRad))
                       .then(Affine::translate(vec(std::get<Point>(e.props.at("position")))));
  std::vector<EntityId> out;
  for (EntityId id : d.list()) {
    const auto member = d.getPending(id);
    if (!member) continue;
    const auto owner = member->props.find("owner");
    if (owner == member->props.end() || std::get<Ref>(owner->second).id != block || !isDrawing(*member)) continue;
    const EntityId copy = copyEntity(d, *member);
    d.set(copy, "owner", e.props.at("owner"));
    transformEntity(d, current(d, copy), m);
    // On layer 0, "by layer" meant the insert's own settings (draw2d styleOf).
    const bool inherit = std::get<Ref>(member->props.at("layer")).id == kDefaultLayer;
    if (inherit) {
      d.set(copy, "layer", e.props.at("layer"));
      if (std::get<Colour>(member->props.at("colour")).rgba == 0) d.set(copy, "colour", e.props.at("colour"));
      if (std::get<std::string>(member->props.at("linetype")).empty()) d.set(copy, "linetype", e.props.at("linetype"));
    }
    const int64_t weight = std::get<int64_t>(member->props.at("lineweight"));
    if (weight == -2 || (inherit && weight == -1)) d.set(copy, "lineweight", e.props.at("lineweight"));
    out.push_back(copy);
  }
  if (out.empty()) bad("the block is empty");
  d.remove(e.id);
  return out;
}

Entity requirePolyline(const Document& d, EntityId id) {
  Entity e = current(d, id);
  if (e.type != "polyline") bad("only polylines have vertices to add or remove");
  return e;
}

}  // namespace

std::vector<EntityId> explode(Document& d, const std::vector<EntityId>& ids, const std::string& label) {
  return inTransaction(d, label, [&] {
    std::vector<EntityId> out;
    for (EntityId id : ids) {
      const Entity e = current(d, id);
      if (e.type != "polyline" && e.type != "insert") bad("only polylines and blocks can be exploded");
      const auto pieces = e.type == "polyline" ? explodePolyline(d, e) : explodeInsert(d, e);
      out.insert(out.end(), pieces.begin(), pieces.end());
    }
    return out;
  });
}

size_t insertVertex(Document& d, EntityId polyline, Point pick, const std::string& label) {
  return inTransaction(d, label, [&] {
    const Entity e = requirePolyline(d, polyline);
    Points v = std::get<Points>(e.props.at("vertices"));
    double best = 0;
    size_t segment = v.size();
    Vec2 at;
    for (size_t i = 0; i < v.size(); ++i) {
      const auto c = anchorCurve(e, {PartKind::Segment, i});
      if (!c) continue;
      const auto near = geom2d::closest(*c, vec(pick));
      if (segment == v.size() || near.distance < best) segment = i, best = near.distance, at = near.point;
    }
    if (segment == v.size()) bad("the polyline has no length");
    const PointW a = v[segment], b = v[(segment + 1) % v.size()];
    if (geom2d::norm(at - Vec2{a.x, a.y}) < 1e-6 || geom2d::norm(at - Vec2{b.x, b.y}) < 1e-6) {
      bad("there is a vertex there already");
    }
    PointW mid{at.x, at.y, 0};
    if (a.w != 0) {  // each part of an arc keeps its share of the angle: bulge = tan(angle / 4)
      const auto arc = std::get<geom2d::Arc>(*anchorCurve(e, {PartKind::Segment, segment}));
      const double angle = 4 * std::atan(a.w), whole = geom2d::sweep(arc.start, arc.end);
      const double part = geom2d::sweep(arc.start, geom2d::angleOf(at - arc.c)) / whole;
      const double first = angle * (a.w > 0 ? part : 1 - part);
      v[segment].w = std::tan(first / 4);
      mid.w = std::tan((angle - first) / 4);
    }
    v.insert(v.begin() + std::ptrdiff_t(segment) + 1, mid);
    d.set(polyline, "vertices", v);
    d.keepExact(polyline);
    reattach(d, e, [&](const Part& p) {
      Part now = p;
      if ((p.kind == PartKind::Vertex || p.kind == PartKind::Segment) && p.index > segment) ++now.index;
      return std::optional(Anchor{polyline, partName(now)});
    }, {polyline});
    return segment + 1;
  });
}

void removeVertex(Document& d, EntityId polyline, size_t index, const std::string& label) {
  inTransaction(d, label, [&] {
    const Entity e = requirePolyline(d, polyline);
    Points v = std::get<Points>(e.props.at("vertices"));
    const bool closed = std::get<bool>(e.props.at("closed"));
    const size_t n = v.size();
    if (index >= n) bad("the polyline has no vertex " + std::to_string(index));
    if (n <= (closed ? 3u : 2u)) bad("the polyline needs its last vertices: delete it instead");
    const bool open = !closed && (index == 0 || index + 1 == n);  // an end: nothing to join
    const size_t before = (index + n - 1) % n;
    if (!open) v[before].w = 0;
    v.erase(v.begin() + std::ptrdiff_t(index));
    if (!closed) v.back().w = 0;
    d.set(polyline, "vertices", v);
    d.keepExact(polyline);
    reattach(d, e, [&](const Part& p) -> std::optional<Anchor> {
      Part now = p;
      if (p.kind == PartKind::Vertex || p.kind == PartKind::Segment) {
        if (p.index == index) return std::nullopt;
        if (p.kind == PartKind::Segment && p.index == before && (closed || index > 0)) return std::nullopt;
        if (p.index > index) --now.index;
      }
      return Anchor{polyline, partName(now)};
    }, {polyline});
    return true;
  });
}

namespace {

EntityId newHatch(Document& d, Boundary b, const HatchFill& fill) {
  std::string pattern = fill.pattern.empty() ? std::string("SOLID") : fill.pattern;
  std::transform(pattern.begin(), pattern.end(), pattern.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  const EntityId id = d.create("hatch");
  d.set(id, "vertices", std::move(b.vertices));
  d.set(id, "loops", std::move(b.loops));
  d.set(id, "anchors", std::move(b.anchors));  // it follows these from now on
  d.set(id, "pattern", pattern);
  d.set(id, "scale", fill.scale);
  d.set(id, "angle", fill.angle);
  return id;
}

}  // namespace

EntityId hatchAt(Document& d, const std::vector<EntityId>& boundaries, Point pick, double tolerance,
                 const HatchFill& fill, const std::string& label) {
  if (!std::isfinite(tolerance) || !(tolerance > 0)) bad("the tolerance must be > 0");
  auto b = boundaryAt(edgeObjects(d, boundaries, kNoEntity), vec(pick), tolerance);
  if (!b) return kNoEntity;
  return inTransaction(d, label, [&] { return newHatch(d, std::move(*b), fill); });
}

EntityId hatchObjects(Document& d, const std::vector<EntityId>& ids, double tolerance, const HatchFill& fill,
                      const std::string& label) {
  if (ids.empty()) bad("select the closed shapes to hatch");
  std::vector<Entity> objects;
  for (EntityId id : ids) objects.push_back(current(d, id));
  Boundary b = boundaryOf(objects, tolerance);
  return inTransaction(d, label, [&] { return newHatch(d, std::move(b), fill); });
}

}  // namespace aiocad::doc::edit
