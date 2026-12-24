// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/anchors.h"

#include <algorithm>
#include <charconv>
#include <cmath>

#include "document/geometry.h"
#include "document/schema.h"
#include "error.h"

namespace aiocad::doc {

namespace {

using geom2d::Vec2;

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

const Points* verticesOf(const Entity& e) {
  return e.type == "polyline" ? &std::get<Points>(e.props.at("vertices")) : nullptr;
}

bool openEllipse(const geom2d::Ellipse& el) { return geom2d::sweep(el.t0, el.t1) < geom2d::kTwoPi - 1e-12; }

// Clamped, open and not drawn as closed: the first and last control points are the curve's ends.
bool splineEnds(const Entity& e) {
  if (std::get<bool>(e.props.at("closed"))) return false;
  if (std::get<Points>(e.props.at("poles")).size() < 2) return false;
  const int64_t d = std::get<int64_t>(e.props.at("degree"));
  if (d < 1 || d > 10) return false;
  const auto degree = static_cast<size_t>(d);
  const Numbers& k = std::get<Numbers>(e.props.at("knots"));
  if (k.size() < 2 * (degree + 1)) return false;
  for (size_t i = 1; i <= degree; ++i) {
    if (k[i] != k[0] || k[k.size() - 1 - i] != k.back()) return false;
  }
  const Points& p = std::get<Points>(e.props.at("poles"));
  return !samePlace(p.front(), p.back());
}

enum class Shape { None, Point, Line, Circular, Ellipse, WholePolyline, Spline };

Shape shapeOf(const Anchor& a, const FindEntity& find) {
  const Entity* e = find(a.id);
  const auto part = parsePart(a.part);
  if (!e || !part || !anchorable(*e)) return Shape::None;
  if (const Entity* in = find(spaceOf(*e)); in && in->type == "block") return Shape::None;
  if (anchorPoint(*e, *part)) return Shape::Point;
  if (const auto c = anchorCurve(*e, *part)) {
    if (std::holds_alternative<geom2d::Line>(*c)) return Shape::Line;
    if (std::holds_alternative<geom2d::Ellipse>(*c)) return Shape::Ellipse;
    return Shape::Circular;
  }
  if (part->kind == PartKind::Whole) {
    if (e->type == "polyline") return Shape::WholePolyline;
    if (e->type == "spline") return Shape::Spline;
  }
  return Shape::None;
}

}  // namespace

std::optional<Part> parsePart(std::string_view t) {
  if (t.empty()) return Part{};
  if (t == "start") return Part{PartKind::Start};
  if (t == "end") return Part{PartKind::End};
  if (t == "centre") return Part{PartKind::Centre};
  if (t == "mid") return Part{PartKind::Mid};
  if (t == "origin") return Part{PartKind::Origin};
  if (t == "xaxis") return Part{PartKind::XAxis};
  if (t == "yaxis") return Part{PartKind::YAxis};
  if (t.size() < 2 || t.size() > 8 || (t[0] != 'v' && t[0] != 's')) return std::nullopt;
  if (t[1] == '0' && t.size() > 2) return std::nullopt;
  size_t n = 0;
  const auto [end, ec] = std::from_chars(t.data() + 1, t.data() + t.size(), n);
  if (ec != std::errc() || end != t.data() + t.size()) return std::nullopt;
  return Part{t[0] == 'v' ? PartKind::Vertex : PartKind::Segment, n};
}

std::string partName(const Part& p) {
  switch (p.kind) {
    case PartKind::Whole: return "";
    case PartKind::Start: return "start";
    case PartKind::End: return "end";
    case PartKind::Centre: return "centre";
    case PartKind::Mid: return "mid";
    case PartKind::Vertex: return "v" + std::to_string(p.index);
    case PartKind::Segment: return "s" + std::to_string(p.index);
    case PartKind::Origin: return "origin";
    case PartKind::XAxis: return "xaxis";
    case PartKind::YAxis: return "yaxis";
  }
  return "";
}

std::optional<Vec2> anchorPoint(const Entity& e, const Part& part) {
  const auto at = [&](const char* k) { return vec(std::get<Point>(e.props.at(k))); };
  switch (part.kind) {
    case PartKind::Whole:
      if (e.type == "point") return at("position");
      return std::nullopt;
    case PartKind::Centre:
      if (e.type == "circle" || e.type == "arc" || e.type == "ellipse") return at("centre");
      return std::nullopt;
    case PartKind::Mid:
      if (e.type == "line") return (at("start") + at("end")) / 2;
      return std::nullopt;
    case PartKind::Start:
    case PartKind::End: {
      const bool first = part.kind == PartKind::Start;
      if (e.type == "line") return at(first ? "start" : "end");
      if (e.type == "arc") {
        const auto a = std::get<geom2d::Arc>(toCurve(e));
        return a.c + geom2d::polar(first ? a.start : a.end, a.r);
      }
      if (e.type == "ellipse") {
        const auto el = std::get<geom2d::Ellipse>(toCurve(e));
        if (!openEllipse(el)) return std::nullopt;
        const double t = first ? el.t0 : el.t1;
        return el.c + el.major * std::cos(t) + el.minor() * std::sin(t);
      }
      if (e.type == "spline" && splineEnds(e)) {
        const Points& p = std::get<Points>(e.props.at("poles"));
        const PointW& q = first ? p.front() : p.back();
        return Vec2{q.x, q.y};
      }
      return std::nullopt;
    }
    case PartKind::Vertex: {
      const Points* v = verticesOf(e);
      if (!v || part.index >= v->size()) return std::nullopt;
      return Vec2{(*v)[part.index].x, (*v)[part.index].y};
    }
    case PartKind::Origin:
      if (e.type == "sketch") return Vec2{0, 0};
      return std::nullopt;
    case PartKind::Segment:
    case PartKind::XAxis:
    case PartKind::YAxis: return std::nullopt;
  }
  return std::nullopt;
}

std::optional<geom2d::Curve> anchorCurve(const Entity& e, const Part& part, bool* reversed) {
  if (reversed) *reversed = false;
  if (part.kind == PartKind::XAxis || part.kind == PartKind::YAxis) {
    if (e.type != "sketch") return std::nullopt;
    return geom2d::Line{{0, 0}, part.kind == PartKind::XAxis ? Vec2{100, 0} : Vec2{0, 100}};
  }
  if (part.kind == PartKind::Whole) {
    if (e.type != "line" && e.type != "circle" && e.type != "arc" && e.type != "ellipse") return std::nullopt;
    return toCurve(e);
  }
  const Points* v = part.kind == PartKind::Segment ? verticesOf(e) : nullptr;
  if (!v || part.index >= v->size()) return std::nullopt;
  const bool closed = std::get<bool>(e.props.at("closed"));
  if (part.index + 1 == v->size() && !closed) return std::nullopt;
  const PointW &a = (*v)[part.index], &b = (*v)[(part.index + 1) % v->size()];
  if (samePlace(a, b)) return std::nullopt;
  const auto segs = geom2d::segments({{{{a.x, a.y}, a.w}, {{b.x, b.y}, 0}}, false});
  if (segs.size() != 1) return std::nullopt;
  if (reversed) *reversed = segs[0].reversed;
  return segs[0].curve;
}

bool anchorable(const Entity& e) {
  return e.type == "sketch" || e.type == "point" || isCurveType(e.type);
}

EntityId spaceOf(const Entity& e) {
  if (e.type == "sketch") return e.id;
  const auto it = e.props.find("owner");
  return it == e.props.end() ? kNoEntity : std::get<Ref>(it->second).id;
}

bool resolves(const Anchor& a, const FindEntity& find) { return shapeOf(a, find) != Shape::None; }

void checkAnchors(const Entity& e, const FindEntity& find) {
  const Anchors& as = std::get<Anchors>(e.props.at("anchors"));
  std::vector<Shape> s;
  for (size_t i = 0; i < as.size(); ++i) {
    if (!parsePart(as[i].part)) bad("'" + as[i].part + "' isn't a part of an object");
    s.push_back(shapeOf(as[i], find));
    if (s.back() == Shape::None) {
      const std::string part = as[i].part.empty() ? std::string() : "'" + as[i].part + "' of ";
      bad("it is attached to " + part + "#" + std::to_string(as[i].id) + ", which can't be attached to");
    }
  }
  for (size_t i = 1; i < as.size(); ++i) {
    if (spaceOf(*find(as[i].id)) != spaceOf(*find(as[0].id))) bad("it joins objects of different sketches");
  }
  if (!as.empty() && (e.type == "dimension" || e.type == "hatch")) {
    const EntityId at = spaceOf(e), of = spaceOf(*find(as[0].id));
    const Entity* in = find(at);
    if (at != of && (of != kNoEntity || (in && (in->type == "sketch" || in->type == "level")))) bad("it is attached to objects of another sketch");
  }
  const auto is = [&](std::initializer_list<Shape> want) {
    return s.size() == want.size() && std::equal(s.begin(), s.end(), want.begin());
  };
  const auto curve = [&](size_t i) {
    return s[i] == Shape::Line || s[i] == Shape::Circular || s[i] == Shape::Ellipse;
  };
  if (e.type == "hatch") {
    for (size_t i = 0; i < as.size(); ++i) {
      if (!as[i].part.empty() || s[i] == Shape::Point) bad("a hatch's boundary is made of whole objects");
    }
    return;
  }
  for (size_t i = 0; i < as.size(); ++i) {
    for (size_t j = 0; j < i; ++j) {
      if (as[i] == as[j]) bad("it uses the same geometry twice");
    }
  }
  if (e.type == "projection") {
    if (s.size() != 1 || !as[0].part.empty() || s[0] == Shape::WholePolyline) bad("it can't follow an edge");
    if (spaceOf(*find(as[0].id)) == kNoEntity) bad("only curves in a sketch can follow an edge");
    return;
  }
  const std::string& kind = std::get<std::string>(e.props.at("kind"));
  if (e.type == "dimension") {
    const bool driving = std::get<bool>(e.props.at("driving"));
    if (as.empty()) {
      if (driving) bad("a driving dimension must be attached to geometry");
      return;
    }
    bool ok = false;
    if (kind == "linear" || kind == "aligned") {
      ok = is({Shape::Point, Shape::Point}) || is({Shape::Line});
      if (kind == "aligned") ok = ok || is({Shape::Point, Shape::Line});
    } else if (kind == "ordinate") {
      ok = is({Shape::Point, Shape::Point});
    } else if (kind == "angular") {
      ok = is({Shape::Line, Shape::Line});
    } else {
      ok = is({Shape::Circular});
    }
    if (!ok) bad("a " + kind + " dimension can't measure what it is attached to");
    if (!driving) return;
    if (kind == "ordinate") bad("an ordinate dimension can't drive the drawing");
    if (kind == "linear" && std::fmod(std::get<double>(e.props.at("rotation")), 90.0) != 0) {
      bad("only horizontal, vertical and aligned dimensions can drive the drawing");
    }
    if (kind == "angular") {
      const double a = std::get<double>(e.props.at("angle"));
      if (!(a > 0 && a < 360)) bad("the angle must be between 0 and 360 degrees");
    } else if (!(std::get<double>(e.props.at("length")) > 0)) {
      bad("the length must be greater than 0");
    }
    return;
  }
  bool ok = false;
  if (kind == "coincident") {
    ok = is({Shape::Point, Shape::Point});
  } else if (kind == "point_on_curve") {
    ok = s.size() == 2 && s[0] == Shape::Point && curve(1);
  } else if (kind == "horizontal" || kind == "vertical") {
    ok = is({Shape::Line}) || is({Shape::Point, Shape::Point});
  } else if (kind == "parallel" || kind == "perpendicular") {
    ok = is({Shape::Line, Shape::Line});
  } else if (kind == "tangent") {
    ok = s.size() == 2 && curve(0) && curve(1) && !is({Shape::Line, Shape::Line});
  } else if (kind == "equal") {
    ok = s.size() == 2 && s[0] == s[1] && curve(0);
  } else if (kind == "concentric") {
    ok = s.size() == 2 && curve(0) && curve(1) && s[0] != Shape::Line && s[1] != Shape::Line;
  } else if (kind == "symmetric") {
    ok = is({Shape::Point, Shape::Point, Shape::Line}) || is({Shape::Point, Shape::Point, Shape::Point});
  } else if (kind == "midpoint") {
    ok = is({Shape::Point, Shape::Line});
  } else if (kind == "fixed") {
    ok = s.size() == 1 && s[0] != Shape::Spline && find(as[0].id)->type != "sketch";
  }
  if (!ok) bad("a '" + kind + "' constraint can't join what it is attached to");
}

std::string anchorsText(const Anchors& anchors) {
  std::string out;
  for (const auto& a : anchors) {
    if (!out.empty()) out += ' ';
    out += std::to_string(a.id);
    if (!a.part.empty()) out += ':' + a.part;
  }
  return out;
}

Anchors parseAnchors(std::string_view t) {
  Anchors out;
  for (size_t i = 0; i < t.size();) {
    if (t[i] == ' ') {
      ++i;
      continue;
    }
    const size_t end = std::min(t.find(' ', i), t.size());
    const std::string_view word = t.substr(i, end - i);
    const size_t colon = word.find(':');
    const std::string_view num = word.substr(0, colon);
    Anchor a;
    const auto [p, ec] = std::from_chars(num.data(), num.data() + num.size(), a.id);
    if (ec != std::errc() || p != num.data() + num.size()) bad("'" + std::string(word) + "' isn't an anchor");
    if (colon != std::string_view::npos) {
      a.part = word.substr(colon + 1);
      if (a.part.empty() || !parsePart(a.part)) bad("'" + std::string(word) + "' isn't an anchor");
    }
    out.push_back(std::move(a));
    i = end;
  }
  return out;
}

}  // namespace aiocad::doc
