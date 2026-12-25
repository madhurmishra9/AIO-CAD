// SPDX-License-Identifier: GPL-3.0-or-later
#include "sheet/drawing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>

#include "clipper2/clipper.h"
#include "document/shapes.h"
#include "document/document.h"
#include "document/geometry.h"
#include "document/schema.h"
#include "document/sheets.h"
#include "draw2d/annotate.h"
#include "draw2d/dimension.h"
#include "draw2d/linetypes.h"
#include "document/building.h"
#include "plan/drawing.h"
#include "plan/plan.h"
#include "sheet/attach.h"
#include "sheet/pieces.h"

namespace aiocad::sheet {

namespace C = Clipper2Lib;
using draw2d::Part;
using draw2d::Polygon;
using draw2d::Scene;
using draw2d::Stroke;
using draw2d::Style;
using geom2d::Affine;
using geom2d::Box2;
using geom2d::Vec2;
using ShownPtr = std::shared_ptr<const Shown>;

namespace {

template <class T>
const T& prop(const doc::Entity& e, const char* name) {
  return std::get<T>(e.props.at(name));
}
EntityId refOf(const doc::Entity& e, const char* name) {
  const auto it = e.props.find(name);
  const doc::Ref* r = it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
  return r ? r->id : doc::kNoEntity;
}

bool layerShows(const Scene& scene, EntityId layer) {
  const doc::Entity* l = scene.find(layer);
  return !l || prop<bool>(*l, "visible");
}

void add(draw2d::Item& item, const Style& style, std::vector<Stroke> strokes, std::vector<Polygon> fills = {}, bool wide = false) {
  if (strokes.empty() && fills.empty()) return;
  for (const auto& s : strokes) {
    for (Vec2 p : s) item.bounds.add(p);
  }
  for (const auto& f : fills) {
    for (const auto& ring : f) {
      for (Vec2 p : ring) item.bounds.add(p);
    }
  }
  for (Part& p : item.parts) {
    if (p.style == style && p.wide == wide) {
      std::move(strokes.begin(), strokes.end(), std::back_inserter(p.strokes));
      std::move(fills.begin(), fills.end(), std::back_inserter(p.fills));
      return;
    }
  }
  Part p;
  p.style = style;
  p.strokes = std::move(strokes);
  p.fills = std::move(fills);
  p.wide = wide;
  item.parts.push_back(std::move(p));
}

void add(draw2d::Item& item, const std::vector<Mark>& marks, double tol) {
  for (const Mark& m : marks) {
    add(item, {m.rgba, m.weight, m.lineType}, m.strokes, m.fills);
    for (const auto& t : m.texts) {
      draw2d::Marks says = draw2d::textMarks(t, tol);
      add(item, {m.rgba, m.weight, m.lineType}, std::move(says.strokes));
      add(item, {m.rgba, m.weight, 0}, {}, std::move(says.fills), true);
    }
  }
}

}  // namespace

// ---- what a window shows of strokes and areas

void clipStroke(const Stroke& s, const Box2& w, std::vector<Stroke>& out) {
  Box2 b;
  for (Vec2 p : s) b.add(p);
  if (b.empty() || !b.overlaps(w)) return;
  if (w.contains(b.min) && w.contains(b.max)) {
    out.push_back(s);
    return;
  }
  Stroke run;
  for (size_t i = 0; i + 1 < s.size(); ++i) {
    const Vec2 a = s[i], d = s[i + 1] - a;
    double from = 0, to = 1;
    const auto side = [&](double v, double dv, double lo, double hi) {
      if (dv == 0) return v >= lo && v <= hi;
      const double t0 = (lo - v) / dv, t1 = (hi - v) / dv;
      from = std::max(from, std::min(t0, t1));
      to = std::min(to, std::max(t0, t1));
      return from <= to;
    };
    const bool seen = side(a.x, d.x, w.min.x, w.max.x) && side(a.y, d.y, w.min.y, w.max.y);
    if (!seen || from > 0) {
      if (run.size() > 1) out.push_back(std::move(run));
      run.clear();
    }
    if (!seen) continue;
    if (run.empty()) run.push_back(from > 0 ? a + d * from : a);
    run.push_back(to < 1 ? a + d * to : s[i + 1]);
    if (to < 1) {
      out.push_back(std::move(run));
      run.clear();
    }
  }
  if (run.size() > 1) out.push_back(std::move(run));
}

void clipFill(const Polygon& f, const Box2& w, std::vector<Polygon>& out) {
  Box2 b;
  for (const auto& r : f) {
    for (Vec2 p : r) b.add(p);
  }
  if (b.empty() || !b.overlaps(w)) return;
  if (w.contains(b.min) && w.contains(b.max)) {
    out.push_back(f);
    return;
  }
  constexpr double k = 1e4;  // units per mm of paper
  // What lies far outside is cut first: the numbers must fit.
  const auto to = [&](double v) { return int64_t(std::llround(std::clamp(v, -1e9, 1e9) * k)); };
  C::Paths64 paths;
  for (const auto& r : f) {
    C::Path64 p;
    for (Vec2 v : r) p.push_back({to(v.x), to(v.y)});
    paths.push_back(std::move(p));
  }
  const C::Rect64 rect(to(w.min.x), to(w.min.y), to(w.max.x), to(w.max.y));
  std::vector<Stroke> loops;
  for (const auto& p : C::RectClip(rect, paths)) {
    Stroke s;
    for (const auto& v : p) s.push_back({double(v.x) / k, double(v.y) / k});
    if (s.size() > 2) loops.push_back(std::move(s));
  }
  for (auto& p : draw2d::fillPolygons(loops)) out.push_back(std::move(p));
}

namespace {

// ---- the drawing or plan, as it is shown at one scale

struct ModelItem {
  EntityId id = 0;
  draw2d::Item item;
  draw2d::SnapGeometry snap;
};
using Model = std::vector<ModelItem>;

Model modelOf(const Scene& scene, double scale, double tolerance, EntityId floor) {
  Model out;
  draw2d::DrawOptions opt;
  opt.tolerance = tolerance * scale;
  opt.pointSize = scale;
  opt.ltscale = kPatternScale * scale;  // the dashes of wide lines are drawn as areas
  std::vector<const doc::Entity*> drawn, planned;
  bool objects = false;
  scene.forEach([&](const doc::Entity& e) {
    const doc::TypeSpec* t = doc::findType(e.type);
    if (!t) return;
    if (plan::isPlanInput(e.type)) planned.push_back(&e), objects = objects || t->plan;
    if (t->drawable2d && refOf(e, "owner") == floor) drawn.push_back(&e);
  });
  const auto byId = [](const doc::Entity* a, const doc::Entity* b) { return a->id < b->id; };
  std::sort(drawn.begin(), drawn.end(), byId);
  std::sort(planned.begin(), planned.end(), byId);
  if (objects) {
    std::vector<doc::Entity> all;
    for (const doc::Entity* e : planned) all.push_back(*e);
    const plan::Input in = plan::inputFrom(all, floor);
    plan::DrawOptions popt;
    popt.tolerance = opt.tolerance;
    popt.scale = scale;
    for (auto& d : plan::draw(scene, in, plan::build(in), popt)) out.push_back({d.id, std::move(d.item), std::move(d.snap)});
  }
  for (const doc::Entity* e : drawn) out.push_back({e->id, draw2d::draw(scene, *e, opt), draw2d::snapGeometry(scene, *e)});
  // Construction geometry isn't printed.
  const uint8_t construction = draw2d::constructionLineType();
  for (auto& m : out) std::erase_if(m.item.parts, [&](const Part& p) { return p.style.lineType == construction; });
  std::erase_if(out, [](const ModelItem& m) { return m.item.parts.empty() && m.item.pictures.empty(); });
  return out;
}

// ---- views

Affine affineOf(const doc::ViewMap& m) {
  return Affine::translate(-m.target).then(Affine::scale(1 / m.scale, 1 / m.scale)).then(Affine::translate(m.position));
}

void addSnap(Shown& out, EntityId of, const draw2d::SnapGeometry& g, const Affine& m, const std::optional<Box2>& window) {
  Shown::Snap s;
  s.of = of;
  for (const auto& c : g.curves) {
    geom2d::Curve on = geom2d::transform(c, m);
    const Box2 b = geom2d::bounds(on);
    if (window && !b.overlaps(*window)) continue;
    s.bounds.add(b);
    s.geometry.curves.push_back(std::move(on));
  }
  for (const auto& p : g.points) {
    const Vec2 at = m.apply(p.p);
    if (window && !window->contains(at)) continue;
    s.bounds.add(at);
    s.geometry.points.push_back({at, p.kind});
  }
  if (!s.bounds.empty()) out.snaps.push_back(std::move(s));
}

void drawModel(const Scene& scene, const doc::Entity& view, const Model& model, Shown& out) {
  const Affine m = affineOf(doc::mapOf(view));
  const std::optional<Box2> window = doc::viewWindow(view);
  const doc::Refs& off = prop<doc::Refs>(view, "hidden");
  std::map<EntityId, bool> shows;
  const auto visible = [&](EntityId layer) {
    const auto [it, fresh] = shows.try_emplace(layer, false);
    if (fresh) it->second = layerShows(scene, layer) && std::find(off.begin(), off.end(), layer) == off.end();
    return it->second;
  };
  std::map<std::pair<Style, bool>, Part> parts;
  for (const ModelItem& item : model) {
    bool any = false;
    for (const Part& p : item.item.parts) {
      if (!visible(p.layer)) continue;
      any = true;
      if (p.frame) continue;
      Style style = p.style;
      style.rgba = onPaper(style.rgba);
      if (p.wide) style.lineType = 0;  // its dashes are areas
      Part& to = parts[{style, p.wide}];
      to.style = style;
      const auto map = [&](Stroke s) {
        for (Vec2& q : s) q = m.apply(q);
        return s;
      };
      if (!p.wide || p.style.lineType == 0) {
        for (const Stroke& s : p.strokes) {
          if (window) {
            clipStroke(map(s), *window, to.strokes);
          } else {
            to.strokes.push_back(map(s));
          }
        }
      }
      for (const Polygon& f : p.fills) {
        Polygon on;
        for (const Stroke& r : f) on.push_back(map(r));
        if (window) {
          clipFill(on, *window, to.fills);
        } else {
          to.fills.push_back(std::move(on));
        }
      }
    }
    for (draw2d::Placed p : item.item.pictures) {
      if (!visible(p.layer)) continue;
      p.layer = refOf(view, "layer");
      p.at = m.apply(p.at);
      p.along = m.applyVector(p.along);
      p.up = m.applyVector(p.up);
      for (Vec2& q : p.outline) q = m.apply(q);
      if (!window) {
        out.item.pictures.push_back(std::move(p));
        continue;
      }
      std::vector<Polygon> left;
      clipFill({p.outline}, *window, left);
      for (const Polygon& f : left) {
        p.outline = f[0];
        out.item.pictures.push_back(p);
      }
    }
    if (any) addSnap(out, item.id, item.snap, m, window);
  }
  for (auto& [key, p] : parts) add(out.item, key.first, std::move(p.strokes), std::move(p.fills), key.second);
}

void drawPart(const Scene& scene, const doc::Entity& view, const PartView& part, double tol, Shown& out) {
  const doc::ViewMap map = doc::mapOf(view);
  const Affine m = affineOf(map);
  const std::optional<Box2> window = doc::viewWindow(view);
  const bool dashed = prop<std::string>(view, "hidden_lines") == "dashed", tangent = prop<bool>(view, "tangent_edges");
  doc::Entity like;  // the view's layer decides the colour
  like.type = "line";
  like.props = {{"layer", doc::Ref{refOf(view, "layer")}}};
  const uint32_t rgba = onPaper(draw2d::styleOf(scene, like).rgba);
  std::vector<Stroke> thick, thin, hidden;
  draw2d::SnapGeometry snap;
  for (const PartLine& l : part.lines) {
    if ((l.hidden && !dashed) || (l.kind == PartLine::Smooth && (!tangent || l.hidden))) continue;
    Stroke s = l.stroke(tol * map.scale);
    for (Vec2& p : s) p = m.apply(p);
    auto& to = l.hidden ? hidden : l.kind == PartLine::Smooth ? thin : thick;
    if (window) {
      clipStroke(s, *window, to);
    } else {
      to.push_back(std::move(s));
    }
    if (l.points.empty()) snap.curves.push_back(l.curve);
  }
  for (const auto& spot : part.spots) snap.points.push_back({spot.at, spot.ref.kind == "vertex" ? draw2d::kSnapEndpoint : draw2d::kSnapCentre});
  addSnap(out, view.id, snap, m, window);

  // Cut faces are hatched, neighbours in another direction.
  const std::map<EntityId, size_t> bodies = bodiesCut(part);
  for (const auto& cut : part.cuts) {
    std::vector<Stroke> loops;
    for (Stroke l : cut.loops) {
      for (Vec2& p : l) p = m.apply(p);
      loops.push_back(std::move(l));
    }
    std::vector<Polygon> area;
    for (const auto& f : draw2d::fillPolygons(loops)) {
      if (window) {
        clipFill(f, *window, area);
      } else {
        area.push_back(f);
      }
    }
    Box2 b;
    for (const auto& f : area) {
      for (Vec2 p : f[0]) b.add(p);
    }
    if (b.empty()) continue;
    const auto [angle, apart] = hatchOf(bodies.at(cut.body), b);
    std::vector<Stroke> lines;
    const Vec2 off = geom2d::polar(angle * doc::kDegToRad + geom2d::kPi / 2, apart);
    draw2d::patternStrokes(area, {{angle, m.apply({0, 0}), off, {}}}, draw2d::kMaxPatternSegments, lines);
    add(out.item, {rgba, kThin, 0}, std::move(lines));
  }
  add(out.item, {rgba, kThin, draw2d::lineTypeIndex("dashed")}, std::move(hidden));
  add(out.item, {rgba, kThin, 0}, std::move(thin));
  add(out.item, {rgba, kThick, 0}, std::move(thick));
}

}  // namespace

// ---- tables filled in from the document

// As the app's formatMass has it.
static std::string massText(double kg, bool pounds) {
  char text[48];
  const double value = pounds ? kg / 0.45359237 : kg < 1 ? kg * 1000 : kg;
  std::snprintf(text, sizeof text, "%.*f", pounds || kg >= 1 ? 3 : 1, value);
  std::string t = text;
  t.erase(t.find_last_not_of('0') + 1);
  if (t.back() == '.') t.pop_back();
  return t + (pounds ? " lb" : kg < 1 ? " g" : " kg");
}

std::optional<doc::Entity> filledIn(const Scene& scene, const doc::Entity& table, const PartViews* parts) {
  const std::string& source = prop<std::string>(table, "source");
  if (source.empty()) return std::nullopt;
  std::vector<doc::Strings> rows;
  if (source == "rooms") {
    std::vector<doc::Entity> objects;
    std::vector<const doc::Entity*> levels;
    std::string units = "mm";
    scene.forEach([&](const doc::Entity& e) {
      if (plan::isPlanInput(e.type)) objects.push_back(e);
      if (e.type == "document" || e.type == "level") levels.push_back(&e);
      if (e.type == "document") units = prop<std::string>(e, "units");
    });
    std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    rows.push_back({"Room", "Carpet area", "Built-up area"});
    const std::vector<doc::Storey> storeys = doc::storeysOf(levels);
    double carpet = 0, builtUp = 0;
    for (const doc::Storey& floor : storeys) {
      const plan::Schedule s = plan::schedule(plan::build(plan::inputFrom(objects, floor.id)));
      if (s.rows.empty()) continue;
      if (storeys.size() > 1) rows.push_back({floor.name.empty() ? "Floor " + std::to_string(floor.order) : floor.name});
      for (const auto& r : s.rows) {
        const doc::Entity* room = r.room ? scene.find(r.room) : nullptr;
        rows.push_back({room && !room->name.empty() ? room->name : r.name, plan::formatArea(r.carpetArea, units), plan::formatArea(r.builtUpArea, units)});
      }
      carpet += s.carpetArea, builtUp += s.builtUpArea;
    }
    if (rows.size() > 1) rows.push_back({"Total", plan::formatArea(carpet, units), plan::formatArea(builtUp, units)});
  } else {
    std::vector<const doc::Entity*> bodies;
    bool pounds = false;
    const EntityId assembly = refOf(table, "of");
    scene.forEach([&](const doc::Entity& e) {
      if (source == "bodies" && e.type == "body") bodies.push_back(&e);
      if (source == "assembly" && e.type == "instance" && refOf(e, "owner") == assembly) bodies.push_back(scene.find(refOf(e, "body")));
      if (e.type == "document") {
        const std::string& units = prop<std::string>(e, "units");
        pounds = units == "in" || units == "ft-in";
      }
    });
    std::erase(bodies, nullptr);
    std::stable_sort(bodies.begin(), bodies.end(), [](const auto* a, const auto* b) { return a->id < b->id; });
    rows.push_back({"Item", "Name", "Quantity", "Material", "Mass"});
    // The same body again, or one of the same name and material, is one more of it.
    struct Line {
      const doc::Entity* of;
      int count = 0;
      std::optional<double> mass = 0;  // kg, of all of them
    };
    std::vector<Line> lines;
    std::optional<double> total = 0;
    for (const doc::Entity* b : bodies) {
      auto it = std::find_if(lines.begin(), lines.end(), [&](const Line& c) {
        return c.of == b || (!b->name.empty() && c.of->name == b->name && c.of->props.at("material") == b->props.at("material"));
      });
      if (it == lines.end()) it = lines.insert(it, Line{b});
      ++it->count;
      const double density = prop<double>(*b, "density");
      const auto volume = parts ? parts->volumes.find(b->id) : decltype(parts->volumes.end()){};
      for (std::optional<double>* sum : {&it->mass, &total}) {
        if (!parts || volume == parts->volumes.end() || density <= 0) sum->reset();
        else if (*sum) **sum += volume->second * density * 1e-9;
      }
    }
    const auto said = [&](const std::optional<double>& kg) { return kg ? massText(*kg, pounds) : std::string(); };
    for (const Line& c : lines) {
      rows.push_back({std::to_string(rows.size()), c.of->name, std::to_string(c.count), prop<std::string>(*c.of, "material"), said(c.mass)});
    }
    if (doc::listsMass(table) && total && lines.size() > 1) rows.push_back({"", "Total", std::to_string(bodies.size()), "", said(total)});
  }
  doc::Entity out = table;
  const size_t width = prop<doc::Numbers>(table, "columns").size();
  const doc::Numbers& heights = prop<doc::Numbers>(table, "rows");
  doc::Numbers all;
  doc::Strings cells;
  for (size_t r = 0; r < rows.size(); ++r) {
    all.push_back(r == 0 ? heights.front() : heights.back());
    for (size_t c = 0; c < width; ++c) cells.push_back(c < rows[r].size() ? rows[r][c] : "");
  }
  out.props["rows"] = std::move(all);
  out.props["cells"] = std::move(cells);
  return out;
}

// ---- pieces (pieces.h)

// Annotations are thin where neither they nor their layer say otherwise.
bool drawnThin(const Scene& scene, const doc::Entity& e) {
  if (e.type != "dimension" && e.type != "leader" && e.type != "centre_mark" && e.type != "table") return false;
  const int64_t own = prop<int64_t>(e, "lineweight");
  if (own != -1) return own < 0;
  const doc::Entity* layer = scene.find(refOf(e, "layer"));
  return !layer || prop<int64_t>(*layer, "lineweight") < 0;
}

std::map<EntityId, size_t> bodiesCut(const PartView& part) {
  std::map<EntityId, size_t> out;
  for (const auto& cut : part.cuts) out.try_emplace(cut.body, out.size());
  return out;
}

std::pair<double, double> hatchOf(size_t body, const Box2& area) {
  const double size = std::min(area.max.x - area.min.x, area.max.y - area.min.y);
  return {body % 2 ? 135 : 45, (size > 40 ? 4 : size < 8 ? 1.5 : 2.5) * (body % 4 > 1 ? 0.7 : 1)};
}

static std::string sectionName(const doc::Entity& view) {
  const std::string& l = prop<std::string>(view, "letter");
  return l.empty() ? "" : l + "-" + l;
}

std::vector<Mark> captionOf(const doc::Entity& view, const Box2& area, double height) {
  const std::string name = sectionName(view);
  const bool caption = prop<bool>(view, "caption");
  if (!caption && name.empty()) return {};
  std::string says = name;
  if (caption) {
    says = (name.empty() ? view.name : name) + (name.empty() && view.name.empty() ? "" : "  ") + scaleText(prop<double>(view, "scale"));
  }
  Mark m{kBlack, 0.25f};
  m.texts.push_back(draw2d::textEntity(says, {area.centre().x, area.min.y - 1.5 * height}, 1.4 * height, 0, "center", "top"));
  return {std::move(m)};
}

std::vector<Mark> cutMarks(const doc::Entity& section, const doc::Entity& parent, double height) {
  const doc::Points& cut = prop<doc::Points>(section, "cut");
  if (cut.size() != 2) return {};
  const doc::ViewMap map = doc::mapOf(parent);
  const Vec2 a = map.toSheet({cut[0].x, cut[0].y}), b = map.toSheet({cut[1].x, cut[1].y});
  const Vec2 u = geom2d::unit(b - a);
  const doc::Vec3 z = doc::axesOf(section).z;
  const Vec2 look = geom2d::unit(doc::axesOf(parent).seen({-z[0], -z[1], -z[2]}));
  const double end = std::min(2.5 * height, geom2d::dist(a, b) / 3);
  Mark line{kBlack, kThin, draw2d::lineTypeIndex("center")}, ends{kBlack, 2 * kThick}, arrows{kBlack, kThin}, letters{kBlack, 0.25f};
  line.strokes = {{a, b}};
  const std::string& letter = prop<std::string>(section, "letter");
  for (const auto& [at, in] : {std::pair{a, u}, std::pair{b, -u}}) {
    ends.strokes.push_back({at, at + in * end});
    const Vec2 tip = at + look * (3 * height), base = tip - look * height, n = geom2d::perp(look) * (height / 5);
    arrows.strokes.push_back({at, base});
    arrows.fills.push_back({{tip, base + n, base - n}});
    if (!letter.empty()) {
      letters.texts.push_back(draw2d::textEntity(letter, tip - in * height + look * (0.2 * height), 1.4 * height, 0, "center", "middle"));
    }
  }
  return {std::move(line), std::move(ends), std::move(arrows), std::move(letters)};
}

std::string holeNote(const doc::Entity& hole, int times, const draw2d::DimStyle& style) {
  const auto length = [&](const char* name) { return draw2d::formatLength(prop<double>(hole, name), style.units, style.precision); };
  const std::string& thread = prop<std::string>(hole, "thread");
  const std::string& kind = prop<std::string>(hole, "kind");
  const std::string drilled = "⌀" + length("diameter"), depth = prop<std::string>(hole, "extent") == "through" ? " THRU" : " ↧ " + length("depth");
  std::string says = times > 1 ? std::to_string(times) + " × " : "";
  if (thread.empty()) {
    says += drilled + depth;
  } else if (prop<double>(hole, "thread_depth") > 0) {
    says += drilled + depth + "\n" + thread + " ↧ " + length("thread_depth");
  } else {
    says += thread + depth;
  }
  if (kind == "counterbore") says += "\n⌴ ⌀" + length("head_diameter") + " ↧ " + length("head_depth");
  if (kind == "countersink") says += "\n⌵ ⌀" + length("head_diameter") + " × " + draw2d::formatAngle(prop<double>(hole, "head_angle"), style.precision);
  return says;
}

Placed placedOnSheet(const Scene& scene, const doc::Entity& sheet, const doc::Entity& given, const PartViews* parts) {
  Placed out{given, false};
  const doc::Entity* view = scene.find(refOf(given, "view"));
  if (!view || view->type != "view") return out;
  doc::Points& p = std::get<doc::Points>(out.entity.props.at("points"));
  out.lost = given.type == "dimension" && prop<bool>(given, "lost");
  if (!prop<doc::Shapes>(given, "shapes").empty() && parts) {
    if (const auto it = parts->targets.find(given.id); it != parts->targets.end()) {
      if (auto now = attachedPoints(given, it->second)) {
        p = std::move(*now);
      } else {
        out.lost = true;
      }
    }
  }
  if (given.type == "dimension") {
    // What it says is measured in true size.
    std::string says = draw2d::dimensionText(
        out.entity, draw2d::dimStyleOf(given, dimStyle(scene, sheet), [&](EntityId id) { return scene.find(id); }));
    if (out.lost) says += " (?)";
    out.entity.props["text"] = std::move(says);
  }
  if (given.type == "leader" && prop<std::string>(given, "note") == "hole") {
    const doc::Entity* hole = doc::holeOf(given, [&](EntityId id) { return scene.find(id); });
    const std::string own = prop<std::string>(given, "text");
    std::string says = "(?)";
    out.lost = !hole;
    if (hole) {
      const auto n = parts ? parts->holes.find(given.id) : decltype(parts->holes.end()){};
      const bool counted = parts && n != parts->holes.end();
      out.lost = parts && !counted;
      says = holeNote(*hole, counted ? n->second : 1, dimStyle(scene, sheet)) + (out.lost ? " (?)" : "");
    }
    out.entity.props["text"] = own.empty() ? says : says + "\n" + own;
  }
  const doc::ViewMap map = doc::mapOf(*view);
  for (auto& q : p) {
    const Vec2 at = map.toSheet({q.x, q.y});
    q.x = at.x, q.y = at.y;
  }
  return out;
}

uint32_t onPaper(uint32_t rgba) {
  const double l = (0.2126 * ((rgba >> 24) & 0xFF) + 0.7152 * ((rgba >> 16) & 0xFF) + 0.0722 * ((rgba >> 8) & 0xFF)) / 255;
  return l > 0.8 || rgba == doc::kLayerColour ? rgba & 0xFF : rgba;
}

std::string scaleText(double s) {
  char buf[64];
  const bool larger = s < 1;
  const double n = larger ? 1 / s : s;
  const char* form = std::abs(n - std::round(n)) < 1e-6 * n ? (larger ? "%.0f:1" : "1:%.0f") : (larger ? "%.4g:1" : "1:%.4g");
  std::snprintf(buf, sizeof buf, form, n);
  return buf;
}

Box2 modelBounds(const Scene& scene, double scale, EntityId floor) {
  Box2 b;
  for (const ModelItem& m : modelOf(scene, scale, 0.1, floor)) {
    for (const Part& p : m.item.parts) {
      if (!layerShows(scene, p.layer)) continue;
      for (const auto& s : p.strokes) {
        for (Vec2 q : s) b.add(q);
      }
      for (const auto& f : p.fills) {
        for (const auto& r : f) {
          for (Vec2 q : r) b.add(q);
        }
      }
    }
  }
  return b;
}

std::vector<EntityId> sheetsOf(const Scene& scene) {
  std::vector<std::pair<double, EntityId>> all;
  scene.forEach([&](const doc::Entity& e) {
    if (e.type == "sheet") all.emplace_back(prop<double>(e, "order"), e.id);
  });
  std::sort(all.begin(), all.end());
  std::vector<EntityId> out;
  for (const auto& s : all) out.push_back(s.second);
  return out;
}

std::map<std::string, std::string> textsOf(const Scene& scene, EntityId id) {
  std::map<std::string, std::string> out;
  const doc::Entity* sheet = scene.find(id);
  if (!sheet || sheet->type != "sheet") return out;
  const auto all = sheetsOf(scene);
  out["sheet"] = sheet->name;
  out["number"] = std::to_string(std::find(all.begin(), all.end(), id) - all.begin() + 1);
  out["count"] = std::to_string(all.size());
  out["paper"] = prop<std::string>(*sheet, "paper");
  out["projection"] = prop<std::string>(*sheet, "projection") == "first" ? "First angle" : "Third angle";
  out["scale"] = "";
  for (EntityId v : scene.members(id)) {  // its first view's
    const doc::Entity* e = scene.find(v);
    if (!e || e->type != "view") continue;
    out["scale"] = scaleText(prop<double>(*e, "scale"));
    break;
  }
  return out;
}

draw2d::DimStyle dimStyle(const Scene& scene, const doc::Entity& sheet) {
  draw2d::DimStyle s = draw2d::DimStyle::of(scene.find(doc::kDocumentEntity));
  const double h = prop<double>(sheet, "text_height"), k = h / s.textHeight;
  s.textHeight = h;
  s.arrow *= k, s.extOffset *= k, s.extBeyond *= k, s.textGap *= k;
  return s;
}

std::optional<ShapeHit> shapeAt(const doc::Entity& view, const PartView& part, Vec2 at, double tolerance) {
  const doc::ViewMap map = doc::mapOf(view);
  if (const auto w = doc::viewWindow(view); w && !w->inflated(tolerance).contains(at)) return std::nullopt;
  const Vec2 p = map.toView(at);
  std::optional<ShapeHit> best;
  double least = HUGE_VAL;
  const auto offer = [&](double d, double penalty, const doc::ShapeRef& ref, const std::optional<Target>& target) {
    d /= map.scale;
    if (d > tolerance || d + penalty * tolerance >= least) return;
    least = d + penalty * tolerance;
    best = ShapeHit{ref, d, target};
  };
  for (const auto& s : part.spots) {
    if (!s.source) {
      offer(geom2d::dist(s.at, p), 0, s.ref, Target{Target::Point, s.at, {}, 0});
    } else if (*s.source < part.meanings.size()) {
      offer(geom2d::dist(s.at, p), 0.5, s.ref, part.meanings[*s.source]);
    }
  }
  const bool dashed = prop<std::string>(view, "hidden_lines") == "dashed", tangent = prop<bool>(view, "tangent_edges");
  for (const auto& l : part.lines) {
    if (l.source >= part.sources.size() || (l.hidden && !dashed) || (l.kind == PartLine::Smooth && (l.hidden || !tangent))) continue;
    double d = HUGE_VAL;
    if (l.points.empty()) {
      d = geom2d::closest(l.curve, p).distance;
    } else {
      for (size_t i = 0; i + 1 < l.points.size(); ++i) {
        d = std::min(d, geom2d::closest(geom2d::Line{l.points[i], l.points[i + 1]}, p).distance);
      }
    }
    offer(d, l.hidden ? 1.5 : 1, part.sources[l.source], l.source < part.meanings.size() ? part.meanings[l.source] : std::nullopt);
  }
  return best;
}

struct Drawer::Impl {
  std::map<std::tuple<EntityId, double, double>, std::shared_ptr<const Model>> models;  // by floor, scale and tolerance
  struct Kept {
    doc::Entity view, sheet;
    PartViewPtr part;
    double tolerance = 0;
    std::shared_ptr<const Model> model;
    std::vector<doc::Entity> cuts;  // for its parent
    ShownPtr shown;
  };
  std::map<EntityId, Kept> views;

