// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/pdf.h"

#include <miniz.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>

#include "document/geometry.h"
#include "document/schema.h"
#include "document/sheets.h"
#include "draw2d/dimension.h"
#include "draw2d/drawing.h"
#include "draw2d/linetypes.h"
#include "error.h"
#include "io/atomic_file.h"
#include "plan/drawing.h"
#include "plan/plan.h"
#include "plan/to_drawing.h"
#include "sheet/drawing.h"

namespace aiocad::io {

namespace {

using geom2d::Box2;
using geom2d::Vec2;
using Path = std::vector<Vec2>;

constexpr double kMinWidth = 0.13;      // mm: no hairlines (readers disagree on them)
constexpr double kMinDashRepeat = 3.0;  // mm on paper: finer patterns are scaled up to this
constexpr double kStripHeight = 20, kTableWidth = 80, kAreaPad = 4;

// ---- the page: paths in paper mm (y up)
struct PagePath {
  std::vector<Path> pieces;  // polylines to stroke, or rings to fill (even-odd)
  bool fill = false;
  uint32_t rgb = 0;  // 0xRRGGBB
  double width = 0.25;
  std::vector<double> dash;  // on, off, ... (mm)
  bool clipped = false;      // inside the drawing area
};
// Under all paths, inside the drawing area.
struct PagePicture {
  media::PicturePtr picture;
  double opacity = 1;
  Vec2 at, along, up;  // its lower left corner, and its bottom and left edges
  Path outline;        // what shows of it
};
struct Page {
  doc::EntityId sheet = 0;
  std::string name;
  PdfLayout layout;
  std::vector<PagePath> paths;
  std::vector<PagePicture> pictures;
};

double luminance(uint32_t rgb) {
  return (0.2126 * ((rgb >> 16) & 0xFF) + 0.7152 * ((rgb >> 8) & 0xFF) + 0.0722 * (rgb & 0xFF)) / 255;
}
// A translucent colour as it shows on white paper.
uint32_t overWhite(uint32_t rgba) {
  const double a = double(rgba & 0xFF) / 255;
  uint32_t out = 0;
  for (int shift : {24, 16, 8}) {
    const double c = double((rgba >> shift) & 0xFF);
    out |= uint32_t(std::lround(c * a + 255 * (1 - a))) << (shift - 8);
  }
  return out;
}
uint32_t grey(double l) {
  const uint32_t g = uint32_t(std::lround(std::clamp(l, 0.0, 1.0) * 255));
  return (g << 16) | (g << 8) | g;
}

const doc::Entity* findEntity(const std::vector<doc::Entity>& all, doc::EntityId id) {
  for (const auto& e : all) {
    if (e.id == id) return &e;
  }
  return nullptr;
}
template <class T>
const T* prop(const doc::Entity* e, const char* k) {
  if (!e) return nullptr;
  auto it = e->props.find(k);
  return it == e->props.end() ? nullptr : std::get_if<T>(&it->second);
}

draw2d::Marks text(const std::string& s, Vec2 at, double h, const char* halign, const char* valign,
                                 double tol = 0.02) {
  doc::Entity t;
  t.type = "text";
  t.props["position"] = doc::Point{at.x, at.y};
  t.props["height"] = h;
  t.props["rotation"] = 0.0;
  t.props["text"] = s;
  t.props["multiline"] = false;
  t.props["halign"] = std::string(halign);
  t.props["valign"] = std::string(valign);
  t.props["font"] = std::string("standard");
  t.props["width"] = 0.0;
  return draw2d::textMarks(t, tol);
}

// The drawing: model-space entities on visible layers, construction geometry left out.
struct Drawing {
  std::vector<draw2d::Item> items;  // on layers that show
  Box2 extents;
  double ltscale = 1;
  bool plan = false;
  double north = 90;
  std::string units = "mm";
  plan::Schedule schedule;
};

std::vector<draw2d::Item> drawItems(const std::vector<doc::Entity>& all, double tol, double ltscale) {
  draw2d::Scene scene;
  for (const auto& e : all) scene.put(e);
  std::map<doc::EntityId, bool> visible;
  for (const auto& e : all) {
    if (e.type == "layer") {
      const bool* v = prop<bool>(&e, "visible");
      visible[e.id] = !v || *v;
    }
  }
  draw2d::DrawOptions opt;
  opt.tolerance = tol;
  opt.pointSize = tol * 40;
  opt.ltscale = ltscale;
  std::vector<draw2d::Item> out;
  const uint8_t construction = draw2d::constructionLineType();
  for (const auto& e : all) {
    const doc::TypeSpec* t = doc::findType(e.type);
    if (!t || !t->drawable2d) continue;
    const doc::Ref* owner = prop<doc::Ref>(&e, "owner");
    if (owner && owner->id != doc::kNoEntity) continue;
    draw2d::Item item = draw2d::draw(scene, e, opt);
    std::erase_if(item.parts, [&](const draw2d::Part& p) {
      auto v = visible.find(p.layer);
      return (v != visible.end() && !v->second) || p.style.lineType == construction;
    });
    std::erase_if(item.pictures, [&](const draw2d::Placed& p) {
      const auto v = visible.find(p.layer);
      return v != visible.end() && !v->second;
    });
    if (!item.parts.empty() || !item.pictures.empty()) out.push_back(std::move(item));
  }
  return out;
}

Box2 extentsOf(const std::vector<draw2d::Item>& items) {
  Box2 b;
  for (const auto& it : items) {
    for (const auto& p : it.parts) {
      for (const auto& s : p.strokes) {
        for (Vec2 v : s) b.add(v);
      }
      for (const auto& f : p.fills) {
        for (const auto& r : f) {
          for (Vec2 v : r) b.add(v);
        }
      }
    }
  }
  return b;
}

// The document's entities to plot (a plan as its drawing), and what the sheet needs to know.
std::vector<doc::Entity> plotted(const doc::Document& d, doc::EntityId floor, Drawing& dr) {
  if (floor) {
    if (const auto l = d.get(floor); !l || l->type != "level") throw Error(ErrorKind::NotFound, "no floor #" + std::to_string(floor));
  }
  std::vector<doc::Entity> all = d.snapshot();
  const doc::Entity* docEnt = findEntity(all, doc::kDocumentEntity);
  if (const double* lt = prop<double>(docEnt, "ltscale"); lt && *lt > 0) dr.ltscale = *lt;
  if (const double* n = prop<double>(docEnt, "north_angle")) dr.north = *n;
  if (const std::string* u = prop<std::string>(docEnt, "units")) dr.units = *u;
  if (plan::hasPlanObjects(all)) {
    dr.plan = true;
    const plan::Input in = plan::inputFrom(all, floor);
    if (!in.walls.empty()) {
      dr.schedule = plan::schedule(plan::build(in));
      for (auto& r : dr.schedule.rows) {
        for (const auto& room : in.rooms) {
          if (room.id == r.room && r.room != 0) r.name = room.name;
        }
      }
    }
    return plan::asDrawing(std::move(all), d.nextId(), floor).document->snapshot();
  }
  return all;
}

PdfLayout layoutFor(const PdfOptions& o, const Box2& extents, bool table) {
  PdfLayout l;
  double w = 0, h = 0;
  if (!paperSize(o.paper, &w, &h)) throw Error(ErrorKind::InvalidArgument, "unknown paper size '" + o.paper + "'");
  if (o.landscape) std::swap(w, h);
  l.width = w;
  l.height = h;
  if (!(o.margin >= 0) || o.margin > std::min(w, h) / 2 - 30) {
    throw Error(ErrorKind::InvalidArgument, "the margin leaves no room on the paper");
  }
  if (!(o.scale == 0 || (o.scale >= 1 && o.scale <= 100000))) {
    throw Error(ErrorKind::InvalidArgument, "the scale must be from 1:1 to 1:100000, or 0 to fit");
  }
  l.frame = {{o.margin, o.margin}, {w - o.margin, h - o.margin}};
  l.strip = {l.frame.min, {l.frame.max.x, l.frame.min.y + kStripHeight}};
  double right = l.frame.max.x;
  if (table && l.frame.max.x - l.frame.min.x > 2.5 * kTableWidth) {
    l.table = {{l.frame.max.x - kTableWidth, l.strip.max.y}, l.frame.max};
    right = l.table.min.x;
  }
  l.area = Box2{{l.frame.min.x, l.strip.max.y}, {right, l.frame.max.y}}.inflated(-kAreaPad);
  const Box2 m = o.window && !o.window->empty() ? *o.window : extents;
  l.empty = m.empty();
  const double aw = l.area.max.x - l.area.min.x, ah = l.area.max.y - l.area.min.y;
  if (o.scale > 0) {
    l.scale = o.scale;
  } else if (!m.empty()) {
    l.scale = std::max({(m.max.x - m.min.x) / aw, (m.max.y - m.min.y) / ah, 1e-9});
  }
  if (m.empty()) {
    l.model = {};
    return l;
  }
  // The model area the drawing area shows, placed as asked.
  const Vec2 size{aw * l.scale, ah * l.scale};
  Vec2 lo;
  if (o.centre) {
    lo = (m.min + m.max) / 2 - size / 2;
  } else {
    lo = m.min;
  }
  l.model = {lo, lo + size};
  l.clip = l.area;
  if (o.clip && o.window) {
    const Vec2 a = l.area.min + (m.min - lo) / l.scale, b = l.area.min + (m.max - lo) / l.scale;
    l.clip = {{std::max(a.x, l.area.min.x), std::max(a.y, l.area.min.y)},
              {std::min(b.x, l.area.max.x), std::min(b.y, l.area.max.y)}};
  }
  return l;
}

struct Mapper {
  PdfLayout l;
  Vec2 operator()(Vec2 m) const {
    return l.area.min + (m - l.model.min) / l.scale;
  }
};

// The pattern times k, in mm on paper; one that repeats in less than `least` is made longer.
std::vector<double> dashOf(uint8_t lineType, double k, double least) {
  const auto& types = draw2d::lineTypes();
  if (lineType >= types.size() || types[lineType].pattern.empty()) return {};
  const auto& pat = types[lineType].pattern;
  double total = types[lineType].length();
  if (total <= 0) return {};
  k = std::max(k, least / total);
  std::vector<double> out;  // alternating on, off
  for (float x : pat) {
    const bool on = x >= 0;
    const double len = std::abs(double(x)) * k;
    if ((out.size() % 2 == 0) == on) {
      out.push_back(len);
    } else if (!out.empty()) {
      out.back() += len;
    } else {
      out.push_back(0);
      out.push_back(len);
    }
  }
  if (out.size() % 2) out.push_back(0);
  return out;
}

// Light lines (made for a dark screen) print black.
uint32_t lineColour(uint32_t rgba, bool monochrome) {
  const uint32_t c = rgba >> 8;
  return monochrome || luminance(c) > 0.8 ? 0 : c;
}

// One entity's lines and areas; `map` takes a point to the paper.
template <class Map>
void addItem(Page& pg, const doc::Document& d, const draw2d::Item& item, bool monochrome, bool clipped, double dashScale,
             double leastRepeat, const Map& map) {
  for (const auto& p : item.pictures) {
    PagePicture out{d.picture(p.media), p.opacity, map(p.at), {}, {}, {}};
    if (!out.picture) continue;
    out.along = map(p.at + p.along) - out.at;
    out.up = map(p.at + p.up) - out.at;
    for (Vec2 v : p.outline) out.outline.push_back(map(v));
    pg.pictures.push_back(std::move(out));
  }
  for (const auto& part : item.parts) {
    if (part.frame) continue;
    if (!part.fills.empty()) {
      PagePath fp;
      fp.fill = true;
      fp.clipped = clipped;
      const uint32_t c = overWhite(part.style.rgba);
      fp.rgb = monochrome ? grey(std::min(luminance(c), 0.92)) : c;
      if (part.wide) fp.rgb = lineColour(part.style.rgba, monochrome);
      for (const auto& poly : part.fills) {
        for (const auto& ring : poly) {
          Path p;
          for (Vec2 v : ring) p.push_back(map(v));
          fp.pieces.push_back(std::move(p));
        }
      }
      pg.paths.push_back(std::move(fp));
    }
    // The dashes of a wide line are areas already.
    if (!part.strokes.empty() && !(part.wide && part.style.lineType != 0)) {
      PagePath sp;
      sp.clipped = clipped;
      sp.rgb = lineColour(part.style.rgba, monochrome);
      sp.width = std::max(kMinWidth, double(part.style.weight));
      sp.dash = dashOf(part.style.lineType, dashScale, leastRepeat);
      for (const auto& s : part.strokes) {
        Path p;
        for (Vec2 v : s) p.push_back(map(v));
        sp.pieces.push_back(std::move(p));
      }
      pg.paths.push_back(std::move(sp));
    }
  }
}

void addDrawing(Page& pg, const doc::Document& d, const Drawing& dr, const PdfOptions& o) {
  const Mapper map{pg.layout};
  for (const auto& item : dr.items) {
    addItem(pg, d, item, o.monochrome, true, dr.ltscale / pg.layout.scale, kMinDashRepeat, map);
  }
}

// A round length for the scale bar: 20-50 mm on paper.
double barLength(double scale) {
  const double want = 40 * scale;
  const double p = std::pow(10.0, std::floor(std::log10(want)));
  double best = p;
  for (double m : {1.0, 2.0, 5.0, 10.0}) {
    if (std::abs(m * p - want) < std::abs(best - want)) best = m * p;
  }
  return best;
}

std::string scaleText(double s) {
  char buf[64];
  if (std::abs(s - std::round(s)) < 1e-6) {
    std::snprintf(buf, sizeof buf, "1:%.0f", s);
  } else {
    std::snprintf(buf, sizeof buf, "1:%.1f", s);
  }
  return buf;
}

void addSheet(Page& pg, const Drawing& dr, const PdfOptions& o) {
  const PdfLayout& l = pg.layout;
  PagePath frame;
  frame.width = 0.5;
  auto box = [](const Box2& b) { return Path{b.min, {b.max.x, b.min.y}, b.max, {b.min.x, b.max.y}, b.min}; };
  frame.pieces.push_back(box(l.frame));
  frame.pieces.push_back({{l.strip.min.x, l.strip.max.y}, {l.strip.max.x, l.strip.max.y}});
  if (!l.table.empty()) frame.pieces.push_back({l.table.min, {l.table.min.x, l.table.max.y}});
  pg.paths.push_back(std::move(frame));

  PagePath lines;  // cell dividers and text
  lines.width = 0.25;
  PagePath fills;
  fills.fill = true;
  auto addText = [&](const std::string& s, Vec2 at, double h, const char* ha, const char* va) {
    draw2d::Marks marks = text(s, at, h, ha, va);
    for (auto& k : marks.strokes) lines.pieces.push_back(std::move(k));
    for (auto& f : marks.fills) {
      for (auto& r : f) fills.pieces.push_back(std::move(r));
    }
  };
  const double y0 = l.strip.min.y, y1 = l.strip.max.y, ym = (y0 + y1) / 2;
  // Cells from the right: AIO-CAD, north (plans), date, scale; the title takes the rest.
  double x = l.strip.max.x;
  auto cell = [&](double w) {
    x -= w;
    lines.pieces.push_back({{x, y0}, {x, y1}});
    return Box2{{x, y0}, {x + w, y1}};
  };
  const Box2 brand = cell(28);
  addText("AIO-CAD", (brand.min + brand.max) / 2, 3, "center", "middle");
  if (dr.plan) {
    const Box2 nc = cell(20);
    const Vec2 c = (nc.min + nc.max) / 2;
    const double r = 7;
    const Vec2 d = geom2d::polar(dr.north * doc::kDegToRad), q = geom2d::perp(d);
    Path circle;
    for (int i = 0; i <= 48; ++i) circle.push_back(c + geom2d::polar(i * 2 * std::numbers::pi / 48) * (r * 0.75));
    lines.pieces.push_back(std::move(circle));
    const Vec2 tip = c + d * (r * 0.7), left = c - d * (r * 0.5) + q * (r * 0.35), right = c - d * (r * 0.5) - q * (r * 0.35),
               notch = c - d * (r * 0.25);
    lines.pieces.push_back({tip, left, notch, right, tip});
    fills.pieces.push_back({tip, notch, right});
    addText("N", tip + d * 1.6, 2, "center", "middle");
  }
  if (!o.date.empty()) {
    const Box2 dc = cell(32);
    addText(o.date, (dc.min + dc.max) / 2, 2.5, "center", "middle");
  }
  const Box2 sc = cell(62);
  addText("SCALE " + scaleText(l.scale), {sc.min.x + 4, ym + 2.5}, 2.5, "left", "bottom");
  {
    // The scale bar: four alternate blocks, labelled 0 and its length.
    const double len = barLength(l.scale), w = len / l.scale;
    const Vec2 a{sc.min.x + 4, ym - 5};
    for (int i = 0; i < 4; ++i) {
      const Box2 b{{a.x + w * i / 4, a.y}, {a.x + w * (i + 1) / 4, a.y + 1.5}};
      lines.pieces.push_back(box(b));
      if (i % 2 == 0) fills.pieces.push_back(box(b));
    }
    addText("0", {a.x, a.y - 1}, 1.8, "center", "top");
    std::string units = dr.units;
    std::string label = draw2d::formatLength(len, units, 2);
    if (units == "mm" && len >= 1000) {
      char buf[32];
      std::snprintf(buf, sizeof buf, "%g m", len / 1000);
      label = buf;
    } else if (units == "mm" || units == "cm" || units == "m") {
      label += " " + units;
    }
    addText(label, {a.x + w, a.y - 1}, 1.8, "center", "top");
  }
  const std::string title = o.title.empty() ? std::string("Untitled") : o.title;
  addText(title, {l.strip.min.x + 4, ym}, 5, "left", "middle");

  // The room schedule: name, carpet and built-up areas, and the totals.
  if (!l.table.empty() && !dr.schedule.rows.empty()) {
    const double tx = l.table.min.x, tw = l.table.max.x - tx, rh = 6;
    double y = l.table.max.y - 4;
    addText("ROOM SCHEDULE", {tx + 4, y}, 3, "left", "top");
    y -= 8;
    const double c1 = tx + 4, c2 = tx + tw - 30, c3 = tx + tw - 4;
    auto row = [&](const std::string& a, const std::string& b, const std::string& c, double h) {
      addText(a, {c1, y - rh / 2}, h, "left", "middle");
      addText(b, {c2, y - rh / 2}, h, "right", "middle");
      addText(c, {c3, y - rh / 2}, h, "right", "middle");
      y -= rh;
      lines.pieces.push_back({{tx + 2, y}, {tx + tw - 2, y}});
    };
    lines.pieces.push_back({{tx + 2, y}, {tx + tw - 2, y}});
    row("Room", "Carpet", "Built-up", 2.2);
    for (const auto& r : dr.schedule.rows) {
      if (y - rh < l.table.min.y + rh * 2) {
        row("...", "", "", 2.2);
        break;
      }
      std::string name = r.name.empty() ? std::string("Space") : r.name;
      if (name.size() > 18) name = name.substr(0, 17) + ".";
      row(name, plan::formatArea(r.carpetArea, dr.units), plan::formatArea(r.builtUpArea, dr.units), 2.2);
    }
    row("Total", plan::formatArea(dr.schedule.carpetArea, dr.units), plan::formatArea(dr.schedule.builtUpArea, dr.units),
        2.2);
    addText("Floor built-up " + plan::formatArea(dr.schedule.floorBuiltUpArea, dr.units), {c1, y - 4}, 2.2, "left",
            "middle");
  }
  pg.paths.push_back(std::move(fills));
  pg.paths.push_back(std::move(lines));
}

Page buildPage(const doc::Document& d, const PdfOptions& o) {
  Drawing dr;
  const std::vector<doc::Entity> all = plotted(d, o.floor, dr);
  // A coarse pass for the extents and the scale, then the tolerance for 0.01 mm on paper.
  std::vector<draw2d::Item> coarse = drawItems(all, 1.0, dr.ltscale);
  const Box2 ext = extentsOf(coarse);
  const bool table = o.schedule && !dr.schedule.rows.empty();
  Page pg;
  pg.layout = layoutFor(o, ext, table);
  if (!pg.layout.empty) {
    const double tol = std::max(0.01 * pg.layout.scale, 1e-4);
    dr.items = tol == 1.0 ? std::move(coarse) : drawItems(all, tol, dr.ltscale);
    addDrawing(pg, d, dr, o);
  }
  addSheet(pg, dr, o);
  return pg;
}

std::vector<Page> buildSheets(const doc::Document& d, const sheet::PartViewsPtr& parts, const PdfSheetOptions& o) {
  draw2d::Scene scene;
  for (const auto& e : d.snapshot()) scene.put(e);
  sheet::Options opt;
  opt.tolerance = 0.005;
  opt.parts = parts;
  const doc::Entity* document = scene.find(doc::kDocumentEntity);
  opt.texts["document"] = document ? document->name : "";
  sheet::Drawer drawer;
  std::vector<Page> out;
  for (const doc::EntityId id : o.sheets.empty() ? sheet::sheetsOf(scene) : o.sheets) {
    const doc::Entity* e = scene.find(id);
    if (!e || e->type != "sheet") throw Error(ErrorKind::NotFound, "no sheet #" + std::to_string(id));
    Page& pg = out.emplace_back();
    pg.sheet = id;
    pg.name = e->name;
    const Vec2 size = doc::sheetSize(*e);
    pg.layout.width = size.x;
    pg.layout.height = size.y;
    pg.layout.area = pg.layout.clip = {{0, 0}, size};
    pg.layout.empty = false;
    for (const auto& shown : drawer.draw(scene, id, opt)) {
      addItem(pg, d, shown->item, o.monochrome, false, sheet::kPatternScale, 0, [](Vec2 p) { return p; });
    }
  }
  if (out.empty()) throw Error(ErrorKind::InvalidArgument, "there are no sheets to print");
  return out;
}

// ---- PDF
std::string num(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.3f", std::abs(v) < 5e-4 ? 0.0 : v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}
std::string colour(uint32_t rgb) {
  return num(((rgb >> 16) & 0xFF) / 255.0) + " " + num(((rgb >> 8) & 0xFF) / 255.0) + " " + num((rgb & 0xFF) / 255.0);
}
// A PDF text string: UTF-16BE with a byte-order mark, in hex.
std::string pdfString(const std::string& utf8) {
  std::string out = "<FEFF";
  char buf[8];
  for (size_t i = 0; i < utf8.size();) {
    uint32_t c = static_cast<unsigned char>(utf8[i]);
    int n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
    c = n == 0 ? c : n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
    ++i;
    for (int k = 0; k < n && i < utf8.size(); ++k, ++i) c = (c << 6) | (static_cast<unsigned char>(utf8[i]) & 0x3F);
    if (c > 0x10FFFF) c = 0xFFFD;
    if (c >= 0x10000) {
      c -= 0x10000;
      std::snprintf(buf, sizeof buf, "%04X", 0xD800 + (c >> 10));
      out += buf;
      c = 0xDC00 + (c & 0x3FF);
    }
    std::snprintf(buf, sizeof buf, "%04X", c);
    out += buf;
  }
  return out + ">";
}

// A picture as the file holds it.
struct Drawable {
  size_t object = 0;  // 0: none, it is damaged
  int turn = 1;       // as stored there
};

std::string contents(const Page& pg, const std::vector<Drawable>& images) {
  std::string s;
  s.reserve(1 << 16);
  s += "2.834645669 0 0 2.834645669 0 0 cm 1 J 1 j\n";
  auto emit = [&](const PagePath& p) {
    if (p.pieces.empty()) return;
    if (p.fill) {
      s += colour(p.rgb) + " rg\n";
    } else {
      s += colour(p.rgb) + " RG " + num(p.width) + " w [";
      for (size_t i = 0; i < p.dash.size(); ++i) s += (i ? " " : "") + num(p.dash[i]);
      s += "] 0 d\n";
    }
    for (const Path& piece : p.pieces) {
      if (piece.empty()) continue;
      s += num(piece[0].x) + " " + num(piece[0].y) + " m";
      if (piece.size() == 1) s += " " + num(piece[0].x) + " " + num(piece[0].y) + " l";  // a dot
      for (size_t i = 1; i < piece.size(); ++i) s += " " + num(piece[i].x) + " " + num(piece[i].y) + " l";
      s += p.fill ? " h\n" : "\n";
    }
    s += p.fill ? "f*\n" : "S\n";
  };
  const Box2& a = pg.layout.empty ? pg.layout.area : pg.layout.clip;
  s += "q " + num(a.min.x) + " " + num(a.min.y) + " " + num(a.max.x - a.min.x) + " " + num(a.max.y - a.min.y) +
       " re W n\n";
  for (size_t i = 0; i < pg.pictures.size(); ++i) {
    const PagePicture& p = pg.pictures[i];
    if (!images[i].object) continue;  // damaged
    s += "q";
    for (size_t k = 0; k < p.outline.size(); ++k) s += " " + num(p.outline[k].x) + " " + num(p.outline[k].y) + (k ? " l" : " m");
    // The matrix takes the unit square, the stored picture's lower left corner at 0, to the page.
    const auto place = [&](double x, double y) {
      const media::Spot u = media::seenAt(images[i].turn, {x, 1 - y});
      return p.at + p.along * u.x + p.up * (1 - u.y);
    };
    const Vec2 o = place(0, 0), u = place(1, 0) - o, v = place(0, 1) - o;
    s += " h W n /G" + std::to_string(i) + " gs " + num(u.x) + " " + num(u.y) + " " + num(v.x) + " " + num(v.y) + " " + num(o.x) + " " +
         num(o.y) + " cm /I" + std::to_string(images[i].object) + " Do Q\n";
  }
  for (const auto& p : pg.paths) {
    if (p.clipped) emit(p);
  }
  s += "Q\n";
  for (const auto& p : pg.paths) {
    if (!p.clipped) emit(p);
  }
  return s;
}

std::string deflated(const std::string& content) {
  mz_ulong zlen = mz_compressBound(mz_ulong(content.size()));
  std::string z(zlen, '\0');
  if (mz_compress2(reinterpret_cast<unsigned char*>(z.data()), &zlen,
                   reinterpret_cast<const unsigned char*>(content.data()), mz_ulong(content.size()),
                   MZ_BEST_COMPRESSION) != MZ_OK) {
    throw Error(ErrorKind::Internal, "PDF: compression failed");
  }
  z.resize(zlen);
  return z;
}

// Rows of samples, compressed: each row as it is, or as what changes from the one to its left or
// above, whichever is smaller (PNG's filters).
std::string imageData(const std::vector<uint8_t>& px, int w, int h, int n) {
  const size_t row = size_t(w) * size_t(n);
  std::string all;
  all.reserve((row + 1) * size_t(h));
  std::string best, next(row, '\0');
  for (int y = 0; y < h; ++y) {
    const uint8_t* here = px.data() + size_t(y) * row;
    const uint8_t* above = y ? here - row : nullptr;
    uint64_t least = ~uint64_t(0);
    char filter = 0;
    for (const char f : {0, 1, 2}) {
      uint64_t sum = 0;
      for (size_t i = 0; i < row; ++i) {
        const uint8_t before = f == 1 ? (i >= size_t(n) ? here[i - size_t(n)] : 0) : f == 2 && above ? above[i] : 0;
        const auto v = uint8_t(here[i] - before);
        next[i] = char(v);
        sum += v < 128 ? v : 256 - v;
      }
      if (sum < least) least = sum, filter = f, best = next;
    }
    all += filter;
    all += best;
  }
  return deflated(all);
}

// A picture's objects, the first being the picture: a photo as it is where possible, else its
// samples. `most`: pixels along its longer side beyond which paper shows no more. `next`: the
// number of the object after the first.
std::vector<std::string> imageObjects(const media::Picture& p, bool monochrome, int most, size_t next, int* turn) {
  const auto size = [](int w, int h) { return " /Width " + std::to_string(w) + " /Height " + std::to_string(h) + " /BitsPerComponent 8"; };
  const std::string kind = "<< /Type /XObject /Subtype /Image";
  if (p.jpeg && (p.components == 1 || (p.components == 3 && !monochrome))) {
    *turn = p.turn;
    const bool swapped = p.turn >= 5;
    return {kind + size(swapped ? p.height : p.width, swapped ? p.width : p.height) +
            (p.components == 1 ? " /ColorSpace /DeviceGray" : " /ColorSpace /DeviceRGB") + " /Filter /DCTDecode /Length " +
            std::to_string(p.bytes.size()) + " >>\nstream\n" + std::string(p.bytes.begin(), p.bytes.end()) + "\nendstream"};
  }
  *turn = 1;
  const media::Pixels px = media::decode(p, most);
  bool greys = true, opaque = true;
  for (size_t i = 0; i < px.rgba.size(); i += 4) {
    greys = greys && px.rgba[i] == px.rgba[i + 1] && px.rgba[i] == px.rgba[i + 2];
    opaque = opaque && px.rgba[i + 3] == 255;
  }
  const int n = greys || monochrome ? 1 : 3;
  std::vector<uint8_t> colour, mask;
  colour.reserve(px.rgba.size() / 4 * size_t(n));
  for (size_t i = 0; i < px.rgba.size(); i += 4) {
    const uint8_t* c = &px.rgba[i];
    if (n == 3) {
      colour.insert(colour.end(), c, c + 3);
    } else {
      colour.push_back(greys ? c[0] : uint8_t((c[0] * 299 + c[1] * 587 + c[2] * 114 + 500) / 1000));
    }
    if (!opaque) mask.push_back(c[3]);
  }
  const auto object = [&](const std::vector<uint8_t>& samples, int k, const std::string& more) {
    const std::string z = imageData(samples, px.width, px.height, k);
    return kind + size(px.width, px.height) + (k == 1 ? " /ColorSpace /DeviceGray" : " /ColorSpace /DeviceRGB") + more +
           " /Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors " + std::to_string(k) + " /Columns " + std::to_string(px.width) +
           " >> /Length " + std::to_string(z.size()) + " >>\nstream\n" + z + "\nendstream";
  };
  std::vector<std::string> out{object(colour, n, opaque ? "" : " /SMask " + std::to_string(next) + " 0 R")};
  if (!opaque) out.push_back(object(mask, 1, ""));
  return out;
}

// Objects: 1 the catalogue, 2 the pages, 3 the title; then a page and what is on it, for each; then
// the outline with the pages' names, if there are several; then the pictures, each once.
std::vector<uint8_t> writePdf(const std::vector<Page>& pages, const std::string& title, bool monochrome) {
  std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
  std::vector<size_t> offsets;
  auto obj = [&](const std::string& body) {
    offsets.push_back(out.size());
    out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
  };
  const auto ref = [](size_t n) { return std::to_string(n) + " 0 R"; };
  const double pt = 72 / 25.4;
  const size_t count = pages.size(), first = 4, outline = first + 2 * count;
  const bool named = count > 1;
  obj("<< /Type /Catalog /Pages 2 0 R" + (named ? " /Outlines " + ref(outline) + " /PageMode /UseOutlines" : "") + " >>");
  std::string kids;
  for (size_t i = 0; i < count; ++i) kids += (i ? " " : "") + ref(first + 2 * i);
  obj("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(count) + " >>");
  obj("<< /Title " + pdfString(title.empty() ? std::string("Untitled") : title) + " /Producer " + pdfString("AIO-CAD") +
      " /Creator " + pdfString("AIO-CAD") + " >>");
  std::map<std::string, double> longest;  // of its copies, mm on paper
  for (const Page& pg : pages) {
    for (const PagePicture& p : pg.pictures) {
      double& mm = longest[p.picture->id];
      mm = std::max({mm, geom2d::norm(p.along), geom2d::norm(p.up)});
    }
  }
  std::vector<std::string> images;
  std::map<std::string, Drawable> drawable;
  for (const Page& pg : pages) {
    for (const PagePicture& p : pg.pictures) {
      if (drawable.count(p.picture->id)) continue;
      Drawable& d = drawable[p.picture->id];
      const size_t object = outline + (named ? 1 + count : 0) + images.size();
      try {
        // At least 300 pixels per inch are kept: whole numbers of pixels are joined.
        const int most = int(std::clamp(longest.at(p.picture->id) / 25.4 * 600, 256.0, 65500.0));
        for (std::string& o : imageObjects(*p.picture, monochrome, most, object + 1, &d.turn)) images.push_back(std::move(o));
        d.object = object;
      } catch (const Error&) {  // damaged: left out, as on the screen
      }
    }
  }
  for (size_t i = 0; i < count; ++i) {
    const Page& pg = pages[i];
    std::vector<Drawable> shown;
    std::map<size_t, std::string> used;
    std::string fades;
    for (const PagePicture& p : pg.pictures) {
      shown.push_back(drawable.at(p.picture->id));
      fades += " /G" + std::to_string(shown.size() - 1) + " << /ca " + num(p.opacity) + " >>";
      if (const size_t o = shown.back().object) used[o] = " /I" + std::to_string(o) + " " + ref(o);
    }
    std::string resources;
    if (!used.empty()) {
      resources = " /ExtGState <<" + fades + " >> /XObject <<";
      for (const auto& [_, name] : used) resources += name;
      resources += " >>";
    }
    obj("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num(pg.layout.width * pt) + " " + num(pg.layout.height * pt) +
        "] /Resources <<" + resources + " >> /Contents " + ref(first + 2 * i + 1) + " >>");
    const std::string z = deflated(contents(pg, shown));
    obj("<< /Length " + std::to_string(z.size()) + " /Filter /FlateDecode >>\nstream\n" + z + "\nendstream");
  }
  if (named) {
    obj("<< /Type /Outlines /First " + ref(outline + 1) + " /Last " + ref(outline + count) + " /Count " +
        std::to_string(count) + " >>");
    for (size_t i = 0; i < count; ++i) {
      obj("<< /Title " + pdfString(pages[i].name) + " /Parent " + ref(outline) + " /Dest [" + ref(first + 2 * i) + " /Fit]" +
          (i ? " /Prev " + ref(outline + i) : "") + (i + 1 < count ? " /Next " + ref(outline + i + 2) : "") + " >>");
    }
  }
  for (const std::string& o : images) obj(o);
  const size_t xref = out.size();
  out += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
  char buf[32];
  for (size_t off : offsets) {
    std::snprintf(buf, sizeof buf, "%010zu 00000 n \n", off);
    out += buf;
  }
  out += "trailer\n<< /Size " + std::to_string(offsets.size() + 1) + " /Root 1 0 R /Info 3 0 R >>\nstartxref\n" +
         std::to_string(xref) + "\n%%EOF\n";
  return {out.begin(), out.end()};
}

// ---- the preview raster (y down)
class Raster {
 public:
  Raster(int w, int h, double pxPerMm, double pageH) : w_(w), h_(h), k_(pxPerMm), pageH_(pageH), px_(size_t(w) * h * 3, 1.0f) {}
  Vec2 at(Vec2 p) const { return {p.x * k_, (pageH_ - p.y) * k_}; }
  void line(Vec2 a, Vec2 b, double halfWidth, const float* c, const Box2* clip) {
    const Vec2 d = b - a;
    const double len2 = geom2d::dot(d, d);
    const int x0 = std::max(0, int(std::floor(std::min(a.x, b.x) - halfWidth - 1)));
    const int x1 = std::min(w_ - 1, int(std::ceil(std::max(a.x, b.x) + halfWidth + 1)));
    const int y0 = std::max(0, int(std::floor(std::min(a.y, b.y) - halfWidth - 1)));
    const int y1 = std::min(h_ - 1, int(std::ceil(std::max(a.y, b.y) + halfWidth + 1)));
    if (double(x1 - x0) * double(y1 - y0) > 4e6) return;  // a giant segment: off the preview anyway
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const Vec2 p{x + 0.5, y + 0.5};
        if (clip && !inside(*clip, p)) continue;
        const double s = len2 > 0 ? std::clamp(geom2d::dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
        const double alpha = std::clamp(halfWidth + 0.5 - geom2d::dist(p, a + d * s), 0.0, 1.0);
        if (alpha > 0) plot(x, y, alpha, c);
      }
    }
  }
  // Even-odd fill of rings (pixel centres).
  void fill(const std::vector<Path>& rings, const float* c, const Box2* clip) {
    Box2 b;
    for (const auto& r : rings) {
      for (Vec2 v : r) b.add(v);
    }
    if (b.empty()) return;
    const int y0 = std::max(0, int(std::floor(b.min.y))), y1 = std::min(h_ - 1, int(std::ceil(b.max.y)));
    std::vector<double> xs;
    for (int y = y0; y <= y1; ++y) {
      const double cy = y + 0.5;
      xs.clear();
      for (const auto& r : rings) {
        for (size_t i = 0, n = r.size(); i < n; ++i) {
          const Vec2 p = r[i], q = r[(i + 1) % n];
          if ((p.y <= cy) != (q.y <= cy)) xs.push_back(p.x + (cy - p.y) / (q.y - p.y) * (q.x - p.x));
        }
      }
      std::sort(xs.begin(), xs.end());
      for (size_t i = 0; i + 1 < xs.size(); i += 2) {
        const int xa = std::max(0, int(std::ceil(xs[i] - 0.5))), xb = std::min(w_ - 1, int(std::floor(xs[i + 1] - 0.5)));
        for (int x = xa; x <= xb; ++x) {
          if (!clip || inside(*clip, {x + 0.5, cy})) plot(x, y, 1, c);
        }
      }
    }
  }
  void picture(const media::Pixels& px, const PagePicture& p, bool monochrome, const Box2* clip) {
    const double det = geom2d::cross(p.along, p.up);
    if (det == 0) return;
    Box2 b;
    for (Vec2 v : p.outline) b.add(at(v));
    const int y0 = std::max(0, int(std::floor(b.min.y))), y1 = std::min(h_ - 1, int(std::ceil(b.max.y)));
    const int x0 = std::max(0, int(std::floor(b.min.x))), x1 = std::min(w_ - 1, int(std::ceil(b.max.x)));
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const Vec2 here{x + 0.5, y + 0.5}, mm{here.x / k_, pageH_ - here.y / k_};
        if (clip && !inside(*clip, here)) continue;
        bool within = false;
        for (size_t i = 0, n = p.outline.size(); i < n; ++i) {
          const Vec2 a = p.outline[i], c = p.outline[(i + 1) % n];
          if ((a.y <= mm.y) != (c.y <= mm.y) && mm.x < a.x + (mm.y - a.y) / (c.y - a.y) * (c.x - a.x)) within = !within;
        }
        if (!within) continue;
        const Vec2 d = mm - p.at;
        const int sx = std::clamp(int(geom2d::cross(d, p.up) / det * px.width), 0, px.width - 1);
        const int sy = std::clamp(int((1 - geom2d::cross(p.along, d) / det) * px.height), 0, px.height - 1);
        const uint8_t* s = &px.rgba[(size_t(sy) * size_t(px.width) + size_t(sx)) * 4];
        float c[3] = {float(s[0]) / 255, float(s[1]) / 255, float(s[2]) / 255};
        if (monochrome) c[0] = c[1] = c[2] = c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
        plot(x, y, p.opacity * s[3] / 255, c);
      }
    }
  }
  std::vector<uint8_t> png() const {
    std::vector<uint8_t> rgb(px_.size());
    for (size_t i = 0; i < px_.size(); ++i) rgb[i] = uint8_t(std::lround(std::clamp(px_[i], 0.0f, 1.0f) * 255));
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(rgb.data(), w_, h_, 3, &len, MZ_DEFAULT_LEVEL, MZ_FALSE);
    if (!png) throw Error(ErrorKind::Internal, "PDF preview: PNG encoding failed");
    std::vector<uint8_t> out(static_cast<uint8_t*>(png), static_cast<uint8_t*>(png) + len);
    mz_free(png);
    return out;
  }

