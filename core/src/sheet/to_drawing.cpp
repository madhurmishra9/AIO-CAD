// SPDX-License-Identifier: GPL-3.0-or-later
#include "sheet/to_drawing.h"

#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include "document/geometry.h"
#include "document/schema.h"
#include "document/sheets.h"
#include "draw2d/annotate.h"
#include "draw2d/linetypes.h"
#include "draw2d/patterns.h"
#include "plan/drawing.h"
#include "sheet/pieces.h"

namespace aiocad::sheet {

using draw2d::Polygon;
using draw2d::Scene;
using draw2d::Stroke;
using geom2d::Affine;
using geom2d::Box2;
using geom2d::Vec2;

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

// How the entities made of something are drawn: like it, or as given.
struct Look {
  EntityId layer = 0;
  uint32_t colour = 0;  // 0: the layer's
  std::string lineType;
  int64_t weight = -1;  // hundredths of a millimetre
};
int64_t hundredths(float mm) { return std::llround(mm * 100); }

struct Maker {
  const Scene& scene;
  const Options& opt;
  EntityId& nextId;
  SheetDrawing& out;

  doc::Entity& make(const char* type, const Look& look) {
    doc::Entity e;
    e.id = nextId++;
    e.type = type;
    for (const auto& p : doc::findType(type)->props) e.props[p.name] = p.def;
    e.props["owner"] = doc::Ref{out.sheet};
    e.props["layer"] = doc::Ref{look.layer};
    e.props["colour"] = doc::Colour{look.colour};
    e.props["linetype"] = look.lineType;
    e.props["lineweight"] = look.weight;
    out.entities.push_back(std::move(e));
    return out.entities.back();
  }

  void curve(const geom2d::Curve& c, const Look& look) {
    doc::Entity& e = make(doc::curveTypeOf(c).c_str(), look);
    for (auto& [name, value] : doc::propsOf(c)) e.props[name] = std::move(value);
  }

  void stroke(const Stroke& s, const Look& look) {
    if (s.size() < 2) return;
    if (s.size() == 2) {
      if (geom2d::dist(s[0], s[1]) > 1e-9) curve(geom2d::Line{s[0], s[1]}, look);
      return;
    }
    const bool closed = s.front() == s.back();
    doc::Points v;
    for (size_t i = 0; i + closed < s.size(); ++i) v.push_back({s[i].x, s[i].y, 0});
    doc::Entity& e = make("polyline", look);
    e.props["vertices"] = std::move(v);
    e.props["closed"] = closed;
  }

  doc::Entity* area(const std::vector<Stroke>& loops, const Look& look) {
    doc::Points v;
    doc::Numbers counts;
    for (const Stroke& l : loops) {
      const size_t n = l.size() > 1 && l.front() == l.back() ? l.size() - 1 : l.size();
      if (n < 3) continue;
      for (size_t i = 0; i < n; ++i) v.push_back({l[i].x, l[i].y, 0});
      counts.push_back(double(n));
    }
    if (counts.empty()) return nullptr;
    doc::Entity& e = make("hatch", look);
    e.props["vertices"] = std::move(v);
    e.props["loops"] = std::move(counts);
    return &e;
  }

  void text(const doc::Entity& given, const Look& look) {
    doc::Entity& e = make("text", look);
    for (const auto& [name, value] : given.props) e.props[name] = value;
  }

  void marks(const std::vector<Mark>& all, EntityId layer) {
    for (const Mark& m : all) {
      // White is what other programs draw black on paper.
      const Look look{layer, m.rgba == kBlack ? 0xFFFFFFFF : m.rgba,
                      m.lineType ? std::string(draw2d::lineTypes()[m.lineType].name) : std::string("continuous"),
                      hundredths(m.weight)};
      for (const Stroke& s : m.strokes) stroke(s, look);
      for (const Polygon& f : m.fills) area(f, look);
      for (const doc::Entity& t : m.texts) text(t, look);
    }
  }

