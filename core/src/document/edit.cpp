// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/edit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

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

// The openings in wall `wall`, in id order.
std::vector<EntityId> openingsOf(const Document& d, EntityId wall) {
  std::vector<EntityId> out;
  for (EntityId id : d.list()) {
    auto e = d.getPending(id);
    if (e && e->type == "opening" && std::get<Ref>(e->props.at("wall")).id == wall) out.push_back(id);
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
  if (e.type == "text") {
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
    for (auto& q : p) {
      const Vec2 v = m.apply({q.x, q.y});
      q.x = v.x;
      q.y = v.y;
    }
    put(d, e.id, e, "points", p);
    const double th = num("rotation") * kDegToRad;
    const double r = geom2d::angleOf(m.applyVector({std::cos(th), std::sin(th)}));
    put(d, e.id, e, "rotation", std::fmod(geom2d::normAngle(r) * kRadToDeg, 180.0));  // a direction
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
  if (e.type == "north_arrow") {
    // It points to the document's north, which doesn't turn with it.
    put(d, e.id, e, "position", apply(m, pt("position")));
    put(d, e.id, e, "size", num("size") * s);
    return;
  }
  bad(e.type + " can't be transformed");
}

EntityId copyEntity(Document& d, const Entity& e) {
  const EntityId id = d.create(e.type);
  for (const auto& [k, v] : e.props) {
    // A copy isn't attached to what the original is.
    if (k != "anchors" && k != "driving") d.set(id, k, v);
  }
  for (const auto& [k, x] : e.exprs) d.setExpression(id, k, x);
  return id;
}

bool layerVisible(const Document& d, const Entity& e) {
  auto it = e.props.find("layer");
  if (it == e.props.end()) return true;
  auto l = d.getPending(std::get<Ref>(it->second).id);
  return !l || std::get<bool>(l->props.at("visible"));
}

const Entity requireCurve(const Document& d, EntityId id) {
  Entity e = current(d, id);
  if (!isCurveType(e.type)) bad(e.type + " has no curve to edit");
  return e;
}

}  // namespace

std::vector<geom2d::Curve> edges(const Document& d, const std::vector<EntityId>& ids, EntityId exclude) {
  std::vector<geom2d::Curve> out;
  auto add = [&](const Entity& e) {
    for (auto& c : curvesOf(e)) out.push_back(std::move(c));
  };
  if (!ids.empty()) {
    for (EntityId id : ids) {
      if (id != exclude) add(current(d, id));
    }
    return out;
  }
  for (EntityId id : d.list()) {
    if (id == exclude) continue;
    auto e = d.getPending(id);
    if (!e || !isCurveType(e->type)) continue;
    if (std::get<Ref>(e->props.at("owner")).id != kNoEntity || !layerVisible(d, *e)) continue;
    add(*e);
  }
  return out;
}

std::vector<EntityId> transform(Document& d, const std::vector<EntityId>& ids, const Affine& m, bool copy,
                                const std::string& label) {
  if (!m.similarity(1e-9)) bad("only moves, rotations, uniform scales and mirrors are supported");
  if (!(m.scaleFactor() > 0) || !std::isfinite(m.scaleFactor())) bad("the scale must be > 0");
  return inTransaction(d, label, [&] {
    // A wall takes its openings with it. An opening without its wall stays on its wall: it is
    // moved along it by its offset.
    std::vector<EntityId> order;
    std::vector<EntityId> hosted;
    std::set<EntityId> chosen(ids.begin(), ids.end());
    for (EntityId id : ids) {
      const Entity e = current(d, id);
      if (!isDrawing(e) && !isPlanObject(e)) bad(e.type + " can't be transformed");
      if (e.type == "opening") {
        if (!chosen.count(std::get<Ref>(e.props.at("wall")).id)) {
          bad("an opening moves with its wall: select the wall too, or change the opening's offset");
        }
        continue;  // with its wall, below
      }
      order.push_back(id);
      if (e.type == "wall") {
        for (EntityId o : openingsOf(d, id)) hosted.push_back(o);
      }
    }
    std::vector<EntityId> out;
    std::map<EntityId, EntityId> copies;  // wall -> its copy
    for (EntityId id : order) {
      const Entity e = current(d, id);
      const EntityId target = copy ? copyEntity(d, e) : id;
      transformEntity(d, current(d, target), m);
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
      }
      transformEntity(d, current(d, target), m);
      if (chosen.count(id) || copy) out.push_back(target);
    }
    return out;
  });
}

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
      putAll(d, target, propsOf(pieces[0]));
      out.push_back(target);
      for (size_t i = 1; i < pieces.size(); ++i) out.push_back(createLike(d, e, "polyline", propsOf(pieces[i])));
      return out;
    }
    const auto pieces = geom2d::trim(toCurve(e), cuts, vec(pick));
    if (pieces.empty()) {
      d.remove(target);
      return out;
    }
    out.push_back(writeCurve(d, e, pieces[0]));
    for (size_t i = 1; i < pieces.size(); ++i) {
      out.push_back(createLike(d, e, curveTypeOf(pieces[i]), propsOf(pieces[i])));
    }
    return out;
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
      return true;
    }
    auto c = geom2d::extend(toCurve(e), bounds, vec(pick));
    if (!c) return false;
    writeCurve(d, e, *c);
    return true;
  });
}