 private:
  static bool inside(const Box2& b, Vec2 p) { return p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y; }
  void plot(int x, int y, double alpha, const float* c) {
    float* p = &px_[(size_t(y) * w_ + x) * 3];
    const float a = float(alpha);
    for (int k = 0; k < 3; ++k) p[k] = p[k] * (1 - a) + c[k] * a;
  }
  int w_, h_;
  double k_, pageH_;
  std::vector<float> px_;
};

// Splits a polyline into its dashes (mm on paper); a zero-length dash is a dot.
std::vector<Path> dashes(const Path& p, const std::vector<double>& dash) {
  if (dash.empty()) return {p};
  double total = 0;
  for (double x : dash) total += x;
  if (total <= 0) return {p};
  std::vector<Path> out;
  size_t k = 0;
  double left = dash[0];
  bool on = true;
  Path cur;
  if (on) cur.push_back(p.empty() ? Vec2{} : p[0]);
  for (size_t i = 0; i + 1 < p.size(); ++i) {
    Vec2 a = p[i];
    const Vec2 b = p[i + 1];
    double seg = geom2d::dist(a, b);
    while (seg > 1e-12) {
      const double step = std::min(seg, left);
      const Vec2 m = a + (b - a) * (step / seg);
      if (on) cur.push_back(m);
      a = m;
      seg -= step;
      left -= step;
      if (left <= 1e-12) {
        if (on) {
          out.push_back(std::move(cur));
          cur.clear();
        }
        k = (k + 1) % dash.size();
        left = dash[k];
        on = k % 2 == 0;
        if (on) cur.push_back(a);
        if (out.size() > 100000) return out;
      }
    }
  }
  if (on && !cur.empty()) out.push_back(std::move(cur));
  return out;
}

std::vector<uint8_t> rasterize(const Page& pg, int widthPx, bool monochrome) {
  const double k = widthPx / pg.layout.width;
  const int h = std::max(1, int(std::lround(pg.layout.height * k)));
  Raster r(widthPx, h, k, pg.layout.height);
  const Box2& a = pg.layout.empty ? pg.layout.area : pg.layout.clip;
  const Box2 clip{r.at({a.min.x, a.max.y}), r.at({a.max.x, a.min.y})};
  for (const PagePicture& p : pg.pictures) {
    try {
      const int most = int(std::clamp(2 * k * std::max(geom2d::norm(p.along), geom2d::norm(p.up)), 16.0, 65500.0));
      r.picture(media::decode(*p.picture, most), p, monochrome, &clip);
    } catch (const Error&) {  // damaged
    }
  }
  for (const auto& p : pg.paths) {
    const float c[3] = {((p.rgb >> 16) & 0xFF) / 255.0f, ((p.rgb >> 8) & 0xFF) / 255.0f, (p.rgb & 0xFF) / 255.0f};
    const Box2* cl = p.clipped ? &clip : nullptr;
    if (p.fill) {
      std::vector<Path> rings;
      for (const auto& piece : p.pieces) {
        Path q;
        for (Vec2 v : piece) q.push_back(r.at(v));
        rings.push_back(std::move(q));
      }
      r.fill(rings, c, cl);
      continue;
    }
    const double half = std::max(0.5, p.width * k / 2);
    for (const auto& piece : p.pieces) {
      for (const Path& d : dashes(piece, p.dash)) {
        if (d.size() == 1) r.line(r.at(d[0]), r.at(d[0]), half, c, cl);
        for (size_t i = 0; i + 1 < d.size(); ++i) r.line(r.at(d[i]), r.at(d[i + 1]), half, c, cl);
      }
    }
  }
  return r.png();
}

nlohmann::json boxJson(const Box2& b) {
  if (b.empty()) return nullptr;
  return {b.min.x, b.min.y, b.max.x, b.max.y};
}

}  // namespace

