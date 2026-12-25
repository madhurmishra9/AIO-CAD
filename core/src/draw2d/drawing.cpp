// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/drawing.h"

#include <algorithm>
#include <cmath>

#include "document/document.h"
#include "document/geometry.h"
#include "draw2d/annotate.h"
#include "draw2d/linetypes.h"
#include "draw2d/patterns.h"
#include "draw2d/text.h"
#include "error.h"

namespace aiocad::draw2d {

using geom2d::Affine;
using geom2d::Vec2;

namespace {

constexpr int kMaxBlockDepth = 16;
const std::vector<EntityId> kNoMembers;

template <class T>
const T* prop(const doc::Entity& e, const char* name) {
  auto it = e.props.find(name);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}
double num(const doc::Entity& e, const char* n) {
  const double* v = prop<double>(e, n);
  return v ? *v : 0.0;
}

float weightOf(int64_t w, float layerWeight, const Style* byBlock) {
  if (w == -1) return layerWeight;
  if (w == -2) return byBlock ? byBlock->weight : layerWeight;
  if (w < 0) return kDefaultWeightMm;
  return static_cast<float>(w) / 100.0f;
}

void addStrokes(std::vector<Stroke>& out, const geom2d::Curve& c, double tol) {
  out.push_back(geom2d::tessellate(c, tol, 100000));
}

std::vector<Stroke> curveStrokes(const doc::Entity& e, double tol) {
  std::vector<Stroke> out;
  if (e.type == "polyline") {
    const auto pl = doc::toPolyline(e);
    Stroke s;
    for (const auto& seg : geom2d::segments(pl)) {
      auto pts = geom2d::tessellate(seg.curve, tol, 100000);
      if (seg.reversed) std::reverse(pts.begin(), pts.end());
      for (size_t i = s.empty() ? 0 : 1; i < pts.size(); ++i) s.push_back(pts[i]);
    }
    if (!s.empty()) out.push_back(std::move(s));
    return out;
  }
  const geom2d::Curve c = doc::toCurve(e);
  try {
    geom2d::validate(c);
  } catch (const Error&) {
    return out;  // a degenerate curve (e.g. mid-edit in a block): nothing to draw
  }
  addStrokes(out, c, tol);
  return out;
}

void transformStrokes(std::vector<Stroke>& strokes, const Affine& m) {
  for (auto& s : strokes) {
    for (auto& p : s) p = m.apply(p);
  }
}

void drawInto(const Scene& scene, const doc::Entity& e, const DrawOptions& opt, const Affine& m, double scale,
              const Style* byBlock, EntityId insertLayer, int depth, Item& out, const doc::Strings* fields = nullptr);
void addPart(Item& out, EntityId layer, const Style& style, std::vector<Stroke> strokes, std::vector<Polygon> fills,
             bool wide = false);

// The dashes of a line along `path`, in mm (empty: it has none, or far too many).
std::vector<Stroke> dashesOf(const Stroke& path, const LineType& type, double scale, double width) {
  std::vector<Stroke> out;
  const double repeat = type.length() * scale;
  double total = 0;
  for (size_t i = 0; i + 1 < path.size(); ++i) total += geom2d::dist(path[i], path[i + 1]);
  if (type.pattern.empty() || !(repeat > 0) || total / repeat * double(type.pattern.size()) > double(kMaxWideDashes)) {
    return out;
  }
  // A dot is as long as it is wide, if the gaps leave room for that.
  double dot = width;
  for (float x : type.pattern) {
    if (x < 0) dot = std::min(dot, -double(x) * scale / 2);
  }
  // Along the path: the point at a distance, and the corners up to it.
  size_t i = 0;
  double before = 0;  // the length up to path[i]
  auto advance = [&](double to, Stroke* corners) {
    while (i + 1 < path.size()) {
      const double len = geom2d::dist(path[i], path[i + 1]);
      if (before + len >= to) return path[i] + (path[i + 1] - path[i]) * (len > 0 ? (to - before) / len : 0);
      before += len;
      ++i;
      if (corners) corners->push_back(path[i]);
    }
    return path.back();
  };
  double at = 0;
  for (size_t k = 0; at < total; k = (k + 1) % type.pattern.size()) {
    const double x = type.pattern[k] * scale;
    if (x < 0) {
      at -= x;
      continue;
    }
    // A dot sits in the gap that follows it.
    const double end = std::min(total, at + (x > 0 ? x : dot));
    Stroke dash{advance(at, nullptr)};
    dash.push_back(advance(end, &dash));
    out.push_back(std::move(dash));
    at += x;
  }
  return out;
}


}  // namespace

// ------------------------------------------------------------------ scene

void Scene::put(const doc::Entity& e) {
  erase(e.id);
  if (const doc::Ref* owner = prop<doc::Ref>(e, "owner"); owner && owner->id != doc::kNoEntity) {
    auto& m = members_[owner->id];
    m.insert(std::lower_bound(m.begin(), m.end(), e.id), e.id);
  }
  entities_[e.id] = e;
}

void Scene::erase(EntityId id) {
  auto it = entities_.find(id);
  if (it == entities_.end()) return;
  if (const doc::Ref* owner = prop<doc::Ref>(it->second, "owner"); owner && owner->id != doc::kNoEntity) {
    auto m = members_.find(owner->id);
    if (m != members_.end()) {
      m->second.erase(std::remove(m->second.begin(), m->second.end(), id), m->second.end());
      if (m->second.empty()) members_.erase(m);
    }
  }
  entities_.erase(it);
}

const doc::Entity* Scene::find(EntityId id) const {
  auto it = entities_.find(id);
  return it == entities_.end() ? nullptr : &it->second;
}

const std::vector<EntityId>& Scene::members(EntityId block) const {
  auto it = members_.find(block);
  return it == members_.end() ? kNoMembers : it->second;
}

// ------------------------------------------------------------------ style

Style styleOf(const Scene& scene, const doc::Entity& e, const Style* byBlock) {
  Style s;
  const doc::Ref* lref = prop<doc::Ref>(e, "layer");
  const doc::Entity* layer = lref ? scene.find(lref->id) : nullptr;
  const bool onLayer0 = !lref || lref->id == doc::kDefaultLayer;
  uint32_t layerColour = 0xFFFFFFFF;
  float layerWeight = kDefaultWeightMm;
  std::string_view layerType = "continuous";
  if (layer) {
    if (const auto* c = prop<doc::Colour>(*layer, "colour")) layerColour = c->rgba;
    if (const auto* w = prop<int64_t>(*layer, "lineweight")) layerWeight = weightOf(*w, kDefaultWeightMm, nullptr);
    if (const auto* t = prop<std::string>(*layer, "linetype")) layerType = *t;
  }
  // Inside a block, entities on layer 0 with "by layer" settings take the insert's (AutoCAD).
  const bool inherit = byBlock && onLayer0;
  const doc::Colour* colour = prop<doc::Colour>(e, "colour");
  if (colour && colour->rgba != 0) {
    s.rgba = colour->rgba;
  } else {
    s.rgba = inherit ? byBlock->rgba : layerColour;
  }
  const int64_t* w = prop<int64_t>(e, "lineweight");
  s.weight = weightOf(w ? *w : -1, inherit ? byBlock->weight : layerWeight, byBlock);
  const std::string* lt = prop<std::string>(e, "linetype");
  if (lt && !lt->empty()) {
    s.lineType = lineTypeIndex(*lt);
  } else {
    s.lineType = inherit ? byBlock->lineType : lineTypeIndex(layerType);
  }
  if (const bool* cons = prop<bool>(e, "construction"); cons && *cons) {
    s.lineType = constructionLineType();
    s.rgba = (s.rgba & 0xFFFFFF00u) | 0x99u;
  }
  return s;
}

// ------------------------------------------------------------------ text

Marks textMarks(const doc::Entity& e, double tol) {
  Marks out;
  const std::string* text = prop<std::string>(e, "text");
  const double height = num(e, "height");
  if (!text || text->empty() || !(height > 0)) return out;
  const std::string* fontName = prop<std::string>(e, "font");
  const std::string font = fontName ? *fontName : "standard";
  const double scale = height / StrokeFont::kCapHeight;
  const double ftol = std::max(tol / scale, 1e-3);

  // Lines: "\n" always; MTEXT paragraphs ("\P") in multi-line text.
  std::u32string all = utf32(*text);
  const bool* multi = prop<bool>(e, "multiline");
  std::vector<std::u32string> lines(1);
  for (size_t i = 0; i < all.size(); ++i) {
    if (all[i] == U'\n') {
      lines.emplace_back();
    } else if (multi && *multi && all[i] == U'\\' && i + 1 < all.size() && (all[i + 1] == U'P' || all[i + 1] == U'p')) {
      lines.emplace_back();
      ++i;
    } else if (all[i] != U'\r') {
      lines.back().push_back(all[i]);
    }
  }
  // Multi-line text with a width wraps at spaces.
  const double wrap = num(e, "width") / scale;
  if (multi && *multi && wrap > 0) {
    std::vector<std::u32string> wrapped;
    for (const auto& line : lines) {
      std::u32string cur;
      size_t start = 0;
      while (start <= line.size()) {
        size_t sp = line.find(U' ', start);
        if (sp == std::u32string::npos) sp = line.size();
        const std::u32string word = line.substr(start, sp - start);
        const std::u32string tryLine = cur.empty() ? word : cur + U' ' + word;
        if (!cur.empty() && lineWidth(font, tryLine) > wrap) {
          wrapped.push_back(cur);
          cur = word;
        } else {
          cur = tryLine;
        }
        start = sp + 1;
      }
      wrapped.push_back(cur);
    }
    lines = std::move(wrapped);
  }

  const std::string* ha = prop<std::string>(e, "halign");
  const std::string* va = prop<std::string>(e, "valign");
  const double spacing = lineSpacing(font, lines);
  const double n = static_cast<double>(lines.size());
  double dy = 0;  // shift of the whole block, font units
  if (va) {
    if (*va == "top") {
      dy = -StrokeFont::kCapHeight;
    } else if (*va == "middle") {
      dy = -(StrokeFont::kCapHeight - (n - 1) * spacing) / 2;
    } else if (*va == "bottom") {
      dy = (n - 1) * spacing + StrokeFont::kCapHeight / 3;  // the descender
    }
  }
  const double rot = num(e, "rotation") * doc::kDegToRad;
  const Vec2 at = doc::vec(*prop<doc::Point>(e, "position"));
  const Affine m = Affine::scale(scale, scale).then(Affine::rotate(rot)).then(Affine::translate(at));
  for (size_t i = 0; i < lines.size(); ++i) {
    Marks ls;
    const double w = layoutLine(font, lines[i], ftol, &ls);
    double dx = 0;
    if (ha && *ha == "center") dx = -w / 2;
    if (ha && *ha == "right") dx = -w;
    const Vec2 off{dx, dy - static_cast<double>(i) * spacing};
    for (auto& s : ls.strokes) {
      for (auto& p : s) p = m.apply(p + off);
    }
    for (auto& f : ls.fills) {
      for (auto& r : f) {
        for (auto& p : r) p = m.apply(p + off);
      }
    }
    out.append(std::move(ls));
  }
  return out;
}

// ------------------------------------------------------------------ entities

namespace {

void drawInto(const Scene& scene, const doc::Entity& e, const DrawOptions& opt, const Affine& m, double scale,
              const Style* byBlock, EntityId insertLayer, int depth, Item& out, const doc::Strings* fields) {
  Style style = styleOf(scene, e, byBlock);
  const doc::Ref* lref = prop<doc::Ref>(e, "layer");
  EntityId layer = lref ? lref->id : doc::kDefaultLayer;
  if (byBlock && layer == doc::kDefaultLayer) layer = insertLayer;
  // Tolerances are in the entity's own space: inside a scaled block they shrink.
  const double tol = opt.tolerance / std::max(scale, 1e-12);

  std::vector<Stroke> strokes;
  const auto marks = [&](Marks made) {
    strokes = std::move(made.strokes);
    for (auto& f : made.fills) {
      transformStrokes(f, m);
      for (Vec2 q : f[0]) out.bounds.add(q);
    }
    if (!made.fills.empty()) addPart(out, layer, style, {}, std::move(made.fills), true);
  };
  if (doc::isCurveType(e.type)) {
    strokes = curveStrokes(e, tol);
  } else if (e.type == "point") {
    const Vec2 p = doc::vec(*prop<doc::Point>(e, "position"));
    const double r = opt.pointSize / std::max(scale, 1e-12);
    strokes = {{p - Vec2{r, 0}, p + Vec2{r, 0}}, {p - Vec2{0, r}, p + Vec2{0, r}}};
  } else if (e.type == "text") {
    marks(textMarks(e, tol));
  } else if (e.type == "insert") {
    if (depth >= kMaxBlockDepth) return;
    const doc::Ref* bref = prop<doc::Ref>(e, "block");
    const doc::Entity* block = bref ? scene.find(bref->id) : nullptr;
    if (!block) return;
    const Vec2 base = doc::vec(*prop<doc::Point>(*block, "base"));
    const double sx = num(e, "scale_x"), sy = num(e, "scale_y");
    const Affine local = Affine::translate(-base)
                             .then(Affine::scale(sx, sy))
                             .then(Affine::rotate(num(e, "rotation") * doc::kDegToRad))
                             .then(Affine::translate(doc::vec(*prop<doc::Point>(e, "position"))));
    const Affine total = local.then(m);
    const double s = scale * std::max(std::abs(sx), std::abs(sy));
    for (EntityId id : scene.members(block->id)) {
      if (const doc::Entity* member = scene.find(id)) {
        drawInto(scene, *member, opt, total, s, &style, layer, depth + 1, out, prop<doc::Strings>(e, "fields"));
      }
    }
    return;
  } else if (e.type == "dimension") {
    const DimStyle usual = opt.dims ? *opt.dims : DimStyle::of(scene.find(doc::kDocumentEntity));
    marks(dimensionMarks(e, dimStyleOf(e, usual, [&](EntityId id) { return scene.find(id); }), tol));
  } else if (e.type == "field") {
    marks(fieldMarks(e, fields, opt.texts, tol));
  } else if (e.type == "table") {
    marks(tableMarks(e, tol));
  } else if (e.type == "centre_mark") {
    const DimStyle dims = opt.dims ? *opt.dims : DimStyle::of(scene.find(doc::kDocumentEntity));
    strokes = centreStrokes(e, dims.textHeight);
    const std::string* lt = prop<std::string>(e, "linetype");
    if (*prop<std::string>(e, "kind") == "line" && (!lt || lt->empty())) {
      style.lineType = lineTypeIndex("center");
    }
  } else if (e.type == "leader") {
    marks(leaderMarks(e, tol));
  } else if (e.type == "image") {
    const Affine own = Affine::rotate(num(e, "rotation") * doc::kDegToRad).then(Affine::translate(doc::vec(*prop<doc::Point>(e, "position")))).then(m);
    const double w = num(e, "width"), h = num(e, "height");
    Placed p;
    p.media = *prop<std::string>(e, "media");
    p.layer = layer;
    p.opacity = float(num(e, "opacity"));
    p.at = own.apply({0, 0});
    p.along = own.applyVector({w, 0});
    p.up = own.applyVector({0, h});
    p.outline = {p.at, p.at + p.along, p.at + p.along + p.up, p.at + p.up};
    for (Vec2 q : p.outline) out.bounds.add(q);
    Part frame{layer, style, {p.outline}, {}, false, true};
    frame.strokes[0].push_back(p.at);
    frame.style.weight = 0;
    out.parts.push_back(std::move(frame));
    if (!p.media.empty()) out.pictures.push_back(std::move(p));
    return;
  } else if (e.type == "hatch") {
    std::vector<Stroke> loops = hatchLoops(e, tol);
    transformStrokes(loops, m);
    std::vector<Polygon> area = fillPolygons(loops);
    if (area.empty()) return;
    for (const auto& p : area) {
      for (Vec2 q : p[0]) out.bounds.add(q);
    }
    const std::string* pattern = prop<std::string>(e, "pattern");
    const doc::Numbers* lines = prop<doc::Numbers>(e, "pattern_lines");
    Style st = style;
    // Stored pattern lines (DXF) are drawn as stored; otherwise a named pattern at the hatch's
    // scale and angle. An unknown name with no lines shows as a tint.
    std::vector<PatternFamily> families;
    const bool patterned = pattern && *pattern != "SOLID";
    if (patterned && lines && !lines->empty()) {
      families = parsePatternLines(*lines);
    } else if (patterned) {
      if (const HatchPattern* hp = hatchPattern(*pattern)) {
        const double sc = num(e, "scale");
        families = placed(hp->families, sc > 0 ? sc : 1.0, num(e, "angle"));
      }
    }
    if (patterned && families.empty()) {
      out.simplified = true;
      st.rgba = (st.rgba & 0xFFFFFF00u) | std::min<uint32_t>(st.rgba & 0xFF, kTintAlpha);
      addPart(out, layer, st, {}, std::move(area));
      return;
    }
    if (patterned) {
      // In world units: through a block they move with it.
      for (auto& f : families) {
        const Vec2 dir = m.applyVector(geom2d::polar(f.angle * doc::kDegToRad));
        f.angle = geom2d::angleOf(dir) / doc::kDegToRad;
        f.base = m.apply(f.base);
        f.offset = m.applyVector(f.offset);
        const double k = geom2d::norm(dir);
        for (double& x : f.dashes) x *= k;
      }
      if (!patternStrokes(area, families, kMaxPatternSegments, strokes)) {
        strokes.clear();
        out.simplified = true;
        st.rgba = (st.rgba & 0xFFFFFF00u) | std::min<uint32_t>(st.rgba & 0xFF, kTintAlpha);
        addPart(out, layer, st, {}, std::move(area));
        return;
      }
      for (const auto& s : strokes) {
        for (Vec2 q : s) out.bounds.add(q);
      }
      addPart(out, layer, st, std::move(strokes), {});
      return;
    }
    addPart(out, layer, st, {}, std::move(area));  // SOLID
    return;
  } else {
    return;  // blocks, raw DXF, settings, plan objects
  }
  if (strokes.empty()) return;
  const double width = e.type == "polyline" ? num(e, "width") : 0;
  if (width > 0 && style.lineType != constructionLineType()) {
    // The area the line covers and, so that it shows however far it is zoomed out, a thin line
    // along its middle. The width is the line's own: the line weight doesn't apply.
    const bool* closed = prop<bool>(e, "closed");
    auto dashes = dashesOf(strokes[0], lineTypes()[style.lineType], opt.ltscale / std::max(scale, 1e-12), width);
    std::vector<Polygon> area = dashes.empty() ? widePolygons(strokes, closed && *closed, width)
                                               : widePolygons(dashes, false, width);
    for (auto& p : area) {
      transformStrokes(p, m);
      for (Vec2 q : p[0]) out.bounds.add(q);
    }
    transformStrokes(strokes, m);
    Style st = style;
    st.weight = 0;
    addPart(out, layer, st, std::move(strokes), std::move(area), true);
    return;
  }
  transformStrokes(strokes, m);
  for (const auto& st : strokes) {
    for (Vec2 p : st) out.bounds.add(p);
  }
  addPart(out, layer, style, std::move(strokes), {});
}

// Merges into a part with the same layer and style.
void addPart(Item& out, EntityId layer, const Style& style, std::vector<Stroke> strokes, std::vector<Polygon> fills,
             bool wide) {
  for (auto& part : out.parts) {
    if (part.layer == layer && part.style == style && part.wide == wide && !part.frame) {
      for (auto& st : strokes) part.strokes.push_back(std::move(st));
      for (auto& f : fills) part.fills.push_back(std::move(f));
      return;
    }
  }
  out.parts.push_back({layer, style, std::move(strokes), std::move(fills), wide});
}

}  // namespace

Vec2 Placed::uv(Vec2 p) const {
  const Vec2 d = p - at;
  const double det = geom2d::cross(along, up);
  if (det == 0) return {};
  return {geom2d::cross(d, up) / det, geom2d::cross(along, d) / det};
}

Item draw(const Scene& scene, const doc::Entity& e, const DrawOptions& opt) {
  Item out;
  out.id = e.id;
  drawInto(scene, e, opt, Affine{}, 1.0, nullptr, doc::kDefaultLayer, 0, out);
  return out;
}

// ------------------------------------------------------------------ meshes

void LineMesh::append(const Stroke& s) {
  if (s.empty()) return;
  double along = 0;
  auto local = [&](Vec2 p) { return Vec2{p.x - origin.x, p.y - origin.y}; };
  auto quad = [&](Vec2 a, Vec2 b, double l0, double l1) {
    Vec2 la = local(a), lb = local(b);
    if (la == lb) lb.x += 1e-4;  // a dot: any direction; the caps make it square
    const auto base = static_cast<uint32_t>(vertices.size());
    const float ax = static_cast<float>(la.x), ay = static_cast<float>(la.y);
    const float bx = static_cast<float>(lb.x), by = static_cast<float>(lb.y);
    const float f0 = static_cast<float>(l0), f1 = static_cast<float>(l1);
    // Left and right of a→b at a, then at b ("left" at b is side -1: its direction is reversed).
    vertices.push_back({ax, ay, bx, by, +1, f0});
    vertices.push_back({ax, ay, bx, by, -1, f0});
    vertices.push_back({bx, by, ax, ay, -1, f1});
    vertices.push_back({bx, by, ax, ay, +1, f1});
    indices.insert(indices.end(), {base, base + 1, base + 2, base + 1, base + 3, base + 2});
  };
  if (s.size() == 1) {
    quad(s[0], s[0], 0, 0);
    bounds.add(s[0]);
    return;
  }
  for (size_t i = 0; i + 1 < s.size(); ++i) {
    const double len = geom2d::dist(s[i], s[i + 1]);
    quad(s[i], s[i + 1], along, along + len);
    along += len;
    bounds.add(s[i]);
  }
  bounds.add(s.back());
}

std::map<BatchKey, FillMesh> batchFills(const std::vector<const Item*>& items, Vec2 origin) {
  std::map<BatchKey, FillMesh> out;
  for (const Item* it : items) {
    for (const Part& p : it->parts) {
      if (p.fills.empty()) continue;
      auto [m, inserted] = out.try_emplace(BatchKey{p.layer, p.style});
      if (inserted) m->second.origin = origin;
      for (const auto& f : p.fills) m->second.append(f);
    }
  }
  return out;
}

std::vector<Stroke> hatchLoops(const doc::Entity& e, double tol) {
  std::vector<Stroke> out;
  const doc::Points* v = prop<doc::Points>(e, "vertices");
  const doc::Numbers* loops = prop<doc::Numbers>(e, "loops");
  if (!v || !loops) return out;
  size_t at = 0;
  for (double n : *loops) {
    const size_t count = size_t(n);
    if (at + count > v->size()) break;
    geom2d::Polyline pl;
    pl.closed = true;
    for (size_t i = at; i < at + count; ++i) pl.vertices.push_back({{(*v)[i].x, (*v)[i].y}, (*v)[i].w});
    at += count;
    Stroke s;
    for (const auto& seg : geom2d::segments(pl)) {
      auto pts = geom2d::tessellate(seg.curve, tol, 100000);
      if (seg.reversed) std::reverse(pts.begin(), pts.end());
      for (size_t i = s.empty() ? 0 : 1; i < pts.size(); ++i) s.push_back(pts[i]);
    }
    if (s.size() > 1 && s.front() == s.back()) s.pop_back();
    if (s.size() >= 3) out.push_back(std::move(s));
  }
  return out;
}

std::map<BatchKey, LineMesh> batch(const std::vector<const Item*>& items, Vec2 origin) {
  std::map<BatchKey, LineMesh> out;
  for (const Item* it : items) {
    for (const Part& p : it->parts) {
      auto [m, inserted] = out.try_emplace(BatchKey{p.layer, p.style});
      if (inserted) m->second.origin = origin;
      for (const auto& s : p.strokes) m->second.append(s);
    }
  }
  return out;
}

}  // namespace aiocad::draw2d
