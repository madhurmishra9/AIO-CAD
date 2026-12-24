// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/sheets.h"

#include <cmath>
#include <map>

#include "error.h"

namespace aiocad::doc {

using geom2d::Vec2;

namespace {
[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

double num(const Entity& e, const char* name) { return std::get<double>(e.props.at(name)); }
bool flag(const Entity& e, const char* name) { return std::get<bool>(e.props.at(name)); }
const std::string& str(const Entity& e, const char* name) { return std::get<std::string>(e.props.at(name)); }
EntityId refOf(const Entity& e, const char* name) {
  const auto it = e.props.find(std::string_view(name));
  const Ref* r = it == e.props.end() ? nullptr : std::get_if<Ref>(&it->second);
  return r ? r->id : kNoEntity;
}
Vec2 vec(const Entity& e, const char* name) {
  const Point p = std::get<Point>(e.props.at(name));
  return {p.x, p.y};
}

Vec3 times(const Vec3& a, double k) { return {a[0] * k, a[1] * k, a[2] * k}; }
Vec3 plus(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 unit(const Vec3& a) { return times(a, 1 / std::sqrt(dot(a, a))); }
Axes fromXY(const Vec3& x, const Vec3& y) { return {x, y, cross(x, y)}; }

struct Named {
  const char* name;
  Axes axes;
};
const std::vector<Named>& named() {
  static const std::vector<Named> n = [] {
    const Vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1}, mX{-1, 0, 0}, mY{0, -1, 0};
    // from the front, right and above
    const Vec3 out = unit({1, -1, 1}), right = unit({1, 1, 0});
    return std::vector<Named>{{"front", fromXY(X, Z)},  {"back", fromXY(mX, Z)},   {"right", fromXY(Y, Z)},
                              {"left", fromXY(mY, Z)},  {"top", fromXY(X, Y)},     {"bottom", fromXY(X, mY)},
                              {"iso", {right, cross(out, right), out}}};
  }();
  return n;
}
}  // namespace

bool paperSize(const std::string& name, double* w, double* h) {
  static const std::map<std::string, std::pair<double, double>> sizes{
      {"A0", {841, 1189}},        {"A1", {594, 841}},           {"A2", {420, 594}},
      {"A3", {297, 420}},         {"A4", {210, 297}},           {"Letter", {215.9, 279.4}},
      {"Legal", {215.9, 355.6}},  {"ANSI-B", {279.4, 431.8}},   {"ANSI-C", {431.8, 558.8}},
      {"ANSI-D", {558.8, 863.6}}, {"ANSI-E", {863.6, 1117.6}},
  };
  const auto it = sizes.find(name);
  if (it == sizes.end()) return false;
  *w = it->second.first;
  *h = it->second.second;
  return true;
}

const std::vector<std::string>& paperNames() {
  static const std::vector<std::string> n{"A4",     "A3",     "A2",     "A1",     "A0",    "Letter",
                                          "Legal", "ANSI-B", "ANSI-C", "ANSI-D", "ANSI-E"};
  return n;
}

Vec2 sheetSize(const Entity& sheet) {
  Vec2 s;
  if (!paperSize(str(sheet, "paper"), &s.x, &s.y)) bad("unknown paper size '" + str(sheet, "paper") + "'");
  return flag(sheet, "landscape") ? Vec2{s.y, s.x} : s;
}

geom2d::Box2 sheetFrame(const Entity& sheet) {
  const Vec2 s = sheetSize(sheet);
  const double m = num(sheet, "margin");
  return {{num(sheet, "binding"), m}, {s.x - m, s.y - m}};
}

Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec3 Axes::at(Vec2 p, double d) const { return plus(plus(times(x, p.x), times(y, p.y)), times(z, d)); }

Axes axesOf(const Entity& view) {
  const Numbers& n = std::get<Numbers>(view.props.at("axes"));
  if (n.size() != 6) return {};
  return fromXY({n[0], n[1], n[2]}, {n[3], n[4], n[5]});
}

Numbers axesValue(const Axes& a) { return {a.x[0], a.x[1], a.x[2], a.y[0], a.y[1], a.y[2]}; }

std::optional<Axes> axesNamed(std::string_view name) {
  for (const Named& n : named()) {
    if (name == n.name) return n.axes;
  }
  return std::nullopt;
}

std::string axesName(const Axes& a) {
  for (const Named& n : named()) {
    if (dot(a.x, n.axes.x) > 1 - 1e-9 && dot(a.y, n.axes.y) > 1 - 1e-9) return n.name;
  }
  return "";
}

Axes beside(const Axes& of, Side side, bool firstAngle) {
  // Third angle: the view on the right shows the right side.
  const auto turned = [&](Side s) -> Axes {
    switch (s) {
      case Side::Right: return {times(of.z, -1), of.y, of.x};
      case Side::Left: return {of.z, of.y, times(of.x, -1)};
      case Side::Above: return {of.x, times(of.z, -1), of.y};
      case Side::Below: return {of.x, of.z, times(of.y, -1)};
    }
    return of;
  };
  if (!firstAngle) return turned(side);
  switch (side) {
    case Side::Right: return turned(Side::Left);
    case Side::Left: return turned(Side::Right);
    case Side::Above: return turned(Side::Below);
    case Side::Below: return turned(Side::Above);
  }
  return of;
}

std::pair<Axes, double> cutAlong(const Axes& of, Vec2 a, Vec2 b, bool flip) {
  Vec2 d = geom2d::unit(b - a);
  const bool upright = std::abs(d.y) > std::abs(d.x);
  if (upright ? d.y < 0 : d.x < 0) d = d * -1.0;
  const Vec3 along = plus(times(of.x, d.x), times(of.y, d.y));
  // The way it looks: to the right of an upright cut, up from a level one.
  const Vec2 l = (upright ? Vec2{d.y, -d.x} : Vec2{-d.y, d.x}) * (flip ? -1.0 : 1.0);
  Axes out;
  out.z = times(plus(times(of.x, l.x), times(of.y, l.y)), -1);
  if (upright) {
    out.y = along;
    out.x = cross(out.y, out.z);
  } else {
    out.x = along;
    out.y = cross(out.z, out.x);
  }
  return {out, out.depth(of.at(a, 0))};
}

ViewMap mapOf(const Entity& view) { return {vec(view, "position"), vec(view, "target"), num(view, "scale")}; }

bool showsSolids(const Entity& view) { return std::get<std::string>(view.props.at("kind")) != "model"; }

bool isSection(const Entity& view) { return !std::get<Points>(view.props.at("cut")).empty(); }

std::optional<geom2d::Box2> viewWindow(const Entity& view) {
  const Vec2 half{num(view, "width") / 2, num(view, "height") / 2}, at = vec(view, "position");
  if (!(half.x > 0 && half.y > 0)) return std::nullopt;
  return geom2d::Box2{at - half, at + half};
}

void checkSheet(const Entity& e) {
  const Vec2 size = sheetSize(e);
  const double m = num(e, "margin"), left = num(e, "binding");
  if (left + m > size.x - 20 || 2 * m > size.y - 20) bad("its margins leave no room on the paper");
}

void checkView(const Entity& e) {
  const double w = num(e, "width"), h = num(e, "height");
  if ((w > 0) != (h > 0)) bad("it needs both a width and a height, or neither");
  const Points& cut = std::get<Points>(e.props.at("cut"));
  const Numbers& a = std::get<Numbers>(e.props.at("axes"));
  if (a.size() != 6) bad("its direction needs 6 numbers");
  const Vec3 x{a[0], a[1], a[2]}, y{a[3], a[4], a[5]};
  if (std::abs(dot(x, x) - 1) > 1e-6 || std::abs(dot(y, y) - 1) > 1e-6 || std::abs(dot(x, y)) > 1e-6) {
    bad("its direction needs two unit vectors at right angles");
  }
  if (str(e, "kind") == "model") {
    if (!(w > 0)) bad("a view of the drawing needs a size");
    if (!cut.empty()) bad("only a part can be cut");
  }
  if (!cut.empty() && (cut.size() != 2 || samePlace(cut[0], cut[1]))) bad("a cut needs two different points");
  if (str(e, "align") != "none" && refOf(e, "parent") == kNoEntity) bad("it needs the view it is in line with");
}

void checkOnSheet(const Entity& e, const std::function<const Entity*(EntityId)>& find) {
  if (const EntityId on = refOf(e, "view"); on != kNoEntity) {
    const Entity* v = find(on);
    if (!v || refOf(*v, "owner") != refOf(e, "owner")) bad("it is on a view of another sheet");
    if (e.type == "dimension") {
      if (std::get<bool>(e.props.at("driving"))) bad("a dimension on a sheet can't drive the drawing");
      if (!std::get<Shapes>(e.props.at("shapes")).empty() && !std::get<Anchors>(e.props.at("anchors")).empty()) {
        bad("it can't measure a part and a drawing at once");
      }
    }
  } else if (const auto s = e.props.find("shapes"); e.type != "view" && s != e.props.end() &&
             !std::get<Shapes>(s->second).empty()) {
    bad("only what is on a view can be attached to a part");
  }
  if (e.type != "view") return;
  const Entity* parent = find(refOf(e, "parent"));
  if (!parent) return;
  if (!showsSolids(*parent) || !showsSolids(e)) bad("only views of a part belong together");
  if (std::get<Ref>(parent->props.at("assembly")) != std::get<Ref>(e.props.at("assembly"))) bad("it shows something else than the view it belongs to");
  if (str(e, "align") != "none" && refOf(*parent, "owner") != refOf(e, "owner")) bad("it is in line with a view of another sheet");
  int up = 0;
  for (const Entity* p = parent; p; p = find(refOf(*p, "parent"))) {
    if (p->id == e.id) bad("it depends on itself");
    if (++up > 100) bad("too many views depend on each other");
  }
}

Entity followParent(const Entity& view, const Entity& parent) {
  Entity e = view;
  const Points& cut = std::get<Points>(view.props.at("cut"));
  if (cut.size() == 2) {
    const auto [axes, at] = cutAlong(axesOf(parent), {cut[0].x, cut[0].y}, {cut[1].x, cut[1].y}, flag(view, "flip"));
    e.props["axes"] = axesValue(axes);
    e.props["cut_at"] = at;
  }
  const std::string& align = str(view, "align");
  if (align == "none") return e;
  e.props["scale"] = num(parent, "scale");
  // The part's origin lies as high, or as far across, in both.
  const Vec2 mine = vec(view, "target"), origin = mapOf(parent).toSheet({0, 0});
  Vec2 at = vec(view, "position");
  (align == "horizontal" ? at.y : at.x) = align == "horizontal" ? origin.y + mine.y / num(parent, "scale")
                                                                : origin.x + mine.x / num(parent, "scale");
  e.props["position"] = Point{at.x, at.y};
  return e;
}

bool listsMass(const Entity& table) {
  if (table.type != "table") return false;
  const auto& source = std::get<std::string>(table.props.at("source"));
  return (source == "bodies" || source == "assembly") && std::get<Numbers>(table.props.at("columns")).size() >= 5;
}

}  // namespace aiocad::doc