  void part(const doc::Entity& view, const PartView& p) {
    const doc::ViewMap map = doc::mapOf(view);
    const Affine m =
        Affine::translate(-map.target).then(Affine::scale(1 / map.scale, 1 / map.scale)).then(Affine::translate(map.position));
    const std::optional<Box2> window = doc::viewWindow(view);
    const bool dashed = prop<std::string>(view, "hidden_lines") == "dashed", tangent = prop<bool>(view, "tangent_edges");
    const EntityId layer = refOf(view, "layer");
    const Look thick{layer, 0, "continuous", hundredths(kThick)}, thin{layer, 0, "continuous", hundredths(kThin)},
        hidden{layer, 0, "dashed", hundredths(kThin)};
    for (const PartLine& l : p.lines) {
      if ((l.hidden && !dashed) || (l.kind == PartLine::Smooth && (!tangent || l.hidden))) continue;
      const Look& look = l.hidden ? hidden : l.kind == PartLine::Smooth ? thin : thick;
      if (l.points.empty()) {
        const geom2d::Curve c = geom2d::transform(l.curve, m);
        const Box2 b = geom2d::bounds(c);
        if (!window || (window->contains(b.min) && window->contains(b.max))) {
          curve(c, look);
          continue;
        }
      }
      Stroke s = l.stroke(opt.tolerance * map.scale);
      for (Vec2& q : s) q = m.apply(q);
      if (!window) {
        stroke(s, look);
        continue;
      }
      std::vector<Stroke> seen;
      clipStroke(s, *window, seen);
      for (const Stroke& c : seen) stroke(c, look);
    }
    const auto bodies = bodiesCut(p);
    for (const auto& cut : p.cuts) {
      std::vector<Stroke> loops;
      for (Stroke l : cut.loops) {
        for (Vec2& q : l) q = m.apply(q);
        loops.push_back(std::move(l));
      }
      if (window) {
        std::vector<Polygon> seen;
        for (const auto& f : draw2d::fillPolygons(loops)) clipFill(f, *window, seen);
        loops.clear();
        for (auto& f : seen) {
          for (auto& r : f) loops.push_back(std::move(r));
        }
      }
      Box2 b;
      for (const Stroke& l : loops) {
        for (Vec2 q : l) b.add(q);
      }
      if (b.empty()) continue;
      const auto [angle, apart] = hatchOf(bodies.at(cut.body), b);
      doc::Entity* h = area(loops, thin);
      if (!h) continue;
      // The usual pattern of parallel lines, 3.175 mm apart at 45°, with our own lines.
      h->props["pattern"] = std::string("ANSI31");
      h->props["scale"] = apart / 3.175;
      h->props["angle"] = angle - 45;
      h->props["pattern_lines"] =
          draw2d::patternNumbers({{angle, m.apply({0, 0}), geom2d::polar(angle * doc::kDegToRad + geom2d::kPi / 2, apart), {}}});
    }
  }

  void view(const doc::Entity& sheet, const doc::Entity& v, const Shown& shown) {
    const double height = prop<double>(sheet, "text_height");
    const EntityId layer = refOf(v, "layer");
    if (prop<std::string>(v, "kind") == "part") {
      if (opt.parts) {
        const auto it = opt.parts->views.find(v.id);
        if (it != opt.parts->views.end() && it->second) part(v, *it->second);
      }
    } else {
      const doc::ViewMap map = doc::mapOf(v);
      out.windows.push_back({v.id, shown.area, map.toView(shown.area.centre()), map.scale, prop<doc::Refs>(v, "hidden")});
    }
    marks(captionOf(v, shown.area, height), layer);
    if (const doc::Entity* parent = scene.find(refOf(v, "parent")); parent && doc::isSection(v)) {
      marks(cutMarks(v, *parent, height), layer);
    }
  }