EntityId offset(Document& d, EntityId source, double distance, Point side, const std::string& label) {
  if (!std::isfinite(distance) || !(distance > 0)) bad("the offset distance must be > 0");
  return inTransaction(d, label, [&] {
    const Entity e = requireCurve(d, source);
    if (e.type == "polyline") {
      const auto pl = toPolyline(e);
      const auto o = geom2d::offset(pl, distance * geom2d::offsetSide(pl, vec(side)));
      const EntityId id = createLike(d, e, "polyline", propsOf(o));
      d.set(id, "width", e.props.at("width"));
      return id;
    }
    const auto c = toCurve(e);
    const auto o = geom2d::offset(c, distance * geom2d::offsetSide(c, vec(side)));
    return createLike(d, e, curveTypeOf(o), propsOf(o));
  });
}

EntityId fillet(Document& d, EntityId a, Point pickA, EntityId b, Point pickB, double r, const std::string& label) {
  if (a == b) bad("pick two different curves");
  return inTransaction(d, label, [&] {
    const Entity ea = current(d, a), eb = current(d, b);
    for (const Entity* e : {&ea, &eb}) {
      if (e->type != "line" && e->type != "arc" && e->type != "circle") bad("fillet works on lines, arcs and circles");
    }
    const auto f = geom2d::fillet(toCurve(ea), vec(pickA), toCurve(eb), vec(pickB), r);
    if (f.a) writeCurve(d, ea, *f.a);
    if (f.b) writeCurve(d, eb, *f.b);
    if (!f.arc) return kNoEntity;
    // The arc goes on the curves' layer if they share one, else on the current layer.
    if (ea.props.at("layer") == eb.props.at("layer")) return createLike(d, ea, "arc", propsOf(*f.arc));
    const EntityId id = d.create("arc");
    for (const auto& [k, v] : propsOf(*f.arc)) d.set(id, k, v);
    return id;
  });
}

namespace {

EntityId newHatch(Document& d, Points v, Numbers loops, const HatchFill& fill) {
  std::string pattern = fill.pattern.empty() ? std::string("SOLID") : fill.pattern;
  std::transform(pattern.begin(), pattern.end(), pattern.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  const EntityId id = d.create("hatch");
  d.set(id, "vertices", std::move(v));
  d.set(id, "loops", std::move(loops));
  d.set(id, "pattern", pattern);
  d.set(id, "scale", fill.scale);
  d.set(id, "angle", fill.angle);
  return id;
}

// A closed object's outline, bulges kept where it has them.
Points closedLoop(const Entity& e, double tolerance) {
  if (e.type == "polyline") {
    if (!std::get<bool>(e.props.at("closed"))) bad("the polyline isn't closed");
    return std::get<Points>(e.props.at("vertices"));
  }
  if (e.type == "circle") {
    const Point c = std::get<Point>(e.props.at("centre"));
    const double r = std::get<double>(e.props.at("radius"));
    return {{c.x + r, c.y, 1}, {c.x - r, c.y, 1}};
  }
  const bool whole = (e.type == "ellipse" && std::fabs(std::get<double>(e.props.at("end_param")) -
                                                       std::get<double>(e.props.at("start_param"))) >= 360 - 1e-9) ||
                     (e.type == "spline" && std::get<bool>(e.props.at("closed")));
  if (!whole) bad("only closed shapes can be hatched: pick inside the area instead");
  Points out;
  for (const auto& p : geom2d::tessellate(toCurve(e), std::max(tolerance, 1e-6))) out.push_back({p.x, p.y, 0});
  if (out.size() > 1 && out.front().x == out.back().x && out.front().y == out.back().y) out.pop_back();
  return out;
}

}  // namespace

EntityId hatchAt(Document& d, const std::vector<EntityId>& boundaries, Point pick, double tolerance,
                 const HatchFill& fill, const std::string& label) {
  if (!std::isfinite(tolerance) || !(tolerance > 0)) bad("the tolerance must be > 0");
  const auto loops = geom2d::regionAt(edges(d, boundaries, kNoEntity), vec(pick), tolerance);
  if (!loops) return kNoEntity;
  Points v;
  Numbers counts;
  for (const auto& l : *loops) {
    for (const auto& p : l) v.push_back({p.x, p.y, 0});
    counts.push_back(double(l.size()));
  }
  return inTransaction(d, label, [&] { return newHatch(d, std::move(v), std::move(counts), fill); });
}

EntityId hatchObjects(Document& d, const std::vector<EntityId>& ids, double tolerance, const HatchFill& fill,
                      const std::string& label) {
  if (ids.empty()) bad("select the closed shapes to hatch");
  Points v;
  Numbers counts;
  for (EntityId id : ids) {
    const Points l = closedLoop(current(d, id), tolerance);
    if (l.size() < 2) bad("a shape is too small to hatch");
    v.insert(v.end(), l.begin(), l.end());
    counts.push_back(double(l.size()));
  }
  return inTransaction(d, label, [&] { return newHatch(d, std::move(v), std::move(counts), fill); });
}

}  // namespace aiocad::doc::edit