bool paperSize(const std::string& name, double* w, double* h) { return doc::paperSize(name, w, h); }

const std::vector<std::string>& paperNames() { return doc::paperNames(); }

PdfLayout pdfLayout(const doc::Document& d, const PdfOptions& o) {
  Drawing dr;
  const std::vector<doc::Entity> all = plotted(d, o.floor, dr);
  return layoutFor(o, extentsOf(drawItems(all, 1.0, dr.ltscale)), o.schedule && !dr.schedule.rows.empty());
}

std::vector<uint8_t> pdfBytes(const doc::Document& d, const PdfOptions& o, PdfLayout* layout) {
  std::vector<Page> pages;
  pages.push_back(buildPage(d, o));
  if (layout) *layout = pages[0].layout;
  return writePdf(pages, o.title, o.monochrome);
}

PdfLayout exportPdf(const doc::Document& d, const std::string& path, const PdfOptions& o) {
  PdfLayout l;
  writeFileAtomically(path, pdfBytes(d, o, &l));
  return l;
}

std::vector<uint8_t> pdfPreviewPng(const doc::Document& d, const PdfOptions& o, int widthPx, PdfLayout* layout) {
  if (widthPx < 64 || widthPx > 4096) throw Error(ErrorKind::InvalidArgument, "preview width out of range");
  const Page pg = buildPage(d, o);
  if (layout) *layout = pg.layout;
  return rasterize(pg, widthPx, o.monochrome);
}