  void other(const doc::Entity& sheet, const doc::Entity& given, const std::map<std::string, std::string>& texts) {
    Placed placed = placedOnSheet(scene, sheet, given, opt.parts.get());
    doc::Entity& e = placed.entity;
    if (drawnThin(scene, given)) e.props["lineweight"] = hundredths(kThin);
    if (placed.lost) e.props["colour"] = doc::Colour{plan::kProblemColour};
    const Look look{refOf(e, "layer"), prop<doc::Colour>(e, "colour").rgba, prop<std::string>(e, "linetype"),
                    prop<int64_t>(e, "lineweight")};
    std::vector<doc::Entity> said;
    if (e.type == "leader") {
      const draw2d::Marks m = draw2d::leaderMarks(e, opt.tolerance, &said);
      for (const auto& s : m.strokes) stroke(s, look);
      for (const auto& f : m.fills) area(f, look);
    } else if (e.type == "centre_mark") {
      Look own = look;
      if (prop<std::string>(e, "kind") == "line" && own.lineType.empty()) own.lineType = "center";
      for (const auto& s : draw2d::centreStrokes(e, out.dims.textHeight)) stroke(s, own);
    } else if (e.type == "table") {
      const auto full = filledIn(scene, e, opt.parts.get());
      for (const auto& s : draw2d::tableStrokes(full ? *full : e, opt.tolerance, &said)) stroke(s, look);
    } else if (e.type == "field") {
      doc::Entity t = draw2d::textEntity(draw2d::fieldText(e, nullptr, &texts), doc::vec(prop<doc::Point>(e, "position")),
                                         prop<double>(e, "height"), prop<double>(e, "rotation"), prop<std::string>(e, "halign").c_str(),
                                         prop<std::string>(e, "valign").c_str(), prop<std::string>(e, "font"));
      if (prop<double>(e, "width") > 0) t.props["fit_width"] = prop<double>(e, "width");
      if (!prop<std::string>(t, "text").empty()) said.push_back(std::move(t));
    } else {
      if (e.type == "insert") {
        doc::Strings shown;
        for (EntityId id : scene.members(refOf(e, "block"))) {
          const doc::Entity* f = scene.find(id);
          if (!f || f->type != "field") continue;
          shown.push_back(prop<std::string>(*f, "tag"));
          shown.push_back(draw2d::fieldText(*f, &prop<doc::Strings>(e, "fields"), &texts));
        }
        e.props["fields"] = std::move(shown);
      }
      out.entities.push_back(std::move(e));  // under its own id
    }
    for (const auto& t : said) text(t, look);
  }
};

}  // namespace

std::vector<SheetDrawing> asDrawings(const Scene& scene, const Options& opt, EntityId& nextId) {
  std::vector<SheetDrawing> out;
  Drawer drawer;
  for (EntityId id : sheetsOf(scene)) {
    const doc::Entity& sheet = *scene.find(id);
    SheetDrawing& s = out.emplace_back();
    s.sheet = id;
    s.name = sheet.name;
    s.paper = prop<std::string>(sheet, "paper");
    s.size = doc::sheetSize(sheet);
    s.frame = doc::sheetFrame(sheet);
    s.dims = dimStyle(scene, sheet);
    Maker maker{scene, opt, nextId, s};
    auto texts = textsOf(scene, id);
    for (const auto& [k, v] : opt.texts) texts[k] = v;
    // What is drawn, in that order.
    for (const auto& shown : drawer.draw(scene, id, opt)) {
      const doc::Entity& e = *scene.find(shown->id);
      if (e.type == "sheet") {
        maker.stroke(shown->item.parts.at(0).strokes.at(0), {0, 0xFFFFFFFF, "continuous", hundredths(kFrame)});
      } else if (e.type == "view") {
        maker.view(sheet, e, *shown);
      } else {
        maker.other(sheet, e, texts);
      }
    }
  }
  return out;
}

}  // namespace aiocad::sheet