  std::shared_ptr<const Model> model(const Scene& scene, EntityId floor, double scale, double tolerance) {
    auto& m = models[{floor, scale, tolerance}];
    if (!m) m = std::make_shared<Model>(modelOf(scene, scale, tolerance, floor));
    return m;
  }

  ShownPtr view(const Scene& scene, const doc::Entity& sheet, const doc::Entity& v, const Options& opt) {
    const bool ofPart = doc::showsSolids(v);
    Kept now{v, sheet, nullptr, opt.tolerance, nullptr, {}, nullptr};
    if (ofPart && opt.parts) {
      if (const auto it = opt.parts->views.find(v.id); it != opt.parts->views.end()) now.part = it->second;
    }
    if (!ofPart) now.model = model(scene, refOf(v, "floor"), prop<double>(v, "scale"), opt.tolerance);
    const doc::Entity* parent = scene.find(refOf(v, "parent"));
    if (doc::isSection(v) && parent) now.cuts.push_back(*parent);
    Kept& kept = views[v.id];
    if (kept.shown && kept.view == now.view && kept.sheet == now.sheet && kept.part == now.part &&
        kept.tolerance == now.tolerance && kept.model == now.model && kept.cuts == now.cuts) {
      return kept.shown;
    }
    auto out = std::make_shared<Shown>();
    out->id = v.id;
    if (now.model) drawModel(scene, v, *now.model, *out);
    if (now.part) drawPart(scene, v, *now.part, opt.tolerance, *out);
    const doc::ViewMap map = doc::mapOf(v);
    out->area = doc::viewWindow(v).value_or(out->item.bounds);
    const double h = prop<double>(sheet, "text_height");
    if (out->area.empty()) {  // nothing there yet, but it can be picked
      out->area.add(map.position);
      out->area = out->area.inflated(10);
    }
    add(out->item, captionOf(v, out->area, h), opt.tolerance);
    if (!now.cuts.empty()) add(out->item, cutMarks(v, now.cuts[0], h), opt.tolerance);
    now.shown = std::move(out);
    kept = std::move(now);
    return kept.shown;
  }