std::vector<uint8_t> sheetsPdfBytes(const doc::Document& d, const sheet::PartViewsPtr& parts, const PdfSheetOptions& o,
                                    std::vector<PdfPage>* pages) {
  const std::vector<Page> all = buildSheets(d, parts, o);
  if (pages) {
    pages->clear();
    for (const Page& pg : all) pages->push_back({pg.sheet, pg.name, pg.layout.width, pg.layout.height});
  }
  const auto document = d.get(doc::kDocumentEntity);
  return writePdf(all, o.title.empty() && document ? document->name : o.title, o.monochrome);
}

std::vector<PdfPage> exportSheetsPdf(const doc::Document& d, const sheet::PartViewsPtr& parts, const std::string& path,
                                     const PdfSheetOptions& o) {
  std::vector<PdfPage> pages;
  writeFileAtomically(path, sheetsPdfBytes(d, parts, o, &pages));
  return pages;
}

std::string pdfPagesJson(const std::vector<PdfPage>& pages) {
  auto all = nlohmann::json::array();
  for (const PdfPage& p : pages) all.push_back({{"sheet", p.sheet}, {"name", p.name}, {"width", p.width}, {"height", p.height}});
  return nlohmann::json{{"pages", std::move(all)}}.dump();
}

PdfSheetOptions pdfSheetOptionsFromJson(const std::string& text) {
  PdfSheetOptions o;
  if (text.empty()) return o;
  try {
    const nlohmann::json j = nlohmann::json::parse(text);
    if (!j.is_object()) throw Error(ErrorKind::InvalidArgument, "PDF options must be a JSON object");
    if (j.contains("title")) o.title = j.at("title").get<std::string>();
    if (j.contains("sheets")) o.sheets = j.at("sheets").get<std::vector<doc::EntityId>>();
    if (j.contains("monochrome")) o.monochrome = j.at("monochrome").get<bool>();
  } catch (const nlohmann::json::exception& e) {
    throw Error(ErrorKind::InvalidArgument, std::string("bad PDF options: ") + e.what());
  }
  return o;
}

