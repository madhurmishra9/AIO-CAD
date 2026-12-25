// SPDX-License-Identifier: GPL-3.0-or-later
#include "sheet/compose.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "document/geometry.h"
#include "document/sheets.h"
#include "document/transact.h"
#include "error.h"
#include "sheet/drawing.h"

namespace aiocad::sheet {

using doc::Document;
using doc::Entity;
using doc::inTransaction;
using doc::Point;
using doc::Ref;
using geom2d::Box2;
using geom2d::Vec2;

namespace {

constexpr double kGap = 12;  // least room around and between views, mm of paper

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

template <class T>
const T& prop(const Entity& e, const char* name) {
  return std::get<T>(e.props.at(name));
}

Entity need(const Document& d, EntityId id, const char* type) {
  auto e = d.getPending(id);
  if (!e || e->type != type) throw Error(ErrorKind::NotFound, "no " + std::string(type) + " #" + std::to_string(id));
  return *e;
}

EntityId make(Document& d, const char* type, const std::map<std::string, doc::Value>& props) {
  const EntityId id = d.create(type);
  for (const auto& [k, v] : props) d.set(id, k, v);
  return id;
}

// The committed and pending entities.
draw2d::Scene sceneOf(const Document& d) {
  draw2d::Scene s;
  for (EntityId id : d.listPending()) {
    if (auto e = d.getPending(id)) s.put(*e);
  }
  return s;
}

// ---- title blocks

struct Cell {
  double x0, y0, x1, y1;
  const char *label, *tag, *text;
  double height;
};
struct Title {
  const char *id, *name;
  double width, height;
  std::vector<Cell> cells;
};

const std::vector<Title>& titles() {
  static const std::vector<Title> all = {
      {"iso-large", "Title block ISO", 180, 36,
       {{0, 24, 60, 36, "Owner", "OWNER", "", 3.5}, {60, 24, 180, 36, "Title", "TITLE", "{sheet}", 5},
        {0, 12, 60, 24, "Drawn by", "DRAWN BY", "", 3}, {60, 12, 95, 24, "Date", "DATE", "", 3},
        {95, 12, 125, 24, "Material", "MATERIAL", "", 2.5}, {125, 12, 180, 24, "Drawing number", "NUMBER", "", 3.5},
        {0, 0, 30, 12, "Scale", "SCALE", "{scale}", 3}, {30, 0, 60, 12, "Paper", "PAPER", "{paper}", 3},
        {60, 0, 95, 12, "Projection", "PROJECTION", "{projection}", 3}, {95, 0, 125, 12, "Revision", "REVISION", "", 3},
        {125, 0, 180, 12, "Sheet", "SHEET", "{number} / {count}", 3}}},
      {"iso-small", "Title block ISO small", 120, 20,
       {{0, 10, 75, 20, "Title", "TITLE", "{sheet}", 3.5}, {75, 10, 120, 20, "Drawing number", "NUMBER", "", 3},
        {0, 0, 35, 10, "Drawn by", "DRAWN BY", "", 2.5}, {35, 0, 60, 10, "Date", "DATE", "", 2.5},
        {60, 0, 75, 10, "Scale", "SCALE", "{scale}", 2.5}, {75, 0, 100, 10, "Projection", "PROJECTION", "{projection}", 2.5},
        {100, 0, 120, 10, "Sheet", "SHEET", "{number} / {count}", 2.5}}},
      {"us-large", "Title block US", 190.5, 38.1,
       {{0, 25.4, 63.5, 38.1, "COMPANY", "OWNER", "", 3.5}, {63.5, 25.4, 190.5, 38.1, "TITLE", "TITLE", "{sheet}", 5},
        {0, 12.7, 63.5, 25.4, "DRAWN", "DRAWN BY", "", 3}, {63.5, 12.7, 101.6, 25.4, "DATE", "DATE", "", 3},
        {101.6, 12.7, 133.35, 25.4, "MATERIAL", "MATERIAL", "", 2.5}, {133.35, 12.7, 190.5, 25.4, "DWG NO", "NUMBER", "", 3.5},
        {0, 0, 31.75, 12.7, "SCALE", "SCALE", "{scale}", 3}, {31.75, 0, 63.5, 12.7, "SIZE", "PAPER", "{paper}", 3},
        {63.5, 0, 101.6, 12.7, "PROJECTION", "PROJECTION", "{projection}", 3}, {101.6, 0, 133.35, 12.7, "REV", "REVISION", "", 3},
        {133.35, 0, 190.5, 12.7, "SHEET", "SHEET", "{number} OF {count}", 3}}},
      {"us-small", "Title block US small", 127, 20.32,
       {{0, 10.16, 76.2, 20.32, "TITLE", "TITLE", "{sheet}", 3.5}, {76.2, 10.16, 127, 20.32, "DWG NO", "NUMBER", "", 3},
        {0, 0, 35.56, 10.16, "DRAWN", "DRAWN BY", "", 2.5}, {35.56, 0, 60.96, 10.16, "DATE", "DATE", "", 2.5},
        {60.96, 0, 76.2, 10.16, "SCALE", "SCALE", "{scale}", 2.5}, {76.2, 0, 104.14, 10.16, "PROJECTION", "PROJECTION", "{projection}", 2.5},
        {104.14, 0, 127, 10.16, "SHEET", "SHEET", "{number} OF {count}", 2.5}}},
  };
  return all;
}

Vec2 corner(const Entity& sheet) {
  const Box2 f = doc::sheetFrame(sheet);
  return {f.max.x, f.min.y};
}

// The insert in the sheet's lower right corner.
std::optional<Entity> titleOf(const Document& d, const Entity& sheet) {
  const Vec2 at = corner(sheet);
  for (EntityId id : d.listPending("insert")) {
    const auto e = d.getPending(id);
    if (e && prop<Ref>(*e, "owner").id == sheet.id && geom2d::dist(doc::vec(prop<Point>(*e, "position")), at) < 1e-6) return e;
  }
  return std::nullopt;
}

// How much of the sheet's corner its title block takes.
Box2 titleBox(const Document& d, const Entity& sheet) {
  const auto e = titleOf(d, sheet);
  if (!e) return {};
  const draw2d::Scene s = sceneOf(d);
  return draw2d::draw(s, *e, {}).bounds;
}

// ---- placing

Vec2 sizeOf(const Box2& b) { return b.max - b.min; }

EntityId partView(Document& d, EntityId sheet, const doc::Axes& axes, Vec2 middle, double scale, const std::optional<Extents>& part) {
  Entity probe;
  probe.props["axes"] = doc::axesValue(axes);
  const Box2 b = part ? partBox(*part, probe) : Box2{{0, 0}, {0, 0}};
  const Vec2 c = b.centre();
  // Bodies that are hidden now stay hidden in it.
  doc::Refs hidden;
  const EntityId assembly = part ? part->assembly : 0;
  for (EntityId id : d.listPending(assembly ? "instance" : "body")) {
    const auto e = d.getPending(id);
    if (e && !prop<bool>(*e, "visible") && (!assembly || prop<Ref>(*e, "owner").id == assembly)) hidden.push_back(id);
  }
  return make(d, "view", {{"owner", Ref{sheet}}, {"axes", doc::axesValue(axes)}, {"position", Point{middle.x, middle.y}},
                          {"target", Point{c.x, c.y}}, {"scale", scale}, {"hidden", hidden},
                          {"kind", std::string(assembly ? "assembly" : "part")}, {"assembly", Ref{assembly}}});
}

// Scales from the largest picture that could fit on.
std::vector<double> scalesFrom(double least) {
  std::vector<double> out;
  for (double s : standardScales()) {
    if (s >= least * (1 - 1e-9)) out.push_back(s);
  }
  return out;
}

void addUsualViews(Document& d, const Entity& sheet, const Extents& part, double wanted) {
  const Box2 frame = doc::sheetFrame(sheet), title = titleBox(d, sheet);
  const bool first = prop<std::string>(sheet, "projection") == "first";
  const doc::Axes front = *doc::axesNamed("front"), iso = *doc::axesNamed("iso");
  const doc::Axes side = doc::beside(front, doc::Side::Right, first), top = doc::beside(front, first ? doc::Side::Below : doc::Side::Above, first);
  const auto box = [&](const doc::Axes& a) {
    Entity v;
    v.props["axes"] = doc::axesValue(a);
    return sizeOf(partBox(part, v));
  };
  const Vec2 f = box(front), i = box(iso);
  const double w = f.x, h = f.y, depth = box(side).x;
  const Vec2 room = sizeOf(frame);
  struct Place {
    Vec2 front, side, top;
    Box2 cell;  // what is left for the 3D view
    bool fits;
  };
  const auto place = [&](double s) {
    const double gx = (room.x - (w + depth) / s) / 3, gy = (room.y - (h + depth) / s) / 3;
    Place p;
    const double left = frame.min.x + gx + w / s / 2, right = frame.max.x - gx - depth / s / 2;
    const double up = frame.max.y - gy, down = frame.min.y + gy;
    p.front = {left, first ? up - h / s / 2 : down + h / s / 2};
    p.top = {left, first ? down + depth / s / 2 : up - depth / s / 2};
    p.side = {right, p.front.y};
    p.fits = gx >= kGap && gy >= kGap;
    const Box2 low{{left - w / s / 2, down}, {left + w / s / 2, down + (first ? depth : h) / s}};
    const Box2 lowSide{{right - depth / s / 2, down}, {right + depth / s / 2, down + h / s}};
    if (!title.empty() && (low.inflated(kGap / 2).overlaps(title) || (!first && lowSide.inflated(kGap / 2).overlaps(title)))) p.fits = false;
    const double from = left + w / s / 2 + gx / 2;
    p.cell = first ? Box2{{from, title.empty() ? frame.min.y : title.max.y}, {frame.max.x, up - h / s - gy / 2}}
                   : Box2{{from, down + h / s + gy / 2}, frame.max};
    return p;
  };
  double scale = wanted;
  if (!(scale > 0)) {
    scale = standardScales().back();
    for (double s : scalesFrom(std::max((w + depth) / room.x, (h + depth) / room.y))) {
      if (place(s).fits) {
        scale = s;
        break;
      }
    }
  }
  Place p = place(scale);
  const EntityId a = partView(d, sheet.id, front, p.front, scale, part);
  const EntityId b = partView(d, sheet.id, side, p.side, scale, part), c = partView(d, sheet.id, top, p.top, scale, part);
  d.set(b, "parent", Ref{a}), d.set(b, "align", std::string("horizontal"));
  d.set(c, "parent", Ref{a}), d.set(c, "align", std::string("vertical"));
  d.rename(a, "Front");
  d.rename(b, first ? "Left" : "Right");
  d.rename(c, "Top");
  const Vec2 cell = p.cell.empty() ? Vec2{} : sizeOf(p.cell) - Vec2{kGap, kGap};
  if (cell.x > 10 && cell.y > 10) {
    // The 3D view has no parent: it may be smaller, and says so then.
    const double s = std::max(scale, standardScale(std::max(i.x / cell.x, i.y / cell.y)));
    const EntityId v = partView(d, sheet.id, iso, p.cell.centre(), s, part);
    d.rename(v, "3D view");
    d.set(v, "hidden_lines", std::string("none"));
    if (s != scale) d.set(v, "caption", true);
  }
}

// What a view of this floor is called; nothing if there is only one floor.
std::optional<std::string> floorName(const Document& d, EntityId floor) {
  if (d.listPending("level").empty()) return std::nullopt;
  const auto e = d.getPending(floor ? floor : doc::kDocumentEntity);
  if (!e) return std::nullopt;
  const std::string name = floor ? e->name : prop<std::string>(*e, "ground_name");
  return name.empty() ? std::nullopt : std::optional(name);
}

void addWholeModel(Document& d, const Entity& sheet, double wanted, const std::vector<EntityId>& floors) {
  Box2 room = doc::sheetFrame(sheet).inflated(-5);
  const Box2 title = titleBox(d, sheet);
  if (!title.empty()) room.min.y = title.max.y + 5;
  std::vector<std::pair<EntityId, Box2>> shown;  // the floors with something on them
  for (EntityId f : floors) {
    if (const Box2 b = modelBox(d, f); !b.empty()) shown.emplace_back(f, b);
  }
  if (shown.empty()) return;
  // Side by side, all at one scale.
  const Vec2 size{sizeOf(room).x / double(shown.size()), sizeOf(room).y};
  double scale = wanted;
  if (!(scale > 0)) {
    double least = 1e-6;
    for (const auto& [f, m] : shown) least = std::max({least, sizeOf(m).x / size.x, sizeOf(m).y / size.y});
    scale = standardScale(least);
  }
  for (size_t i = 0; i < shown.size(); ++i) {
    const auto& [f, m] = shown[i];
    // As large as what it shows, with some room for what is added.
    const Vec2 on{std::clamp(sizeOf(m).x / scale + 10, 10.0, size.x), std::clamp(sizeOf(m).y / scale + 10, 10.0, size.y)}, c = m.centre();
    const EntityId v = make(d, "view", {{"owner", Ref{sheet.id}}, {"kind", std::string("model")}, {"scale", scale}, {"floor", Ref{f}},
                                        {"position", Point{room.min.x + size.x * (double(i) + 0.5), room.centre().y}}, {"target", Point{c.x, c.y}},
                                        {"width", on.x}, {"height", on.y}});
    d.rename(v, floorName(d, f).value_or("Drawing"));
  }
}

// `but`: the one it is for.
std::string freeName(const Document& d, const char* type, const std::string& stem, EntityId but) {
  std::set<std::string> used;
  for (EntityId id : d.listPending(type)) {
    if (const auto e = d.getPending(id); e && id != but) used.insert(e->name);
  }
  for (int k = 1;; ++k) {
    if (std::string n = stem + " " + std::to_string(k); !used.count(n)) return n;
  }
}

double lastOrder(const Document& d) {
  double out = 0;
  for (EntityId id : d.listPending("sheet")) {
    if (const auto e = d.getPending(id)) out = std::max(out, prop<double>(*e, "order"));
  }
  return out;
}

// The scale of the sheet's first view of a part; 0: it has none.
double sheetScale(const Document& d, EntityId sheet) {
  for (EntityId id : d.listPending("view")) {
    const auto e = d.getPending(id);
    if (e && prop<Ref>(*e, "owner").id == sheet && doc::showsSolids(*e)) return prop<double>(*e, "scale");
  }
  return 0;
}

}  // namespace

const std::vector<double>& standardScales() {
  static const std::vector<double> all = {0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000,
                                          2000, 5000, 10000, 20000, 50000, 100000};
  return all;
}

double standardScale(double atLeast) {
  for (double s : standardScales()) {
    if (s >= atLeast * (1 - 1e-9)) return s;
  }
  return std::min(atLeast, 1e6);
}

Box2 partBox(const Extents& p, const Entity& view) {
  const doc::Axes a = doc::axesOf(view);
  Box2 b;
  for (int k = 0; k < 8; ++k) b.add(a.seen({k & 1 ? p.max[0] : p.min[0], k & 2 ? p.max[1] : p.min[1], k & 4 ? p.max[2] : p.min[2]}));
  return b;
}

Box2 modelBox(const Document& d, EntityId floor) {
  // Drawn small on a sheet as large as can be, by the one who knows how.
  draw2d::Scene s = sceneOf(d);
  return modelBounds(s, 100, floor);
}

std::vector<std::string> titleBlocks() {
  std::vector<std::string> out;
  for (const auto& t : titles()) out.push_back(t.id);
  return out;
}

EntityId titleBlock(Document& d, const std::string& title) {
  if (title.empty()) return doc::kNoEntity;
  if (title[0] == '#') {
    EntityId id = 0;
    for (size_t i = 1; i < title.size(); ++i) {
      if (title[i] < '0' || title[i] > '9' || id > (UINT64_MAX - 9) / 10) bad("'" + title + "' isn't a block");
      id = id * 10 + EntityId(title[i] - '0');
    }
    return need(d, id, "block").id;
  }
  const auto t = std::find_if(titles().begin(), titles().end(), [&](const Title& x) { return title == x.id; });
  if (t == titles().end()) bad("there is no title block '" + title + "'");
  const std::string source = "title:" + title;
  for (EntityId id : d.listPending("block")) {
    const auto e = d.getPending(id);
    if (e && prop<std::string>(*e, "source") == source) return id;
  }
  return inTransaction(d, "Add title block", [&] {
    std::set<std::string> used;
    for (EntityId id : d.listPending("block")) {
      if (const auto e = d.getPending(id)) used.insert(e->name);
    }
    std::string name = t->name;
    for (int k = 2; used.count(name); ++k) name = std::string(t->name) + " " + std::to_string(k);
    const EntityId block = make(d, "block", {{"base", Point{t->width, 0}}, {"source", source}});
    d.rename(block, name);
    const auto line = [&](Point a, Point b, int64_t weight) {
      make(d, "line", {{"owner", Ref{block}}, {"start", a}, {"end", b}, {"lineweight", weight}});
    };
    line({0, 0}, {0, t->height}, 50);  // the frame is its other two sides
    line({0, t->height}, {t->width, t->height}, 50);
    for (const Cell& c : t->cells) {
      if (c.x0 > 0) line({c.x0, c.y0}, {c.x0, c.y1}, 18);
      if (c.y0 > 0) line({c.x0, c.y0}, {c.x1, c.y0}, 18);
      make(d, "text", {{"owner", Ref{block}}, {"position", Point{c.x0 + 1, c.y1 - 1}}, {"height", 1.8}, {"lineweight", int64_t(18)},
                       {"text", std::string(c.label)}, {"valign", std::string("top")}});
      make(d, "field", {{"owner", Ref{block}}, {"position", Point{c.x0 + 1.5, c.y0 + 1.8}}, {"height", c.height},
                                           {"tag", std::string(c.tag)}, {"prompt", std::string(c.label)}, {"text", std::string(c.text)},
                                           {"width", c.x1 - c.x0 - 3}});
    }
    return block;
  });
}

void setTitleBlock(Document& d, EntityId id, const std::string& title) {
  inTransaction(d, "Change title block", [&] {
    const Entity sheet = need(d, id, "sheet");
    doc::Strings fields;
    if (const auto old = titleOf(d, sheet)) {
      fields = prop<doc::Strings>(*old, "fields");
      d.remove(old->id);
    }
    if (const EntityId block = titleBlock(d, title)) {
      const Vec2 at = corner(sheet);
      make(d, "insert", {{"owner", Ref{id}}, {"block", Ref{block}}, {"position", Point{at.x, at.y}}, {"fields", fields}});
    }
    return 0;
  });
}

void setPaper(Document& d, EntityId id, const std::string& paper, bool landscape) {
  inTransaction(d, "Change paper", [&] {
    const auto title = titleOf(d, need(d, id, "sheet"));
    d.set(id, "paper", paper);
    d.set(id, "landscape", landscape);
    if (title) {
      const Vec2 at = corner(need(d, id, "sheet"));
      d.set(title->id, "position", Point{at.x, at.y});
    }
    return 0;
  });
}

EntityId addSheet(Document& d, const NewSheet& spec, const std::optional<Extents>& part) {
  if (!spec.content.empty() && spec.content != "part" && spec.content != "model") bad("a sheet can show \"part\" or \"model\"");
  if (spec.scale != 0 && !(spec.scale >= 1e-6 && spec.scale <= 1e6)) bad("that scale is out of range");
  return inTransaction(d, "Add sheet", [&] {
    const EntityId id = make(d, "sheet", {{"paper", spec.paper}, {"landscape", spec.landscape}, {"projection", spec.projection},
                                          {"order", lastOrder(d) + 1}});
    d.rename(id, spec.name.empty() ? freeName(d, "sheet", "Sheet", id) : spec.name);
    if (!spec.title.empty()) setTitleBlock(d, id, spec.title);
    const Entity sheet = need(d, id, "sheet");
    doc::checkSheet(sheet);
    if (spec.content == "part") {
      if (!part) bad("there is no part to show");
      addUsualViews(d, sheet, *part, spec.scale);
    } else if (spec.content == "model") {
      addWholeModel(d, sheet, spec.scale, spec.floors.empty() ? std::vector<EntityId>{0} : spec.floors);
    }
    return id;
  });
}

EntityId addPartView(Document& d, EntityId sheet, const std::string& direction, Vec2 at, double scale, const std::optional<Extents>& part) {
  const auto axes = doc::axesNamed(direction);
  if (!axes) bad("there is no direction '" + direction + "'");
  return inTransaction(d, "Add view", [&] {
    const Entity s = need(d, sheet, "sheet");
    double k = scale;
    if (!(k > 0)) k = sheetScale(d, sheet);
    if (!(k > 0)) {
      Entity probe;
      probe.props["axes"] = doc::axesValue(*axes);
      const Vec2 size = part ? sizeOf(partBox(*part, probe)) : Vec2{1, 1}, room = sizeOf(doc::sheetFrame(s)) / 2;
      k = standardScale(std::max({size.x / room.x, size.y / room.y, 1e-6}));
    }
    const EntityId v = partView(d, sheet, *axes, at, k, part);
    std::string name = direction == "iso" ? "3D view" : direction;
    name[0] = char(std::toupper(name[0]));
    d.rename(v, name);
    if (direction == "iso") d.set(v, "hidden_lines", std::string("none"));
    return v;
  });
}

EntityId addModelView(Document& d, EntityId sheet, const Box2& shown, Vec2 at, double wanted, EntityId floor) {
  return inTransaction(d, "Add view", [&] {
    const Entity s = need(d, sheet, "sheet");
    const Box2 window = shown.empty() ? modelBox(d, floor) : shown;
    if (window.empty()) bad("nothing is drawn yet that a view could show");
    double scale = wanted;
    if (!(scale > 0)) {
      const Vec2 all = sizeOf(window), room = sizeOf(doc::sheetFrame(s)) / 2;
      scale = standardScale(std::max({all.x / room.x, all.y / room.y, 1e-6}));
    }
    const Vec2 c = window.centre(), size = Vec2{std::max(window.max.x - window.min.x, 1e-6), std::max(window.max.y - window.min.y, 1e-6)} / scale +
                      (shown.empty() ? Vec2{4, 4} : Vec2{});
    const EntityId v = make(d, "view", {{"owner", Ref{sheet}}, {"kind", std::string("model")}, {"floor", Ref{floor}}, {"scale", scale}, {"position", Point{at.x, at.y}},
                                        {"target", Point{c.x, c.y}}, {"width", size.x}, {"height", size.y}});
    const auto named = floorName(d, floor);
    d.rename(v, named ? *named : freeName(d, "view", "Drawing", v));
    return v;
  });
}

EntityId projectView(Document& d, EntityId parent, Vec2 to, const std::optional<Extents>& part) {
  return inTransaction(d, "Project view", [&] {
    const Entity p = need(d, parent, "view");
    if (!doc::showsSolids(p)) bad("only a view of a part has others beside it");
    const Entity sheet = need(d, prop<Ref>(p, "owner").id, "sheet");
    const doc::ViewMap map = doc::mapOf(p);
    const Vec2 from = part ? map.toSheet(partBox(*part, p).centre()) : map.position, off = to - from;
    if (off == Vec2{}) bad("the view needs a place beside the other one");
    const bool across = std::abs(off.x) >= std::abs(off.y);
    const doc::Side side = across ? (off.x > 0 ? doc::Side::Right : doc::Side::Left) : (off.y > 0 ? doc::Side::Above : doc::Side::Below);
    const doc::Axes axes = doc::beside(doc::axesOf(p), side, prop<std::string>(sheet, "projection") == "first");
    const EntityId v = partView(d, sheet.id, axes, to, map.scale, part);
    d.set(v, "parent", Ref{parent});
    d.set(v, "kind", p.props.at("kind")), d.set(v, "assembly", p.props.at("assembly"));
    d.set(v, "align", std::string(across ? "horizontal" : "vertical"));
    d.set(v, "layer", p.props.at("layer"));
    d.set(v, "hidden", p.props.at("hidden"));
    d.set(v, "hidden_lines", p.props.at("hidden_lines"));
    d.set(v, "tangent_edges", p.props.at("tangent_edges"));
    std::string name = doc::axesName(axes);
    if (name.empty()) name = "view";
    name[0] = char(std::toupper(name[0]));
    d.rename(v, name);
    return v;
  });
}

EntityId sectionView(Document& d, EntityId parent, Vec2 a, Vec2 b, Vec2 to, const std::optional<Extents>& part) {
  if (geom2d::dist(a, b) < 1e-6) bad("a cut needs two different points");
  return inTransaction(d, "Section", [&] {
    const Entity p = need(d, parent, "view");
    if (!doc::showsSolids(p)) bad("only a part can be cut");
    const doc::ViewMap map = doc::mapOf(p);
    const Vec2 s = map.toView(a), e = map.toView(b);
    // In first angle it looks towards where it is put, in third angle from there.
    const auto looking = [&](bool flip) {
      const doc::Vec3 z = doc::cutAlong(doc::axesOf(p), s, e, flip).first.z;
      return doc::axesOf(p).seen({-z[0], -z[1], -z[2]});
    };
    const bool first = prop<std::string>(need(d, prop<Ref>(p, "owner").id, "sheet"), "projection") == "first";
    const Vec2 mid = (a + b) / 2;
    const bool flip = (geom2d::dot(looking(false), to - mid) > 0) != first;
    const doc::Axes axes = doc::cutAlong(doc::axesOf(p), s, e, flip).first;
    std::set<std::string> used;
    for (EntityId id : d.listPending("view")) {
      if (const auto v = d.getPending(id)) used.insert(prop<std::string>(*v, "letter"));
    }
    std::string letter = "A";
    for (int k = 0; used.count(letter); ++k) {
      // I, O and Q look like digits.
      static const std::string letters = "ABCDEFGHJKLMNPRSTUVWXYZ";
      const int n = int(letters.size());
      letter = k < n ? std::string(1, letters[size_t(k)]) : std::string{letters[size_t(k / n - 1) % letters.size()], letters[size_t(k % n)]};
    }
    const EntityId v = partView(d, prop<Ref>(p, "owner").id, axes, to, map.scale, part);
    d.set(v, "parent", Ref{parent});
    d.set(v, "kind", p.props.at("kind")), d.set(v, "assembly", p.props.at("assembly"));
    d.set(v, "cut", doc::Points{{s.x, s.y, 0}, {e.x, e.y, 0}});
    d.set(v, "flip", flip);
    d.set(v, "letter", letter);
    d.set(v, "layer", p.props.at("layer"));
    d.set(v, "hidden", p.props.at("hidden"));
    d.set(v, "hidden_lines", std::string("none"));
    const Vec2 u = geom2d::unit(b - a);
    if (std::abs(u.y) < 1e-6) d.set(v, "align", std::string("vertical"));
    if (std::abs(u.x) < 1e-6) d.set(v, "align", std::string("horizontal"));
    d.rename(v, "Section " + letter + "-" + letter);
    return v;
  });
}

Box2 areaOf(const Entity& view, const std::optional<Extents>& part) {
  const doc::ViewMap map = doc::mapOf(view);
  const Vec2 half = Vec2{prop<double>(view, "width"), prop<double>(view, "height")} / 2;
  if (half.x > 0) return {map.position - half, map.position + half};
  if (!doc::showsSolids(view) || !part) return {map.position, map.position};
  const Box2 b = partBox(*part, view);
  return {map.toSheet(b.min), map.toSheet(b.max)};
}

EntityId copySheet(Document& d, EntityId id) {
  return inTransaction(d, "Copy sheet", [&] {
    const Entity sheet = need(d, id, "sheet");
    std::map<EntityId, EntityId> to;
    std::vector<Entity> all{sheet};
    for (EntityId m : d.listPending()) {
      const auto e = d.getPending(m);
      const auto owner = e ? e->props.find("owner") : decltype(e->props.end()){};
      if (e && owner != e->props.end() && std::get<Ref>(owner->second).id == id) all.push_back(*e);
    }
    for (const Entity& e : all) to[e.id] = d.create(e.type);
    for (const Entity& e : all) {
      const EntityId copy = to.at(e.id);
      for (const auto& [k, v] : e.props) {
        doc::Value now = v;
        if (Ref* r = std::get_if<Ref>(&now); r && to.count(r->id)) r->id = to.at(r->id);
        if (doc::Anchors* as = std::get_if<doc::Anchors>(&now)) {
          for (auto& a : *as) {
            if (to.count(a.id)) a.id = to.at(a.id);
          }
        }
        d.set(copy, k, std::move(now));
      }
      for (const auto& [k, x] : e.exprs) d.setExpression(copy, k, x);
      if (e.type == "view") d.rename(copy, e.name);
    }
    d.rename(to.at(id), freeName(d, "sheet", sheet.name.empty() ? "Sheet" : sheet.name, to.at(id)));
    moveSheet(d, to.at(id), [&] {
      const auto sheets = sheetsOf(sceneOf(d));
      const auto it = std::find(sheets.begin(), sheets.end(), id);
      for (auto after = it + 1; after != sheets.end(); ++after) {
        if (*after != to.at(id)) return *after;
      }
      return doc::kNoEntity;
    }());
    return to.at(id);
  });
}

void moveSheet(Document& d, EntityId id, EntityId before) {
  inTransaction(d, "Reorder sheets", [&] {
    need(d, id, "sheet");
    if (before) need(d, before, "sheet");
    if (before == id) return 0;
    auto sheets = sheetsOf(sceneOf(d));
    sheets.erase(std::find(sheets.begin(), sheets.end(), id));
    sheets.insert(before ? std::find(sheets.begin(), sheets.end(), before) : sheets.end(), id);
    for (size_t k = 0; k < sheets.size(); ++k) d.set(sheets[k], "order", double(k + 1));
    return 0;
  });
}

}  // namespace aiocad::sheet