  // Something on a view, or on the sheet itself, in mm of paper.
  ShownPtr annotation(const Scene& scene, const doc::Entity& sheet, const doc::Entity& given, const Options& opt,
                      const std::map<std::string, std::string>& texts) {
    draw2d::DrawOptions d;
    d.tolerance = opt.tolerance;
    d.ltscale = kPatternScale;
    d.dims = dimStyle(scene, sheet);
    d.texts = &texts;
    const Placed placed = placedOnSheet(scene, sheet, given, opt.parts.get());
    const bool lost = placed.lost;
    const doc::Entity* e = &placed.entity;
    std::optional<doc::Entity> table;
    if (given.type == "table") {
      table = filledIn(scene, given, opt.parts.get());
      if (table) e = &*table;
    }
    auto out = std::make_shared<Shown>();
    out->id = given.id;
    if (const auto p = e->props.find("points"); p != e->props.end()) {
      for (const auto& q : std::get<doc::Points>(p->second)) out->points.push_back({q.x, q.y});
    }
    draw2d::Item item = draw2d::draw(scene, *e, d);
    const bool thin = drawnThin(scene, given);
    for (Part& p : item.parts) {
      if (!layerShows(scene, p.layer) || p.style.lineType == draw2d::constructionLineType()) continue;
      p.layer = 0;
      p.style.rgba = lost ? plan::kProblemColour : onPaper(p.style.rgba);
      if (thin) p.style.weight = kThin;
      out->item.parts.push_back(std::move(p));
    }
    for (draw2d::Placed& p : item.pictures) {
      if (!layerShows(scene, p.layer)) continue;
      p.layer = 0;
      out->item.pictures.push_back(std::move(p));
    }
    out->item.bounds = item.bounds;
    Shown::Snap s{given.id, draw2d::snapGeometry(scene, *e), item.bounds};
    out->snaps.push_back(std::move(s));
    return out;
  }
};

Drawer::Drawer() : impl_(std::make_unique<Impl>()) {}
Drawer::~Drawer() = default;

void Drawer::modelChanged() {
  impl_->models.clear();
  for (auto& [id, k] : impl_->views) k.shown = nullptr;  // layers and blocks may show in any of them
}

std::vector<ShownPtr> Drawer::draw(const Scene& scene, EntityId id, const Options& opt) {
  std::vector<ShownPtr> out;
  const doc::Entity* sheet = scene.find(id);
  if (!sheet || sheet->type != "sheet") return out;
  std::map<std::string, std::string> texts = textsOf(scene, id);
  for (const auto& [k, v] : opt.texts) texts[k] = v;
  if (prop<bool>(*sheet, "frame")) {
    auto frame = std::make_shared<Shown>();
    frame->id = id;
    const Box2 b = doc::sheetFrame(*sheet);
    add(frame->item, {kBlack, kFrame, 0}, {{b.min, {b.max.x, b.min.y}, b.max, {b.min.x, b.max.y}, b.min}});
    draw2d::SnapGeometry g;
    const std::vector<Stroke>& s = frame->item.parts[0].strokes;
    for (size_t i = 0; i + 1 < s[0].size(); ++i) g.curves.push_back(geom2d::Line{s[0][i], s[0][i + 1]});
    frame->snaps.push_back({id, std::move(g), b});
    out.push_back(std::move(frame));
  }
  std::set<EntityId> views;
  std::vector<const doc::Entity*> rest;
  for (EntityId m : scene.members(id)) {
    const doc::Entity* e = scene.find(m);
    if (!e || !layerShows(scene, refOf(*e, "layer"))) continue;
    if (e->type == "view") {
      views.insert(m);
      out.push_back(impl_->view(scene, *sheet, *e, opt));
      continue;
    }
    const doc::TypeSpec* t = doc::findType(e->type);
    if (t && t->drawable2d) rest.push_back(e);
  }
  for (const doc::Entity* e : rest) {
    // What is on a view goes with it.
    if (const EntityId on = refOf(*e, "view"); on != doc::kNoEntity && !views.count(on)) continue;
    ShownPtr s = impl_->annotation(scene, *sheet, *e, opt, texts);
    if (!s->item.parts.empty()) out.push_back(std::move(s));
  }
  // Views that are gone, or that nobody asks for any more.
  std::erase_if(impl_->views, [&](const auto& k) { return !scene.find(k.first); });
  if (impl_->models.size() > 16) impl_->models.clear();
  return out;
}

}  // namespace aiocad::sheet