PdfOptions pdfOptionsFromJson(const std::string& text) {
  PdfOptions o;
  if (text.empty()) return o;
  try {
    const nlohmann::json j = nlohmann::json::parse(text);
    if (!j.is_object()) throw Error(ErrorKind::InvalidArgument, "PDF options must be a JSON object");
    if (j.contains("paper")) o.paper = j.at("paper").get<std::string>();
    if (j.contains("landscape")) o.landscape = j.at("landscape").get<bool>();
    if (j.contains("margin")) o.margin = j.at("margin").get<double>();
    if (j.contains("scale")) o.scale = j.at("scale").get<double>();
    if (j.contains("window") && !j.at("window").is_null()) {
      const auto& w = j.at("window");
      if (!w.is_array() || w.size() != 4) throw Error(ErrorKind::InvalidArgument, "window must be [x0, y0, x1, y1]");
      Box2 b;
      b.add(Vec2{w[0].get<double>(), w[1].get<double>()});
      b.add(Vec2{w[2].get<double>(), w[3].get<double>()});
      if (!(std::isfinite(b.min.x) && std::isfinite(b.min.y) && std::isfinite(b.max.x) && std::isfinite(b.max.y)) ||
          b.max.x - b.min.x <= 0 || b.max.y - b.min.y <= 0) {
        throw Error(ErrorKind::InvalidArgument, "window must have an area");
      }
      o.window = b;
    }
    if (j.contains("clip")) o.clip = j.at("clip").get<bool>();
    if (j.contains("centre")) o.centre = j.at("centre").get<bool>();
    if (j.contains("monochrome")) o.monochrome = j.at("monochrome").get<bool>();
    if (j.contains("title")) o.title = j.at("title").get<std::string>();
    if (j.contains("date")) o.date = j.at("date").get<std::string>();
    if (j.contains("schedule")) o.schedule = j.at("schedule").get<bool>();
    if (j.contains("floor")) o.floor = j.at("floor").get<uint64_t>();
  } catch (const nlohmann::json::exception& e) {
    throw Error(ErrorKind::InvalidArgument, std::string("bad PDF options: ") + e.what());
  }
  return o;
}

std::string pdfLayoutJson(const PdfLayout& l) {
  nlohmann::json j{{"width", l.width},         {"height", l.height},      {"frame", boxJson(l.frame)},
                   {"strip", boxJson(l.strip)}, {"table", boxJson(l.table)}, {"area", boxJson(l.area)},
                   {"scale", l.scale},          {"model", boxJson(l.model)}, {"empty", l.empty}};
  return j.dump();
}

}  // namespace aiocad::io
