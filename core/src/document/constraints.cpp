// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/constraints.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "document/geometry.h"
#include "document/measure.h"
#include "document/schema.h"

namespace aiocad::doc {

using geom2d::Vec2;
using solver::CurveKind;
using solver::Rule;
using solver::SketchCurve;
using solver::SketchRule;

namespace {

constexpr double kRadToDeg = 180.0 / geom2d::kPi;

const Anchors& anchorsOf(const Entity& e) { return std::get<Anchors>(e.props.at("anchors")); }
const std::string& ruleKind(const Entity& e) { return std::get<std::string>(e.props.at("kind")); }

bool same(double a, double b) { return a == b || std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }
bool same(Vec2 a, Vec2 b) { return same(a.x, b.x) && same(a.y, b.y); }
// A solved value, or the one the entity has if only rounding differs.
double settle(double solved, double now) { return same(solved, now) ? now : solved; }
double settleAngle(double solved, double now) {
  return std::abs(std::remainder(solved - now, 360.0)) <= 1e-10 ? now : solved;
}

// The entity's geometry is described the same way: the same vertices, straight and curved in the
// same places. Otherwise the two states can't be compared value by value.
bool sameStructure(const Entity& a, const Entity& b) {
  if (a.type != b.type) return false;
  if (a.type == "polyline") {
    const Points &v = std::get<Points>(a.props.at("vertices")), &w = std::get<Points>(b.props.at("vertices"));
    if (v.size() != w.size() || a.props.at("closed") != b.props.at("closed")) return false;
    for (size_t i = 0; i < v.size(); ++i) {
      if ((v[i].w == 0) != (w[i].w == 0) || v[i].w * w[i].w < 0) return false;
    }
  }
  if (a.type == "ellipse") {
    return anchorPoint(a, {PartKind::Start}).has_value() == anchorPoint(b, {PartKind::Start}).has_value();
  }
  return true;
}

// Geometry that a "fixed" constraint keeps: everything but how it is drawn.
bool sameGeometry(const Entity& a, const Entity& b) {
  const auto& skip = commonDrawingProps();
  for (const auto& [k, v] : a.props) {
    if (k == "width" || std::find(skip.begin(), skip.end(), k) != skip.end()) continue;
    if (b.props.at(k) != v) return false;
  }
  return true;
}

// An ellipse as the solver sees it: a focus and the minor radius.
struct FocalEllipse {
  Vec2 centre, focus;
  double minor = 0;
};
FocalEllipse focal(const Entity& e) {
  const auto el = std::get<geom2d::Ellipse>(toCurve(e));
  const double a = geom2d::norm(el.major), b = a * el.ratio;
  return {el.c, el.c + geom2d::unit(el.major) * std::sqrt(std::max(0.0, (a - b) * (a + b))), b};
}

std::string shortNumber(double v) {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return buf;
}

std::string names(const std::vector<EntityId>& rules, const RuleView& view) {
  std::string out;
  for (size_t i = 0; i < rules.size() && i < 5; ++i) {
    const Entity* e = view.find(rules[i]);
    if (e) out += (out.empty() ? "" : ", ") + ruleTitle(*e);
  }
  if (rules.size() > 5) out += " and " + std::to_string(rules.size() - 5) + " more";
  return out;
}

std::vector<EntityId> unique(std::vector<EntityId> v) {
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
  return v;
}

}  // namespace

bool isRule(const Entity& e) {
  return e.type == "constraint" || e.type == "projection" || (e.type == "dimension" && std::get<bool>(e.props.at("driving")));
}

std::string ruleTitle(const Entity& e) {
  const std::string id = "#" + std::to_string(e.id);
  if (e.type == "dimension") {
    const bool angle = ruleKind(e) == "angular";
    return "dimension " + shortNumber(std::get<double>(e.props.at(angle ? "angle" : "length"))) + (angle ? "\u00B0" : "") +
           " (" + id + ")";
  }
  std::string kind = e.type == "projection" ? "projected edge" : ruleKind(e), on;
  std::replace(kind.begin(), kind.end(), '_', ' ');
  std::vector<EntityId> ids;
  for (const auto& a : anchorsOf(e)) ids.push_back(a.id);
  for (EntityId x : unique(ids)) on += (on.empty() ? "" : " and ") + ("#" + std::to_string(x));
  return kind + " (on " + on + ")";
}

// The rules' geometry can stop suiting them: a curved segment that was solved so flat that it is a line has no centre.
static bool allHold(const std::vector<EntityId>& rules, const RuleView& view) {
  try {
    const RuleSketch sk(rules, view);
    solver::validate(sk.sketch());
    return solver::holds(sk.sketch());
  } catch (const Error& e) {
    if (e.kind() != ErrorKind::InvalidArgument) throw;
    return false;
  }
}

bool ruleHolds(const RuleView& view, EntityId rule) { return allHold({rule}, view); }

std::vector<EntityId> connectedRules(const RuleView& view, EntityId seed, size_t limit) {
  std::set<EntityId> rules, seen;
  std::vector<EntityId> geometry;
  const auto addGeometry = [&](EntityId id) {
    // A sketch's origin and axes don't move, so they join nothing.
    if (const Entity* e = view.find(id); e && e->type == "sketch") return;
    if (seen.insert(id).second) geometry.push_back(id);
  };
  const auto addRule = [&](EntityId id) {
    const Entity* e = view.find(id);
    if (!e || !anchorsOf(*e).size() || !isRule(*e) || !rules.insert(id).second) return;
    for (const auto& a : anchorsOf(*e)) addGeometry(a.id);
  };
  if (const Entity* e = view.find(seed)) {
    if (e->props.count("anchors")) addRule(seed);
    else addGeometry(seed);
  }
  while (!geometry.empty() && rules.size() < limit) {
    const EntityId g = geometry.back();
    geometry.pop_back();
    for (EntityId r : view.holders(g)) addRule(r);
  }
  return {rules.begin(), rules.end()};
}

// ---------------------------------------------------------------- document -> sketch

RuleSketch::RuleSketch(const std::vector<EntityId>& rules, const RuleView& now, const RuleView* before,
                       const std::set<EntityId>& last, const std::set<EntityId>& rigid)
    : now_(now), before_(before), last_(last), rigid_(rigid) {
  for (const bool late : {false, true}) {
    for (EntityId id : rules) {
      if ((last.count(id) > 0) == late) addRule(*now.find(id));
    }
  }
}

const RuleSketch::Source& RuleSketch::source(EntityId id) {
  if (auto it = sources_.find(id); it != sources_.end()) return it->second;
  const Entity* now = now_.find(id);
  if (!now) throw Error(ErrorKind::Internal, "a constraint on a missing entity");
  const Entity* old = before_ ? before_->find(id) : nullptr;
  Source s{*now, now, false, false, rigid_.count(id) > 0};
  if (old && old != now && sameStructure(*old, *now)) {
    s.edited = !sameGeometry(*old, *now);
    s.start = *old;
    // A value bound to an expression is given, not a wish.
    for (const auto& [prop, _] : now->exprs) s.start.props[prop] = now->props.at(prop);
  }
  if (now->type == "sketch") {
    s.fixed = true;
  } else if (const Entity* layer = now_.find(std::get<Ref>(now->props.at("layer")).id)) {
    s.fixed = std::get<bool>(layer->props.at("locked"));
  }
  return sources_.emplace(id, std::move(s)).first->second;
}

int RuleSketch::addPoint(const Source& s, Vec2 at, Vec2 wanted, bool derived) {
  const int p = int(sketch_.points.size());
  sketch_.points.push_back({at, s.fixed});
  if (!s.fixed && (s.edited || s.rigid)) {
    (!derived && (s.rigid || !(at == wanted)) ? hard_ : soft_).points.push_back({p, wanted});
  }
  return p;
}

int RuleSketch::addCurve(const Source& s, SketchCurve c, double wanted, bool bound, bool derived) {
  const int i = int(sketch_.curves.size());
  c.fixed = s.fixed || bound;
  sketch_.curves.push_back(c);
  if (c.kind != CurveKind::Line && !c.fixed && (s.edited || s.rigid)) {
    (!derived && (s.rigid || c.radius != wanted) ? hard_ : soft_).radii.push_back({i, wanted});
  }
  return i;
}

int RuleSketch::endPoint(EntityId id, bool first) {
  const Source& s = source(id);
  if (s.now->type == "arc" || s.now->type == "ellipse") curve(id, {});  // its ends are on the curve
  Placed& p = placed_[id];
  int& slot = first ? p.a : p.b;
  if (slot < 0) {
    const Part part{first ? PartKind::Start : PartKind::End};
    slot = addPoint(s, *anchorPoint(s.start, part), *anchorPoint(*s.now, part));
  }
  return slot;
}

int RuleSketch::centre(EntityId id) {
  const Source& s = source(id);
  Placed& p = placed_[id];
  if (p.centre < 0) {
    p.centre = addPoint(s, *anchorPoint(s.start, {PartKind::Centre}), *anchorPoint(*s.now, {PartKind::Centre}));
  }
  return p.centre;
}

int RuleSketch::vertex(EntityId id, size_t i) {
  const Source& s = source(id);
  Placed& p = placed_[id];
  if (auto it = p.vertices.find(i); it != p.vertices.end()) return it->second;
  const int k = addPoint(s, *anchorPoint(s.start, {PartKind::Vertex, i}), *anchorPoint(*s.now, {PartKind::Vertex, i}));
  return p.vertices[i] = k;
}

int RuleSketch::origin(EntityId id, size_t i) {
  const Source& s = source(id);
  Placed& p = placed_[id];
  if (auto it = p.vertices.find(i); it != p.vertices.end()) return it->second;
  // Far enough out for the solver to work at the drawing's scale, wherever that is.
  const Vec2 at = i == 0 ? Vec2{0, 0} : i == 1 ? Vec2{100, 0} : Vec2{0, 100};
  const int k = addPoint(s, at, at);
  return p.vertices[i] = k;
}

int RuleSketch::curve(EntityId id, const Part& part) {
  const Source& s = source(id);
  if (part.kind == PartKind::XAxis || part.kind == PartKind::YAxis) {
    const size_t i = part.kind == PartKind::XAxis ? 0 : 1;
    if (auto it = placed_[id].segments.find(i); it != placed_[id].segments.end()) return it->second.curve;
    const int a = origin(id, 0), b = origin(id, i + 1);
    const int c = addCurve(s, {CurveKind::Line, a, b}, 0, false);
    placed_[id].segments[i] = {c, -1, false};
    return c;
  }
  if (part.kind == PartKind::Segment) {
    if (auto it = placed_[id].segments.find(part.index); it != placed_[id].segments.end()) return it->second.curve;
    const size_t n = std::get<Points>(s.now->props.at("vertices")).size();
    bool reversed = false;
    const auto start = anchorCurve(s.start, part, &reversed), now = anchorCurve(*s.now, part);
    if (!start || !now || start->index() != now->index()) {
      throw Error(ErrorKind::InvalidArgument, "a polyline segment that a constraint uses has no length");
    }
    const int v0 = vertex(id, part.index), v1 = vertex(id, (part.index + 1) % n);
    Placed::Segment seg{-1, -1, reversed};
    if (std::holds_alternative<geom2d::Line>(*start)) {
      seg.curve = addCurve(s, {CurveKind::Line, v0, v1}, 0, false);
    } else {
      const auto &a = std::get<geom2d::Arc>(*start), &b = std::get<geom2d::Arc>(*now);
      seg.centre = addPoint(s, a.c, b.c, true);
      SketchCurve c{CurveKind::Arc, reversed ? v1 : v0, reversed ? v0 : v1, seg.centre};
      c.radius = a.r;
      seg.curve = addCurve(s, c, b.r, false, true);
    }
    placed_[id].segments[part.index] = seg;
    return seg.curve;
  }

  if (placed_[id].curve >= 0) return placed_[id].curve;
  const std::string& type = s.now->type;
  int out = -1;
  if (type == "line") {
    const int a = endPoint(id, true), b = endPoint(id, false);
    out = addCurve(s, {CurveKind::Line, a, b}, 0, false);
  } else if (type == "circle" || type == "arc") {
    SketchCurve c{type == "circle" ? CurveKind::Circle : CurveKind::Arc};
    c.centre = centre(id);
    c.radius = std::get<double>(s.start.props.at("radius"));
    if (type == "arc") {
      Placed& p = placed_[id];
      const Part from{PartKind::Start}, to{PartKind::End};
      c.a = p.a = addPoint(s, *anchorPoint(s.start, from), *anchorPoint(*s.now, from));
      c.b = p.b = addPoint(s, *anchorPoint(s.start, to), *anchorPoint(*s.now, to));
    }
    out = addCurve(s, c, std::get<double>(s.now->props.at("radius")), s.now->exprs.count("radius") > 0);
  } else if (type == "ellipse") {
    const FocalEllipse a = focal(s.start), b = focal(*s.now);
    SketchCurve c{CurveKind::Ellipse};
    c.centre = centre(id);
    Placed& p = placed_[id];
    c.focus = p.focus = addPoint(s, a.focus, b.focus);
    c.radius = a.minor;
    const Part from{PartKind::Start}, to{PartKind::End};
    if (anchorPoint(s.start, from)) {
      c.a = p.a = addPoint(s, *anchorPoint(s.start, from), *anchorPoint(*s.now, from));
      c.b = p.b = addPoint(s, *anchorPoint(s.start, to), *anchorPoint(*s.now, to));
    }
    out = addCurve(s, c, b.minor, false);
  } else {
    throw Error(ErrorKind::Internal, "a constraint on a " + type + " as a curve");
  }
  return placed_[id].curve = out;
}

int RuleSketch::point(const Anchor& a) {
  const Part part = *parsePart(a.part);
  switch (part.kind) {
    case PartKind::Whole: {  // a point entity
      const Source& s = source(a.id);
      Placed& p = placed_[a.id];
      if (p.a < 0) p.a = addPoint(s, *anchorPoint(s.start, part), *anchorPoint(*s.now, part));
      return p.a;
    }
    case PartKind::Start: return endPoint(a.id, true);
    case PartKind::End: return endPoint(a.id, false);
    case PartKind::Centre: return centre(a.id);
    case PartKind::Mid: {
      const int c = curve(a.id, {});
      const Source& s = source(a.id);
      Placed& p = placed_[a.id];
      if (p.mid < 0) {
        p.mid = addPoint(s, *anchorPoint(s.start, part), *anchorPoint(*s.now, part), true);
        SketchRule r{Rule::Midpoint, {p.mid}, {c}};
        rule(kNoEntity, r);
      }
      return p.mid;
    }
    case PartKind::Vertex: return vertex(a.id, part.index);
    case PartKind::Origin: return origin(a.id, 0);
    case PartKind::Segment:
    case PartKind::XAxis:
    case PartKind::YAxis: break;
  }
  throw Error(ErrorKind::Internal, "an anchor isn't a point");
}

int RuleSketch::curve(const Anchor& a) { return curve(a.id, *parsePart(a.part)); }

int RuleSketch::centreOf(const Anchor& a) {
  const Part part = *parsePart(a.part);
  if (part.kind != PartKind::Segment) return centre(a.id);
  curve(a);
  return placed_[a.id].segments.at(part.index).centre;
}

void RuleSketch::rule(EntityId owner, SketchRule r) {
  sketch_.rules.push_back(r);
  owners_.push_back(owner);
}

void RuleSketch::fix(const Entity& e, const Anchor& a) {
  const auto hold = [&](int p) { rule(e.id, {Rule::FixPoint, {p}}); };
  const Entity* t = now_.find(a.id);
  const Part part = *parsePart(a.part);
  if (anchorPoint(*t, part)) return hold(point(a));
  if (t->type == "spline") {  // a projected one: only its ends take part
    if (anchorPoint(*t, {PartKind::Start})) hold(endPoint(a.id, true)), hold(endPoint(a.id, false));
    return;
  }
  if (t->type == "polyline" && part.kind == PartKind::Whole) {
    const size_t n = std::get<Points>(t->props.at("vertices")).size();
    if (2 * n > kMaxGroupValues) {
      throw Error(ErrorKind::Conflict, "polyline #" + std::to_string(a.id) + " is too large to be used in constraints");
    }
    for (size_t i = 0; i < n; ++i) hold(vertex(a.id, i));
    for (size_t i = 0; i < n; ++i) {
      const auto c = anchorCurve(*t, {PartKind::Segment, i});
      if (c && std::holds_alternative<geom2d::Arc>(*c)) rule(e.id, {Rule::FixRadius, {}, {curve(a.id, {PartKind::Segment, i})}});
    }
    return;
  }
  const SketchCurve c = sketch_.curves[size_t(curve(a))];
  for (int p : {c.a, c.b, c.centre, c.focus}) {
    if (p >= 0) hold(p);
  }
  if (c.kind != CurveKind::Line) rule(e.id, {Rule::FixRadius, {}, {curve(a)}});
}

void RuleSketch::complete() {
  std::vector<EntityId> ids;
  for (const auto& [id, _] : placed_) ids.push_back(id);
  for (EntityId id : ids) {
    const Entity& e = *sources_.at(id).now;
    if (e.type == "sketch") continue;
    if (e.type == "point") {
      point({id, ""});
    } else if (e.type == "polyline") {
      for (size_t i = 0; i < std::get<Points>(e.props.at("vertices")).size(); ++i) {
        vertex(id, i);
        if (anchorCurve(e, {PartKind::Segment, i})) curve(id, {PartKind::Segment, i});
      }
    } else if (e.type == "spline") {
      endPoint(id, true), endPoint(id, false);
    } else {
      curve(id, {});
    }
  }
}

// A line that is told to be horizontal or vertical turns about its middle, at its length, if
// nothing else decides; otherwise it could shrink to a point.
void RuleSketch::turn(const Anchor& a, bool horizontal) {
  const Source& s = sources_.at(a.id);
  const SketchCurve c = sketch_.curves[size_t(curve(a))];
  if (s.fixed || s.edited || s.rigid) return;
  const Vec2 p = sketch_.points[size_t(c.a)].at, q = sketch_.points[size_t(c.b)].at, d = q - p;
  const double half = geom2d::norm(d) / 2;
  const Vec2 h = horizontal ? Vec2{d.x < 0 ? -half : half, 0} : Vec2{0, d.y < 0 ? -half : half};
  const Vec2 m = (p + q) * 0.5;
  soft_.points.push_back({c.a, m - h});
  soft_.points.push_back({c.b, m + h});
}

// A new length or distance moves the second point along, if nothing else decides; the first stays.
void RuleSketch::resize(const Entity& dimension, const SketchRule& r) {
  const Entity* old = before_ ? before_->find(dimension.id) : nullptr;
  if (!before_ || (old && isRule(*old) && old->props.at("length") == dimension.props.at("length"))) return;
  for (const auto& a : anchorsOf(dimension)) {
    const Source& s = sources_.at(a.id);
    if (s.fixed || s.edited || s.rigid) return;
  }
  const Vec2 p = sketch_.points[size_t(r.p[0])].at, q = sketch_.points[size_t(r.p[1])].at, d = q - p;
  Vec2 to = p + geom2d::unit(d) * r.value;
  if (r.rule == Rule::DistanceX) to = {p.x + (d.x < 0 ? -r.value : r.value), q.y};
  if (r.rule == Rule::DistanceY) to = {q.x, p.y + (d.y < 0 ? -r.value : r.value)};
  soft_.points.push_back({r.p[0], p});
  soft_.points.push_back({r.p[1], to});
}

void RuleSketch::addRule(const Entity& e) {
  const Anchors& as = anchorsOf(e);
  if (e.type == "projection") return fix(e, as[0]);
  const std::string& kind = ruleKind(e);
  // Two ends of a line, or two points.
  const auto pair = [&](Rule r, double value = 0) {
    SketchRule out{r};
    if (as.size() == 1) {
      const SketchCurve c = sketch_.curves[size_t(curve(as[0]))];
      out.p[0] = c.a, out.p[1] = c.b;
    } else {
      out.p[0] = point(as[0]), out.p[1] = point(as[1]);
    }
    out.value = value;
    rule(e.id, out);
    if (e.type == "dimension") resize(e, out);
  };
  const auto curves = [&](Rule r) {
    SketchRule out{r};
    out.c[0] = curve(as[0]), out.c[1] = curve(as[1]);
    rule(e.id, out);
  };

  if (e.type == "dimension") {
    const double length = std::get<double>(e.props.at("length"));
    if (kind == "linear") {
      const double turn = std::abs(std::fmod(std::get<double>(e.props.at("rotation")), 180.0));
      pair(turn == 90 ? Rule::DistanceY : Rule::DistanceX, length);
    } else if (kind == "aligned") {
      if (as.size() == 2 && !anchorPoint(*now_.find(as[1].id), *parsePart(as[1].part))) {
        SketchRule r{Rule::DistanceLine, {point(as[0])}, {curve(as[1])}};
        r.value = length;
        rule(e.id, r);
      } else {
        pair(Rule::Distance, length);
      }
    } else if (kind == "angular") {
      SketchRule r{Rule::Angle};
      r.c[0] = curve(as[0]), r.c[1] = curve(as[1]);
      // Which way the legs run is in the dimension's points, which go with the geometry they were
      // drawn on: the state before this edit if there is one.
      const Entity* old = before_ ? before_->find(e.id) : nullptr;
      const bool before = old && old->type == "dimension" && anchorsOf(*old) == as && ruleKind(*old) == kind;
      const Points& p = std::get<Points>((before ? *old : e).props.at("points"));
      for (size_t i = 0; i < 2; ++i) {
        const Part part = *parsePart(as[i].part);
        const auto l = std::get<geom2d::Line>(*anchorCurve(before ? source(as[i].id).start : *now_.find(as[i].id), part));
        r.reversed[i] = geom2d::dot({p[i + 1].x - p[0].x, p[i + 1].y - p[0].y}, l.b - l.a) < 0;
      }
      const double a = std::get<double>(e.props.at("angle"));
      r.value = (a > 180 ? 360 - a : a) * kDegToRad;
      rule(e.id, r);
    } else {
      SketchRule r{Rule::Radius, {}, {curve(as[0])}};
      r.value = kind == "diameter" ? length / 2 : length;
      rule(e.id, r);
    }
    return;
  }

  if (kind == "coincident") return pair(Rule::Coincident);
  if (kind == "horizontal" || kind == "vertical") {
    pair(kind == "horizontal" ? Rule::Horizontal : Rule::Vertical);
    if (before_ && as.size() == 1 && last_.count(e.id)) turn(as[0], kind == "horizontal");
    return;
  }
  if (kind == "parallel") return curves(Rule::Parallel);
  if (kind == "perpendicular") return curves(Rule::Perpendicular);
  if (kind == "tangent") return curves(Rule::Tangent);
  if (kind == "equal") return curves(Rule::Equal);
  if (kind == "fixed") return fix(e, as[0]);
  if (kind == "concentric") return rule(e.id, {Rule::Coincident, {centreOf(as[0]), centreOf(as[1])}});
  if (kind == "point_on_curve") return rule(e.id, {Rule::PointOnCurve, {point(as[0])}, {curve(as[1])}});
  if (kind == "midpoint") return rule(e.id, {Rule::Midpoint, {point(as[0])}, {curve(as[1])}});
  if (kind == "symmetric") {
    SketchRule r{Rule::SymmetricPoint, {point(as[0]), point(as[1])}};
    if (anchorPoint(*now_.find(as[2].id), *parsePart(as[2].part))) {
      r.p[2] = point(as[2]);
    } else {
      r.rule = Rule::SymmetricLine;
      r.c[0] = curve(as[2]);
    }
    return rule(e.id, r);
  }
  throw Error(ErrorKind::Internal, "unknown constraint '" + kind + "'");
}

solver::Targets RuleSketch::targets(bool shape) const {
  solver::Targets t = hard_;
  if (shape) {
    t.points.insert(t.points.end(), soft_.points.begin(), soft_.points.end());
    t.radii.insert(t.radii.end(), soft_.radii.begin(), soft_.radii.end());
  }
  return t;
}

size_t RuleSketch::valueCount() const {
  size_t n = 2 * sketch_.points.size();
  for (const auto& c : sketch_.curves) n += c.kind != CurveKind::Line;
  return n;
}

// ---------------------------------------------------------------- sketch -> document

std::map<EntityId, Entity> RuleSketch::apply(const solver::Solution& s, bool exact) const {
  std::map<EntityId, Entity> out;
  const auto at = [&](int p) { return s.points[size_t(p)]; };
  for (const auto& [id, p] : placed_) {
    const Entity& now = *sources_.at(id).now;
    if (sources_.at(id).fixed) continue;
    Entity e = now;
    // What an expression sets is not for the solver to change, so there only rounding can differ.
    const auto settled = [&](const char* prop, double v, double was) {
      return exact && !now.exprs.count(prop) ? v : settle(v, was);
    };
    const auto put = [&](const char* prop, Vec2 v) {
      Point& q = std::get<Point>(e.props.at(prop));
      q = {settled(prop, v.x, q.x), settled(prop, v.y, q.y)};
    };
    const auto number = [&](const char* prop, double v, bool angle = false) {
      double& x = std::get<double>(e.props.at(prop));
      x = angle ? settleAngle(v, x) : settled(prop, v, x);
    };
    if (now.type == "point") {
      put("position", at(p.a));
    } else if (now.type == "line") {
      if (p.a >= 0) put("start", at(p.a));
      if (p.b >= 0) put("end", at(p.b));
    } else if (now.type == "circle" || now.type == "arc") {
      if (p.centre >= 0) put("centre", at(p.centre));
      if (p.curve >= 0) number("radius", s.radii[size_t(p.curve)]);
      if (p.a >= 0) {
        number("start_angle", geom2d::normAngle(geom2d::angleOf(at(p.a) - at(p.centre))) * kRadToDeg, true);
        number("end_angle", geom2d::normAngle(geom2d::angleOf(at(p.b) - at(p.centre))) * kRadToDeg, true);
      }
    } else if (now.type == "ellipse") {
      if (p.centre >= 0) put("centre", at(p.centre));
      if (p.curve >= 0) {
        const Vec2 f = at(p.focus) - at(p.centre);
        const double b = s.radii[size_t(p.curve)], a = std::hypot(geom2d::norm(f), b);
        const Vec2 dir = geom2d::norm(f) > 1e-6 * b ? geom2d::unit(f) : geom2d::unit(vec(std::get<Point>(now.props.at("major"))));
        put("major", dir * a);
        number("ratio", std::min(1.0, b / a));
        if (p.a >= 0) {
          const auto param = [&](int q) {
            const Vec2 v = at(q) - at(p.centre);
            return geom2d::normAngle(std::atan2(geom2d::cross(dir, v) / b, geom2d::dot(dir, v) / a)) * kRadToDeg;
          };
          number("start_param", param(p.a), true);
          number("end_param", param(p.b), true);
        }
      }
    } else if (now.type == "spline") {
      Points& poles = std::get<Points>(e.props.at("poles"));
      const Points was = poles;
      const auto move = [&](PointW& q, int k) {
        if (k >= 0) q.x = settled("poles", at(k).x, q.x), q.y = settled("poles", at(k).y, q.y);
      };
      move(poles.front(), p.a);
      move(poles.back(), p.b);
      if (poles != was) e.props["fit"] = Points{};  // it no longer goes through them
    } else if (now.type == "polyline") {
      Points& v = std::get<Points>(e.props.at("vertices"));
      for (const auto& [i, k] : p.vertices) {
        v[i].x = settled("vertices", at(k).x, v[i].x), v[i].y = settled("vertices", at(k).y, v[i].y);
      }
      for (const auto& [i, seg] : p.segments) {
        if (seg.centre < 0) continue;
        const SketchCurve& c = sketch_.curves[size_t(seg.curve)];
        const Vec2 m = at(seg.centre);
        const geom2d::Arc arc{m, s.radii[size_t(seg.curve)], geom2d::normAngle(geom2d::angleOf(at(c.a) - m)),
                              geom2d::normAngle(geom2d::angleOf(at(c.b) - m))};
        const double bulge = geom2d::bulgeOf(arc, seg.reversed);
        if (std::abs(bulge - v[i].w) > 1e-12 * std::max(1.0, std::abs(bulge))) v[i].w = bulge;
      }
    }
    if (e.props == now.props) continue;
    for (const auto& [prop, text] : now.exprs) {
      if (e.props.at(prop) == now.props.at(prop)) continue;
      throw RuleError(ErrorKind::Conflict,
                      "the constraints would change '" + prop + "' of " + now.type + " #" + std::to_string(id) +
                          ", which is set to " + text,
                      {});
    }
    out.emplace(id, std::move(e));
  }
  return out;
}

// ---------------------------------------------------------------- solving an edit

namespace {

[[noreturn]] void refuse(ErrorKind kind, const std::string& why, std::vector<EntityId> rules, const RuleView& view) {
  rules = unique(std::move(rules));
  rules.erase(std::remove(rules.begin(), rules.end(), kNoEntity), rules.end());
  const std::string n = names(rules, view);
  throw RuleError(kind, n.empty() ? why : why + ": " + n, rules);
}

bool reached(const solver::Solution& s, const solver::Targets& t, double size) {
  const double tol = 1e-6 + 1e-9 * size;
  for (const auto& p : t.points) {
    if (geom2d::dist(s.points[size_t(p.point)], p.at) > tol) return false;
  }
  for (const auto& r : t.radii) {
    if (std::abs(s.radii[size_t(r.curve)] - r.radius) > tol) return false;
  }
  return true;
}

double sizeOf(const solver::Sketch& s) {
  geom2d::Box2 box;
  for (const auto& p : s.points) box.add(p.at);
  return box.diagonal();
}

// The rules that keep an edit from being made: the ones that contradict its values taken as given.
std::vector<EntityId> preventing(const RuleSketch& sk, const solver::Targets& want, const solver::CancelFn& cancelled) {
  solver::Sketch s = sk.sketch();
  std::vector<EntityId> owners = sk.owners();
  for (const auto& p : want.points) {
    s.points.push_back({p.at, true});
    s.rules.push_back({Rule::Coincident, {p.point, int(s.points.size()) - 1}});
    owners.push_back(kNoEntity);
  }
  for (const auto& r : want.radii) {
    SketchRule k{Rule::Radius, {}, {r.curve}};
    k.value = r.radius;
    if (s.curves[size_t(r.curve)].kind == CurveKind::Ellipse) continue;
    s.rules.push_back(k);
    owners.push_back(kNoEntity);
  }
  std::vector<EntityId> out;
  for (int i : solver::solve(s, {}, cancelled).conflicts) out.push_back(owners[size_t(i)]);
  return out;
}

}  // namespace

std::map<EntityId, Entity> solveRules(const RuleView& before, const RuleView& now, const std::set<EntityId>& touched,
                                      const std::set<EntityId>& created, const std::set<EntityId>& rigid, bool strict,
                                      const solver::CancelFn& cancelled) {
  std::map<EntityId, Entity> changes;
  // The rules this edit may have broken.
  std::set<EntityId> check;
  for (EntityId id : touched) {
    const Entity* e = now.find(id);
    if (!e) continue;
    if (e->props.count("anchors")) {
      if (isRule(*e)) check.insert(id);
      continue;
    }
    const Entity* old = before.find(id);
    if (old && old->props == e->props) continue;
    for (EntityId h : now.holders(id)) {
      if (const Entity* r = now.find(h); r && isRule(*r)) check.insert(h);
    }
  }
  if (check.empty()) return changes;

  // A fixed part stays put, whoever moves it.
  const auto keepsPlace = [&](const Entity& r) {
    if ((r.type != "projection" && ruleKind(r) != "fixed") || created.count(r.id)) return true;
    const Anchor& a = anchorsOf(r)[0];
    const Entity *e = now.find(a.id), *old = before.find(a.id);
    if (!old || old == e) return true;
    const Part part = *parsePart(a.part);
    const auto p = anchorPoint(*e, part), q = anchorPoint(*old, part);
    if (p && q) return same(*p, *q);
    if (part.kind == PartKind::Segment) {
      const auto &v = std::get<Points>(e->props.at("vertices")), &w = std::get<Points>(old->props.at("vertices"));
      const size_t i = part.index, n = v.size();
      return n == w.size() && v[i] == w[i] && samePlace(v[(i + 1) % n], w[(i + 1) % n]);
    }
    return sameGeometry(*e, *old);
  };
  std::set<EntityId> done;
  for (EntityId seed : check) {
    if (done.count(seed)) continue;
    const std::vector<EntityId> group = connectedRules(now, seed);
    std::vector<EntityId> touchedRules, moved;
    for (EntityId r : group) {
      done.insert(r);
      if (!check.count(r)) continue;
      touchedRules.push_back(r);
      if (!keepsPlace(*now.find(r))) moved.push_back(r);
    }
    if (!moved.empty()) refuse(ErrorKind::Conflict, "This is fixed in place", moved, now);

    const auto oversized = [&](const RuleSketch& sk) { return sk.valueCount() > kMaxGroupValues; };
    std::map<EntityId, Entity> result;
    const RuleSketch local(touchedRules, now);
    if (!solver::holds(local.sketch())) {
      RuleSketch sk(group, now, &before, created, rigid);
      if (oversized(sk)) refuse(ErrorKind::Conflict, "Too much geometry is joined by constraints to solve", {}, now);
      const double size = sizeOf(sk.sketch());
      const solver::Targets want = sk.targets(false), all = sk.targets(true);
      solver::Solution s;
      const auto good = [&] { return s.status == solver::Status::Solved && reached(s, want, size); };
      s = solver::solve(sk.sketch(), all, cancelled);
      if (!good() && s.status != solver::Status::Cancelled && all.points.size() + all.radii.size() !=
                                                                    want.points.size() + want.radii.size()) {
        s = solver::solve(sk.sketch(), want, cancelled);
      }
      if (s.status == solver::Status::Cancelled) throw Error(ErrorKind::Cancelled, "cancelled");
      if (!good()) {
        std::vector<EntityId> rules;
        for (int i : s.conflicts) rules.push_back(sk.owners()[size_t(i)]);
        if (s.status == solver::Status::Solved) {
          refuse(ErrorKind::Conflict, "Constraints prevent this change", preventing(sk, want, cancelled), now);
        }
        if (s.status == solver::Status::Flipped) {
          refuse(ErrorKind::Conflict, "This would turn part of the drawing inside out", rules, now);
        }
        refuse(ErrorKind::Conflict, "These constraints can't be kept together", rules, now);
      }
      result = sk.apply(s);
      // Leaving values that differ by rounding as they were can be too much for the direction of a short line.
      const RuleView solved{[&](EntityId id) -> const Entity* {
                              auto it = result.find(id);
                              return it != result.end() ? &it->second : now.find(id);
                            },
                            now.holders};
      if (!std::all_of(group.begin(), group.end(), [&](EntityId r) { return ruleHolds(solved, r); })) {
        result = sk.apply(s, true);
        if (result.empty()) refuse(ErrorKind::Conflict, "These constraints can't be kept together", touchedRules, now);
      }
    }

    // New rules that say nothing new.
    const bool anyNew = std::any_of(group.begin(), group.end(), [&](EntityId r) { return created.count(r) > 0; });
    if ((strict && anyNew) || !result.empty()) {
      const RuleView solved{[&](EntityId id) -> const Entity* {
                              auto it = result.find(id);
                              return it != result.end() ? &it->second : now.find(id);
                            },
                            now.holders};
      if (!result.empty() && !allHold(group, solved)) {
        refuse(ErrorKind::Conflict, "These constraints can't be kept together", touchedRules, now);
      }
      const RuleSketch sk(group, solved, nullptr, created);
      if (strict && anyNew && !oversized(sk)) {
        const solver::Analysis a = solver::analyse(sk.sketch(), cancelled);
        std::map<EntityId, size_t> parts, idle;
        for (EntityId o : sk.owners()) ++parts[o];
        std::vector<EntityId> implied;
        for (const auto& r : a.redundant) {
          const EntityId o = sk.owners()[size_t(r.rule)];
          if (created.count(o)) ++idle[o];
        }
        for (const auto& [o, n] : idle) {
          if (n != parts[o]) continue;
          for (const auto& r : a.redundant) {
            if (sk.owners()[size_t(r.rule)] != o) continue;
            for (int i : r.impliedBy) {
              if (sk.owners()[size_t(i)] != o) implied.push_back(sk.owners()[size_t(i)]);
            }
          }
          refuse(ErrorKind::Redundant, "The drawing already keeps this", implied, now);
        }
      }
    }
    for (auto& [id, e] : result) changes[id] = std::move(e);
  }
  return changes;
}

}  // namespace aiocad::doc
