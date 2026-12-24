// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/project.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <BRepAdaptor_Curve.hxx>
#include <GeomConvert.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>

#include "document/constraints.h"
#include "document/geometry.h"
#include "error.h"

namespace aiocad::part {

using geom2d::Vec2;

namespace {

constexpr double kTiny = 1e-7;  // mm: less than this is a point

// An ellipse c + u·cos t + v·sin t, t from t0 to t1 (t1 > t0), for any u and v: by its own axes
// (Rytz's construction in numbers), anticlockwise.
std::optional<geom2d::Curve> conic(Vec2 c, Vec2 u, Vec2 v, double t0, double t1) {
  const bool whole = t1 - t0 >= geom2d::kTwoPi - 1e-9;
  const double size = std::max(geom2d::norm(u), geom2d::norm(v));
  if (size < kTiny) return std::nullopt;
  // Turn t so that the axes are square to each other.
  const double turn = 0.5 * std::atan2(2 * geom2d::dot(u, v), geom2d::dot(u, u) - geom2d::dot(v, v));
  Vec2 a = u * std::cos(turn) + v * std::sin(turn), b = v * std::cos(turn) - u * std::sin(turn);
  double s0 = t0 - turn, s1 = t1 - turn;
  if (geom2d::norm(b) > geom2d::norm(a) * (1 + 1e-12)) {  // the longer one first: t -> t - 90°
    const Vec2 old = a;
    a = b, b = -old;
    s0 -= geom2d::kPi / 2, s1 -= geom2d::kPi / 2;
  }
  const double ra = geom2d::norm(a), rb = geom2d::norm(b);
  if (rb < 1e-9 * ra || rb < kTiny) {
    // Seen from the side: the line it covers.
    double lo = std::min(std::cos(s0), std::cos(s1)), hi = std::max(std::cos(s0), std::cos(s1));
    for (double k = std::ceil(s0 / geom2d::kPi); k * geom2d::kPi <= s1; ++k) {
      const double x = std::cos(k * geom2d::kPi);
      lo = std::min(lo, x), hi = std::max(hi, x);
    }
    if ((hi - lo) * ra < kTiny) return std::nullopt;
    return geom2d::Line{c + a * lo, c + a * hi};
  }
  if (geom2d::cross(a, b) < 0) {  // seen from behind: it runs the other way
    std::swap(s0, s1);
    s0 = -s0, s1 = -s1;
  }
  if (std::fabs(ra - rb) <= 1e-9 * ra) {
    if (whole) return geom2d::Circle{c, ra};
    const double at = geom2d::angleOf(a);
    return geom2d::Arc{c, ra, geom2d::normAngle(at + s0), geom2d::normAngle(at + s1)};
  }
  if (whole) return geom2d::Ellipse{c, a, rb / ra, 0, geom2d::kTwoPi};
  return geom2d::Ellipse{c, a, rb / ra, geom2d::normAngle(s0), geom2d::normAngle(s1)};
}

const doc::ShapeRef& sourceOf(const doc::Entity& projection) {
  return std::get<doc::Shapes>(projection.props.at("source")).at(0);
}
EntityId curveIdOf(const doc::Entity& projection) {
  return std::get<doc::Anchors>(projection.props.at("anchors")).at(0).id;
}

double apart(const geom2d::Curve& a, const geom2d::Curve& b) {
  const Vec2 a0 = geom2d::start(a), a1 = geom2d::end(a), b0 = geom2d::start(b), b1 = geom2d::end(b);
  const auto middle = [](const geom2d::Curve& c) {
    const auto r = geom2d::range(c);
    return geom2d::pointAt(c, (r.t0 + r.t1) / 2);
  };
  const double ends = std::min(geom2d::dist(a0, b0) + geom2d::dist(a1, b1), geom2d::dist(a0, b1) + geom2d::dist(a1, b0));
  return ends + geom2d::dist(middle(a), middle(b));
}

// A line keeps its direction, so that what is attached to its ends stays there.
geom2d::Curve turnedLike(const geom2d::Curve& was, geom2d::Curve now) {
  const auto *a = std::get_if<geom2d::Line>(&was), *b = std::get_if<geom2d::Line>(&now);
  if (a && b && geom2d::dot(a->b - a->a, b->b - b->a) < 0) return geom2d::Line{b->b, b->a};
  return now;
}

}  // namespace

std::optional<geom2d::Curve> projected(const TopoDS_Edge& edge, const Frame& frame) {
  const gp_XYZ o = frame.axes.Location().XYZ(), x = frame.axes.XDirection().XYZ(), y = frame.axes.YDirection().XYZ();
  const auto point = [&](const gp_Pnt& p) { return Vec2{(p.XYZ() - o).Dot(x), (p.XYZ() - o).Dot(y)}; };
  const auto along = [&](const gp_Dir& d, double r) { return Vec2{d.XYZ().Dot(x) * r, d.XYZ().Dot(y) * r}; };
  try {
    const BRepAdaptor_Curve c(edge);
    const double t0 = c.FirstParameter(), t1 = c.LastParameter();
    if (c.GetType() == GeomAbs_Line) {
      const geom2d::Line l{point(c.Value(t0)), point(c.Value(t1))};
      if (geom2d::dist(l.a, l.b) < kTiny) return std::nullopt;
      return l;
    }
    if (c.GetType() == GeomAbs_Circle) {
      const gp_Circ k = c.Circle();
      return conic(point(k.Location()), along(k.XAxis().Direction(), k.Radius()), along(k.YAxis().Direction(), k.Radius()), t0, t1);
    }
    if (c.GetType() == GeomAbs_Ellipse) {
      const gp_Elips k = c.Ellipse();
      return conic(point(k.Location()), along(k.XAxis().Direction(), k.MajorRadius()),
                   along(k.YAxis().Direction(), k.MinorRadius()), t0, t1);
    }
    // Anything else as a spline: seeing one from a direction only moves its poles.
    Handle(Geom_Curve) whole = Handle(Geom_Curve)::DownCast(c.Curve().Curve()->Transformed(c.Trsf()));
    Handle(Geom_BSplineCurve) b = GeomConvert::CurveToBSplineCurve(new Geom_TrimmedCurve(whole, t0, t1));
    if (b->IsPeriodic()) b->SetNotPeriodic();
    geom2d::Spline s;
    s.degree = b->Degree();
    geom2d::Box2 box;
    for (int i = 1; i <= b->NbPoles(); ++i) {
      s.poles.push_back(point(b->Pole(i)));
      box.add(s.poles.back());
      if (b->IsRational()) s.weights.push_back(b->Weight(i));
    }
    for (int i = 1; i <= b->NbKnots(); ++i) s.knots.insert(s.knots.end(), size_t(b->Multiplicity(i)), b->Knot(i));
    if (box.diagonal() < kTiny) return std::nullopt;
    geom2d::validate(s);
    return s;
  } catch (const Standard_Failure&) {  // no curve in space, or one that can't be converted
    return std::nullopt;
  } catch (const Error&) {
    return std::nullopt;
  }
}

bool samePlace(const geom2d::Curve& a, const geom2d::Curve& b) {
  if (a.index() != b.index()) return false;
  // Enough that a file opened on another computer isn't changed by its last digits.
  const auto size = [](const geom2d::Curve& c) {
    const auto box = geom2d::bounds(c);
    return geom2d::norm(box.min) + geom2d::norm(box.max);
  };
  const double tolerance = 1e-9 * (1 + std::max(size(a), size(b)));
  if (const auto *s = std::get_if<geom2d::Spline>(&a), *t = std::get_if<geom2d::Spline>(&b); s && t) {
    if (s->degree != t->degree || s->poles.size() != t->poles.size()) return false;
    for (size_t i = 0; i < s->poles.size(); ++i) {
      if (geom2d::dist(s->poles[i], t->poles[i]) > tolerance) return false;
    }
    return true;
  }
  if (const auto *c = std::get_if<geom2d::Circle>(&a), *k = std::get_if<geom2d::Circle>(&b); c && k) {
    return geom2d::dist(c->c, k->c) <= tolerance && std::fabs(c->r - k->r) <= tolerance;
  }
  if (const auto *e = std::get_if<geom2d::Ellipse>(&a), *f = std::get_if<geom2d::Ellipse>(&b); e && f) {
    const double axes = std::min(geom2d::dist(e->major, f->major), geom2d::dist(e->major, -f->major));
    if (geom2d::dist(e->c, f->c) > tolerance || axes > tolerance || std::fabs(e->ratio - f->ratio) > 1e-9) return false;
    return (geom2d::closed(a) && geom2d::closed(b)) || apart(a, b) <= 3 * tolerance;
  }
  return apart(a, b) <= 3 * tolerance;
}

Followed follow(EntityId sketch, const std::map<EntityId, const doc::Entity*>& all, const Frame& frame,
                const std::map<EntityId, SolidPtr>& bodies, const std::function<bool()>& cancelled) {
  Followed out;
  size_t lost = 0;
  for (const auto& [id, p] : all) {
    if (p->type != "projection") continue;
    const auto c = all.find(curveIdOf(*p));
    if (c == all.end() || doc::spaceOf(*c->second) != sketch) continue;
    const doc::Entity& curve = *c->second;
    const doc::ShapeRef& ref = sourceOf(*p);
    const auto body = bodies.find(ref.of);
    const auto found = body == bodies.end() || !body->second ? Solid::Found{} : body->second->find(ref);
    // The nearest, if its edge has been cut up.
    const geom2d::Curve was = doc::toCurve(curve);
    std::optional<geom2d::Curve> best;
    for (const TopoDS_Shape& s : found.unsure ? std::vector<TopoDS_Shape>{} : found.shapes) {
      const auto k = projected(TopoDS::Edge(s), frame);
      if (k && doc::curveTypeOf(*k) == curve.type && (!best || apart(*k, was) < apart(*best, was))) best = k;
    }
    if (!best) {
      ++lost;
      continue;
    }
    if (samePlace(*best, was)) continue;
    doc::Entity moved = curve;
    for (auto& [prop, v] : doc::propsOf(turnedLike(was, *best))) {
      moved.props[prop] = std::move(v);
      moved.exprs.erase(prop);
    }
    out.changed.emplace(curve.id, std::move(moved));
  }
  if (lost > 0) {
    out.warning = lost == 1 ? "a projected edge no longer exists: its curve stays where it was"
                            : std::to_string(lost) + " projected edges no longer exist: their curves stay where they were";
  }
  if (out.changed.empty()) return out;

  // The rest of the sketch follows through its constraints, from the projected curves' new places.
  std::map<EntityId, std::set<EntityId>> holders;
  for (const auto& [id, e] : all) {
    const auto as = e->props.find("anchors");
    if (as == e->props.end()) continue;
    for (const auto& a : std::get<doc::Anchors>(as->second)) holders[a.id].insert(id);
  }
  const doc::RuleView view{[&](EntityId id) -> const doc::Entity* {
                             if (const auto c = out.changed.find(id); c != out.changed.end()) return &c->second;
                             const auto e = all.find(id);
                             return e == all.end() ? nullptr : e->second;
                           },
                           [&](EntityId id) {
                             const auto h = holders.find(id);
                             return h == holders.end() ? std::set<EntityId>{} : h->second;
                           }};
  std::set<EntityId> rules;
  for (const auto& [id, _] : out.changed) {
    const auto h = view.holders(id);
    rules.insert(h.begin(), h.end());
  }
  try {
    auto rest = doc::solveRules(view, view, rules, {}, {}, false, cancelled);
    for (auto& [id, e] : rest) out.changed.insert_or_assign(id, std::move(e));
  } catch (const Error& e) {
    if (e.kind() == ErrorKind::Cancelled) throw;
    out.changed.clear();
    out.warning = std::string("its projected edges can't follow the part: ") + e.what();
  }
  return out;
}

std::vector<EntityId> project(doc::Document& d, const PartState& state, EntityId sketch, const doc::Shapes& refs,
                              const std::string& label) {
  const StepState* st = state.step(sketch);
  if (!st || !st->sketch) throw Error(ErrorKind::State, "the sketch isn't built, so there is nothing to project onto it");
  // Which edges the sketch has already.
  std::vector<doc::ShapeRef> have;
  for (EntityId id : d.listPending("projection")) {
    const auto p = d.getPending(id);
    const auto c = d.getPending(curveIdOf(*p));
    if (c && doc::spaceOf(*c) == sketch) have.push_back(sourceOf(*p));
  }
  std::vector<std::pair<doc::ShapeRef, geom2d::Curve>> add;
  size_t points = 0, known = 0;
  for (const doc::ShapeRef& ref : refs) {
    if (ref.kind != "edge" && ref.kind != "face") throw Error(ErrorKind::InvalidArgument, "only edges and faces can be projected");
    const auto body = st->bodies.find(ref.of);
    if (body == st->bodies.end()) throw Error(ErrorKind::NotFound, "that body comes after the sketch, or has no solid there");
    const auto found = body->second->find(ref);
    if (found.shapes.empty() || found.unsure) throw Error(ErrorKind::NotFound, "that " + ref.kind + " comes after the sketch");
    for (const TopoDS_Shape& s : found.shapes) {
      TopTools_IndexedMapOfShape edges;
      TopExp::MapShapes(s, TopAbs_EDGE, edges);
      for (int i = 1; i <= edges.Extent(); ++i) {
        const auto c = projected(TopoDS::Edge(edges(i)), st->sketch->frame);
        if (!c) {
          ++points;
          continue;
        }
        const doc::ShapeRef r = body->second->refer(edges(i), ref.of);
        if (std::find(have.begin(), have.end(), r) != have.end()) {
          ++known;
          continue;
        }
        have.push_back(r);
        // A face's opposite sides can cover each other, seen square to it.
        if (std::any_of(add.begin(), add.end(), [&](const auto& a) { return samePlace(a.second, *c); })) continue;
        add.push_back({r, *c});
      }
    }
  }
  if (add.empty()) {
    if (known == 0 && points > 0) throw Error(ErrorKind::InvalidArgument, "seen from here, that is only a point");
    return {};
  }
  const bool own = !d.inTransaction();
  if (own) d.begin(label);
  try {
    std::vector<EntityId> out;
    for (const auto& [ref, c] : add) {
      const EntityId id = d.create(doc::curveTypeOf(c));
      d.set(id, "owner", doc::Ref{sketch});
      for (auto& [prop, v] : doc::propsOf(c)) d.set(id, prop, std::move(v));
      const EntityId p = d.create("projection");
      d.set(p, "anchors", doc::Anchors{{id, ""}});
      d.set(p, "source", doc::Shapes{ref});
      out.push_back(id);
    }
    if (own) d.commit();
    return out;
  } catch (...) {
    if (own && d.inTransaction()) d.abort();
    throw;
  }
}

}  // namespace aiocad::part
