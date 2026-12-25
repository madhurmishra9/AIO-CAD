// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/drawing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include <clipper2/clipper.h>

#include "document/document.h"
#include "document/geometry.h"
#include "document/schema.h"
#include "draw2d/linetypes.h"
#include "draw2d/patterns.h"
#include "plan/dimensions.h"
#include "plan/roof.h"
#include "plan/stairs.h"

namespace aiocad::plan {

namespace C = Clipper2Lib;
using draw2d::Item;
using draw2d::Part;
using draw2d::Stroke;
using draw2d::Style;
using geom2d::cross;
using geom2d::dot;
using geom2d::perp;

namespace {

// Line weights (mm): cut walls and columns heavy, symbols medium, text and swings light.
constexpr float kCut = 0.5f, kPlot = 0.35f, kSymbol = 0.25f, kLight = 0.18f;
// Fill alphas: wall poché reads mid grey under black face lines; columns darker.
constexpr uint32_t kWallFillAlpha = 0x59, kColumnFillAlpha = 0xA6;

constexpr double kScale = 1000.0;  // Clipper2: 1 µm

template <class T>
const T* prop(const doc::Entity& e, const char* k) {
  auto it = e.props.find(k);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}
double num(const doc::Entity* e, const char* k, double def) {
  const double* v = e ? prop<double>(*e, k) : nullptr;
  return v ? *v : def;
}
std::string str(const doc::Entity* e, const char* k, std::string def = {}) {
  const std::string* v = e ? prop<std::string>(*e, k) : nullptr;
  return v ? *v : def;
}
EntityId layerOf(const doc::Entity& e) {
  const doc::Ref* r = prop<doc::Ref>(e, "layer");
  return r ? r->id : doc::kDefaultLayer;
}

C::Path64 toC(const Ring& r) {
  C::Path64 p;
  for (Vec2 v : r) p.emplace_back(std::llround(v.x * kScale), std::llround(v.y * kScale));
  return p;
}
Ring fromC(const C::Path64& p) {
  Ring r;
  for (const auto& v : p) r.push_back({double(v.x) / kScale, double(v.y) / kScale});
  return r;
}

void collect(const C::PolyPath64& node, std::vector<draw2d::Polygon>& out) {
  for (const auto& child : node) {
    draw2d::Polygon p{fromC(child->Polygon())};
    for (const auto& hole : *child) {
      p.push_back(fromC(hole->Polygon()));
      collect(*hole, out);
    }
    out.push_back(std::move(p));
  }
}

Stroke closed(Ring r) {
  if (!r.empty()) r.push_back(r.front());
  return r;
}

double segDist(Vec2 p, Vec2 a, Vec2 b) {
  const Vec2 ab = b - a;
  const double l2 = dot(ab, ab);
  const double t = l2 > 0 ? std::clamp(dot(p - a, ab) / l2, 0.0, 1.0) : 0.0;
  return geom2d::dist(p, a + ab * t);
}

// Inside or within `tol` of the ring.
bool near(const Ring& r, Vec2 p, double tol) {
  if (contains(r, p)) return true;
  for (size_t i = 0, n = r.size(); i < n; ++i) {
    if (segDist(p, r[i], r[(i + 1) % n]) <= tol) return true;
  }
  return false;
}

// A Draft entity of `type` with every property at its default.
doc::Entity blank(const char* type) {
  doc::Entity e;
  e.type = type;
  if (const doc::TypeSpec* t = doc::findType(type)) {
    for (const auto& p : t->props) e.props[p.name] = p.def;
  }
  return e;
}

uint32_t opaque(uint32_t rgba) {
  // A translucent colour as it shows over white paper.
  const double a = double(rgba & 0xFF) / 255;
  auto mix = [&](int shift) {
    const double c = double((rgba >> shift) & 0xFF);
    return uint32_t(std::lround(c * a + 255 * (1 - a))) << shift;
  };
  return mix(24) | mix(16) | mix(8) | 0xFF;
}

struct Builder {
  Item item;
  draw2d::SnapGeometry snap;
  std::vector<Converted>* rec = nullptr;
  const char* standard = "0";
  EntityId from = 0;

  doc::Entity& add(doc::Entity e, EntityId layer, const Style& st) {
    e.props["layer"] = doc::Ref{layer};
    e.props["colour"] = doc::Colour{opaque(st.rgba)};
    if (e.props.count("lineweight")) {
      e.props["lineweight"] = int64_t(std::lround(st.weight * 100));
      const auto& types = doc::lineTypes();
      e.props["linetype"] = st.lineType < types.size() ? types[st.lineType] : std::string("continuous");
    }
    rec->push_back({std::move(e), standard, from});
    return rec->back().entity;
  }
  Part& part(EntityId layer, const Style& st, bool letters = false) {
    for (auto& p : item.parts) {
      if (p.layer == layer && p.style == st && p.wide == letters) return p;
    }
    item.parts.push_back({layer, st, {}, {}, letters});
    return item.parts.back();
  }
  void stroke(EntityId layer, const Style& st, Stroke s) {
    if (s.size() < 1) return;
    for (Vec2 v : s) item.bounds.add(v);
    part(layer, st).strokes.push_back(std::move(s));
  }
  void line(EntityId layer, const Style& st, Vec2 a, Vec2 b, bool snaps = true) {
    stroke(layer, st, {a, b});
    if (snaps && !(a == b)) snap.curves.push_back(geom2d::Line{a, b});
    if (rec && !(a == b)) {
      doc::Entity e = blank("line");
      e.props["start"] = doc::Point{a.x, a.y};
      e.props["end"] = doc::Point{b.x, b.y};
      add(std::move(e), layer, st);
    }
  }
  // A closed outline.
  void outline(EntityId layer, const Style& st, const Ring& r) {
    if (r.size() < 2) return;
    stroke(layer, st, closed(r));
    if (rec) {
      doc::Entity e = blank("polyline");
      doc::Points v;
      for (Vec2 p : r) v.push_back({p.x, p.y, 0});
      e.props["vertices"] = std::move(v);
      e.props["closed"] = true;
      add(std::move(e), layer, st);
    }
  }
  void hatch(EntityId layer, const Style& st, const draw2d::Polygon& p, const std::string& pattern, double scale) {
    if (!rec || p.empty() || p[0].size() < 3) return;
    doc::Entity e = blank("hatch");
    doc::Points v;
    doc::Numbers loops;
    for (const Ring& r : p) {
      if (r.size() < 3) continue;
      for (Vec2 q : r) v.push_back({q.x, q.y, 0});
      loops.push_back(double(r.size()));
    }
    e.props["vertices"] = std::move(v);
    e.props["loops"] = std::move(loops);
    e.props["pattern"] = pattern;
    e.props["scale"] = scale;
    add(std::move(e), layer, st);
  }
  // Drawn only: what they are of is recorded as itself.
  void marks(EntityId layer, const Style& st, draw2d::Marks m) {
    for (auto& s : m.strokes) stroke(layer, st, std::move(s));
    for (auto& f : m.fills) {
      for (Vec2 v : f[0]) item.bounds.add(v);
      part(layer, st, true).fills.push_back(std::move(f));
    }
  }
  void fill(EntityId layer, const Style& st, draw2d::Polygon p) {
    if (p.empty() || p[0].size() < 3) return;
    for (Vec2 v : p[0]) item.bounds.add(v);
    hatch(layer, st, p, "SOLID", 1);
    part(layer, st).fills.push_back(std::move(p));
  }
  void arc(EntityId layer, const Style& st, const geom2d::Arc& a, double tol) {
    stroke(layer, st, geom2d::tessellate(a, tol, 4096));
    snap.curves.push_back(a);
    if (rec) {
      doc::Entity e = blank("arc");
      e.props["centre"] = doc::Point{a.c.x, a.c.y};
      e.props["radius"] = a.r;
      e.props["start_angle"] = a.start / doc::kDegToRad;
      e.props["end_angle"] = a.end / doc::kDegToRad;
      add(std::move(e), layer, st);
    }
  }
  void circle(EntityId layer, const Style& st, Vec2 c, double r, double tol) {
    stroke(layer, st, geom2d::tessellate(geom2d::Circle{c, r}, tol, 4096));
    if (rec) {
      doc::Entity e = blank("circle");
      e.props["centre"] = doc::Point{c.x, c.y};
      e.props["radius"] = r;
      add(std::move(e), layer, st);
    }
  }
  // Centred text (a room label, the N of a north arrow).
  void text(EntityId layer, const Style& st, const std::string& s, Vec2 at, double height, double tol);
};

Style weighted(Style s, float w) {
  s.weight = w;
  s.lineType = 0;
  return s;
}
Style filled(Style s, uint32_t alpha) {
  s.rgba = (s.rgba & 0xFFFFFF00u) | std::min<uint32_t>(s.rgba & 0xFF, alpha);
  s.weight = 0;
  s.lineType = 0;
  return s;
}
Style dashed(Style s, float w) {
  s.weight = w;
  s.lineType = draw2d::lineTypeIndex("dashed");
  return s;
}

// A text entity centred on `at`.
doc::Entity textEntity(const std::string& text, Vec2 at, double height) {
  doc::Entity t = blank("text");
  t.props["position"] = doc::Point{at.x, at.y};
  t.props["height"] = height;
  t.props["rotation"] = 0.0;
  t.props["text"] = text;
  t.props["multiline"] = text.find('\n') != std::string::npos;
  t.props["halign"] = std::string("center");
  t.props["valign"] = std::string("middle");
  t.props["font"] = std::string("standard");
  t.props["width"] = 0.0;
  return t;
}

void Builder::text(EntityId layer, const Style& st, const std::string& s, Vec2 at, double height, double tol) {
  doc::Entity t = textEntity(s, at, height);
  // Strokes as before: one line of text per line, as a single-line text draws it.
  doc::Entity drawn = t;
  drawn.props["multiline"] = false;
  marks(layer, st, draw2d::textMarks(drawn, tol));
  if (rec) add(std::move(t), layer, st);
}

// A ring pushed inwards by a distance per edge (edge i runs from vertex i to i + 1), the
// corners where neighbouring offset edges cross. The ring is anticlockwise.
Ring inset(const Ring& r, const std::vector<double>& by) {
  const size_t n = r.size();
  std::vector<std::pair<Vec2, Vec2>> lines;  // point, direction
  for (size_t i = 0; i < n; ++i) {
    const Vec2 a = r[i], b = r[(i + 1) % n];
    const Vec2 d = geom2d::unit(b - a);
    lines.push_back({a + perp(d) * by[i], d});
  }
  Ring out;
  for (size_t i = 0; i < n; ++i) {
    const auto& [p, d] = lines[(i + n - 1) % n];
    const auto& [q, e] = lines[i];
    const double den = cross(d, e);
    if (std::abs(den) < 1e-9) {
      out.push_back(q);
    } else {
      out.push_back(p + d * (cross(q - p, e) / den));
    }
  }
  return out;
}

void drawOpening(Builder& b, const Opening& o, const OpeningGeometry& og, const Wall& w, const WallGeometry& g,
                 EntityId layer, const Style& base, double tol) {
  const Vec2 S = w.start, u = g.u, n = g.n;
  auto at = [&](double t, double across) { return S + u * t + n * across; };
  const double T = g.left - g.right;
  if (!og.fits) {
    // Where it would go, dashed in the problem colour.
    Style st = dashed(base, kSymbol);
    st.rgba = kProblemColour;
    const double from = o.offset - o.width / 2, to = o.offset + o.width / 2;
    b.outline(layer, st, {at(from, g.right), at(to, g.right), at(to, g.left), at(from, g.left)});
    return;
  }
  const Style sym = weighted(base, kSymbol), light = weighted(base, kLight);
  const double from = og.from, to = og.to;
  // The wall's faces across the opening (sills), for windows and ventilators.
  auto faces = [&] {
    b.line(layer, sym, at(from, g.left), at(to, g.left));
    b.line(layer, sym, at(from, g.right), at(to, g.right));
  };
  const double frame = std::min(o.frame, o.width / 4);
  if (o.kind == "door" || o.kind == "double_door") {
    const double faceOff = o.openLeft ? g.left : g.right;
    const Vec2 side = o.openLeft ? n : -n;
    auto leaf = [&](double hingeT, double closedT) {
      const Vec2 h = at(hingeT, faceOff), c = at(closedT, faceOff);
      const double len = std::abs(closedT - hingeT);
      if (len <= 0) return;
      const Vec2 open = h + side * len;
      b.line(layer, sym, h, open);
      const double a0 = geom2d::angleOf(open - h), a1 = geom2d::angleOf(c - h);
      // The quarter turn between the open leaf and the closed position.
      const bool ccw = cross(open - h, c - h) > 0;
      b.arc(layer, light, geom2d::Arc{h, len, ccw ? a0 : a1, ccw ? a1 : a0}, tol);
    };
    const double a = from + frame, z = to - frame;
    if (o.kind == "double_door") {
      const double mid = (a + z) / 2;
      leaf(a, mid);
      leaf(z, mid);
    } else if (o.hingeAtEnd) {
      leaf(z, a);
    } else {
      leaf(a, z);
    }
  } else if (o.kind == "sliding_door" || o.kind == "sliding_window") {
    if (o.kind == "sliding_window") faces();
    const double a = from + frame, z = to - frame, mid = (a + z) / 2, lap = std::min(50.0, (z - a) / 8);
    b.line(layer, sym, at(a, g.right + T / 3), at(mid + lap, g.right + T / 3));
    b.line(layer, sym, at(mid - lap, g.right + 2 * T / 3), at(z, g.right + 2 * T / 3));
  } else if (o.kind == "opening") {
    // An opening without a door: the head shown dashed along both faces.
    const Style head = dashed(base, kLight);
    b.line(layer, head, at(from, g.left), at(to, g.left), false);
    b.line(layer, head, at(from, g.right), at(to, g.right), false);
  } else if (o.kind == "fixed_window") {
    faces();
    b.line(layer, light, at(from, g.right + T / 2), at(to, g.right + T / 2));
  } else if (o.kind == "ventilator") {
    faces();
    b.line(layer, light, at(from, g.left), at(to, g.right), false);
    b.line(layer, light, at(from, g.right), at(to, g.left), false);
  } else {  // window: sills and two glass lines
    faces();
    const double gl = std::min(T / 8, 20.0);
    b.line(layer, light, at(from, g.right + T / 2 - gl), at(to, g.right + T / 2 - gl));
    b.line(layer, light, at(from, g.right + T / 2 + gl), at(to, g.right + T / 2 + gl));
  }
}

constexpr double kCutPlane = 1200;  // what is higher is dashed

// The steps' front edges and the outline, with an arrow along the way. From above ("DN"), it points
// the other way.
void drawStair(Builder& b, const StairGeometry& g, EntityId layer, const Style& base, double cut, const char* word,
               double scale, double tol) {
  const Style solid = weighted(base, kSymbol), light = weighted(base, kLight), hidden = dashed(base, kLight);
  const bool down = word[0] == 'D';
  for (const Region& r : g.outline) {
    for (size_t i = 0, n = r.outer.size(); i < n; ++i) {
      const Vec2 a = r.outer[i], c = r.outer[(i + 1) % n];
      b.line(layer, down ? light : solid, a, c, !down);
    }
  }
  for (size_t i = 1; i < g.steps.size(); ++i) {
    const Step& s = g.steps[i];
    // The front edge: the one that faces the way down.
    const size_t n = s.ring.size();
    size_t front = 0;
    double most = -HUGE_VAL;
    Vec2 d = s.ahead;
    if (s.landing) d = g.steps[i - 1].ahead;
    for (size_t k = 0; k < n; ++k) {
      const Vec2 e = geom2d::unit(s.ring[(k + 1) % n] - s.ring[k]), out{e.y, -e.x};
      if (-dot(out, d) > most) most = -dot(out, d), front = k;
    }
    b.line(layer, s.top <= cut ? light : hidden, s.ring[front], s.ring[(front + 1) % n], !down);
  }
  // A landing's far edge, where the next flight starts.
  for (size_t i = 0; i + 1 < g.steps.size(); ++i) {
    if (!g.steps[i].landing) continue;
    const Step& s = g.steps[i + 1];
    const size_t n = s.ring.size();
    for (size_t k = 0; k < n; ++k) {
      const Vec2 e = geom2d::unit(s.ring[(k + 1) % n] - s.ring[k]), out{e.y, -e.x};
      if (dot(out, s.ahead) < -0.99) b.line(layer, s.top <= cut ? light : hidden, s.ring[k], s.ring[(k + 1) % n], !down);
    }
  }
  std::vector<Vec2> path = g.path;
  if (path.size() < 2) return;
  if (down) std::reverse(path.begin(), path.end());
  const double head = 1.5 * scale, tail = 2.5 * scale;
  for (size_t i = 0; i + 1 < path.size(); ++i) b.line(layer, light, path[i], path[i + 1], false);
  const Vec2 tip = path.back(), d = geom2d::unit(tip - path[path.size() - 2]), q = perp(d);
  if (d == Vec2{0, 0}) return;
  b.line(layer, light, tip, tip - d * head + q * (head / 3), false);
  b.line(layer, light, tip, tip - d * head - q * (head / 3), false);
  const Vec2 from = geom2d::unit(path[1] - path[0]);
  b.text(layer, light, word, path[0] - from * (tail * 0.7), 2 * scale, tol);
}

}  // namespace

std::string formatArea(double mm2, const std::string& units) {
  char buf[64];
  if (units == "in" || units == "ft-in") {
    std::snprintf(buf, sizeof buf, "%.1f ft\xC2\xB2", mm2 / (304.8 * 304.8));
  } else {
    std::snprintf(buf, sizeof buf, "%.2f m\xC2\xB2", mm2 / 1e6);
  }
  return buf;
}

std::vector<Drawing> draw(const draw2d::Scene& scene, const Input& in, const Plan& plan, const DrawOptions& opt) {
  std::vector<Drawing> out;
  const doc::Entity* document = scene.find(doc::kDocumentEntity);
  const std::string units = str(document, "units", "mm");
  const double tol = opt.tolerance;
  // Each plan object's builder; `standard`: the layer its elements go on in a drawing.
  auto start = [&](EntityId id, const char* standard) {
    Builder b;
    b.rec = opt.entities;
    b.standard = standard;
    b.from = id;
    return b;
  };
  auto finish = [&](EntityId id, Builder&& b) {
    b.item.id = id;
    out.push_back({id, std::move(b.item), std::move(b.snap)});
  };

  // ---- walls: each takes its part of the drawn mass (the junctions go to their first wall)
  const size_t nw = in.walls.size();
  std::vector<std::vector<Ring>> own(nw);
  for (size_t i = 0; i < nw; ++i) {
    if (!plan.walls[i].outline.empty()) own[i].push_back(plan.walls[i].outline);
  }
  for (const auto& j : plan.junctions) {
    if (!j.walls.empty()) own[j.walls.front()].push_back(j.ring);
  }
  C::Paths64 drawn;
  for (const auto& r : plan.drawn) {
    drawn.push_back(toC(r.outer));
    for (const auto& h : r.holes) drawn.push_back(toC(h));
  }
  // Boundary edges of the drawn mass, by the wall whose own area holds their midpoint.
  std::vector<std::vector<std::pair<Vec2, Vec2>>> edges(nw);
  std::vector<geom2d::Box2> boxes(nw);
  for (size_t i = 0; i < nw; ++i) {
    for (const auto& r : own[i]) {
      for (Vec2 v : r) boxes[i].add(v);
    }
    boxes[i] = boxes[i].inflated(0.01);
  }
  auto assign = [&](const Ring& r) {
    for (size_t k = 0, n = r.size(); k < n; ++k) {
      const Vec2 a = r[k], c = r[(k + 1) % n];
      const Vec2 m = (a + c) / 2;
      for (size_t i = 0; i < nw; ++i) {
        if (!boxes[i].contains(m)) continue;
        bool hit = false;
        for (const auto& o : own[i]) hit = hit || near(o, m, 0.01);
        if (hit) {
          edges[i].push_back({a, c});
          break;
        }
      }
    }
  };
  for (const auto& r : plan.drawn) {
    assign(r.outer);
    for (const auto& h : r.holes) assign(h);
  }
  for (size_t i = 0; i < nw; ++i) {
    const doc::Entity* e = scene.find(in.walls[i].id);
    if (!e) continue;
    Builder b = start(e->id, "A-WALL");
    const Style base = draw2d::styleOf(scene, *e);
    const EntityId layer = layerOf(*e);
    const std::string fill = in.walls[i].fill;
    if (fill != "none" && !own[i].empty()) {
      C::Paths64 mine;
      for (const auto& r : own[i]) {
        C::Path64 p = toC(r);
        if (C::Area(p) < 0) std::reverse(p.begin(), p.end());
        mine.push_back(std::move(p));
      }
      // Where walls overlap (a T runs into its host), the earlier wall has it.
      C::Paths64 earlier;
      for (size_t j = 0; j < i; ++j) {
        if (!boxes[j].overlaps(boxes[i])) continue;
        for (const auto& r : own[j]) {
          C::Path64 p = toC(r);
          if (C::Area(p) < 0) std::reverse(p.begin(), p.end());
          earlier.push_back(std::move(p));
        }
      }
      if (!earlier.empty()) mine = C::Difference(mine, earlier, C::FillRule::NonZero);
      C::PolyTree64 tree;
      C::Clipper64 c;
      c.AddSubject(drawn);
      c.AddClip(mine);
      c.Execute(C::ClipType::Intersection, C::FillRule::NonZero, tree);
      std::vector<draw2d::Polygon> polys;
      collect(tree, polys);
      // A pattern name draws the pattern in the poché; "solid" (or an unknown name) fills it.
      const draw2d::HatchPattern* hp = fill == "solid" ? nullptr : draw2d::hatchPattern(fill);
      std::vector<Stroke> lines;
      if (hp && draw2d::patternStrokes(polys, draw2d::placed(hp->families, in.walls[i].fillScale, 0),
                                       draw2d::kMaxPatternSegments, lines)) {
        for (auto& s : lines) b.stroke(layer, weighted(base, kLight), std::move(s));
        b.standard = "A-WALL-PATT";
        for (const auto& p : polys) b.hatch(layer, weighted(base, kLight), p, fill, in.walls[i].fillScale);
        b.standard = "A-WALL";
      } else {
        b.standard = "A-WALL-PATT";
        for (auto& p : polys) b.fill(layer, filled(base, kWallFillAlpha), std::move(p));
        b.standard = "A-WALL";
      }
    }
    const Style cut = weighted(base, kCut);
    for (const auto& [a, c] : edges[i]) b.line(layer, cut, a, c);
    b.snap.points.push_back({in.walls[i].start, draw2d::kSnapEndpoint});
    b.snap.points.push_back({in.walls[i].end, draw2d::kSnapEndpoint});
    finish(in.walls[i].id, std::move(b));
  }

  // ---- openings
  std::map<EntityId, size_t> wallIndex;
  for (size_t i = 0; i < nw; ++i) wallIndex[in.walls[i].id] = i;
  for (size_t k = 0; k < in.openings.size(); ++k) {
    const Opening& o = in.openings[k];
    const doc::Entity* e = scene.find(o.id);
    auto wi = wallIndex.find(o.wall);
    if (!e) continue;
    const bool glazed = o.kind == "window" || o.kind == "fixed_window" || o.kind == "sliding_window" ||
                        o.kind == "ventilator";
    Builder b = start(e->id, glazed ? "A-GLAZ" : "A-DOOR");
    if (wi != wallIndex.end() && plan.walls[wi->second].length > 0) {
      drawOpening(b, o, plan.openings[k], in.walls[wi->second], plan.walls[wi->second], layerOf(*e),
                  draw2d::styleOf(scene, *e), tol);
    }
    finish(o.id, std::move(b));
  }

  // ---- columns
  for (size_t k = 0; k < in.columns.size(); ++k) {
    const doc::Entity* e = scene.find(in.columns[k].id);
    if (!e) continue;
    Builder b = start(e->id, "A-COLS");
    const Style base = draw2d::styleOf(scene, *e);
    const Ring& r = plan.columns[k];
    b.fill(layerOf(*e), filled(base, kColumnFillAlpha), {r});
    for (size_t i = 0, n = r.size(); i < n; ++i) {
      b.line(layerOf(*e), weighted(base, kCut), r[i], r[(i + 1) % n], !in.columns[k].round);
    }
    if (in.columns[k].round) b.snap.curves.push_back(geom2d::Circle{in.columns[k].centre, in.columns[k].width / 2});
    b.snap.points.push_back({in.columns[k].centre, draw2d::kSnapCentre});
    finish(in.columns[k].id, std::move(b));
  }

  // ---- rooms: name and carpet area at the label
  for (size_t k = 0; k < in.rooms.size(); ++k) {
    const Room& room = in.rooms[k];
    const doc::Entity* e = scene.find(room.id);
    if (!e) continue;
    Builder b = start(e->id, "A-AREA-IDEN");
    const RoomGeometry& rg = plan.rooms[k];
    std::string text = room.name.empty() ? std::string("Room") : room.name;
    if (rg.space >= 0 && rg.problem.empty()) text += "\n" + formatArea(plan.spaces[size_t(rg.space)].carpetArea, units);
    Style st = weighted(draw2d::styleOf(scene, *e), kLight);
    if (!rg.problem.empty()) st.rgba = kProblemColour;
    b.text(layerOf(*e), st, text, room.label, 2.5 * opt.scale, tol);
    b.snap.points.push_back({room.label, draw2d::kSnapInsertion});
    finish(room.id, std::move(b));
  }

  // ---- stairs, slabs, beams and roofs (ADR-023)
  for (const Stair& s : in.stairs) {
    const doc::Entity* e = scene.find(s.id);
    if (!e) continue;
    Builder b = start(s.id, "A-FLOR-STRS");
    drawStair(b, stairOf(s), layerOf(*e), draw2d::styleOf(scene, *e), kCutPlane, "UP", opt.scale, tol);
    b.snap.points.push_back({s.position, draw2d::kSnapInsertion});
    finish(s.id, std::move(b));
  }
  for (const Slab& s : in.slabs) {
    const doc::Entity* e = scene.find(s.id);
    if (!e || s.outline.size() < 3) continue;
    Builder b = start(s.id, s.opening ? "A-FLOR-OVHD" : "S-SLAB");
    const Style base = draw2d::styleOf(scene, *e);
    const Style st = weighted(base, s.opening ? kSymbol : kLight);
    for (size_t i = 0, n = s.outline.size(); i < n; ++i) b.line(layerOf(*e), st, s.outline[i], s.outline[(i + 1) % n]);
    if (s.opening) {  // a hole is crossed out
      for (size_t i = 0; i + 2 < s.outline.size() && i < 2; ++i) b.line(layerOf(*e), dashed(base, kLight), s.outline[i], s.outline[i + 2], false);
    }
    finish(s.id, std::move(b));
  }
  for (const Beam& m : in.beams) {
    const doc::Entity* e = scene.find(m.id);
    if (!e) continue;
    Builder b = start(m.id, "S-BEAM");
    const Style st = dashed(draw2d::styleOf(scene, *e), kSymbol);
    const Vec2 v = perp(geom2d::unit(m.end - m.start)) * (m.width / 2);
    b.outline(layerOf(*e), st, {m.start - v, m.end - v, m.end + v, m.start + v});
    b.snap.curves.push_back(geom2d::Line{m.start, m.end});
    b.snap.points.push_back({m.start, draw2d::kSnapEndpoint});
    b.snap.points.push_back({m.end, draw2d::kSnapEndpoint});
    finish(m.id, std::move(b));
  }
  for (const Roof& r : in.roofs) {
    const doc::Entity* e = scene.find(r.id);
    if (!e) continue;
    Builder b = start(r.id, "A-ROOF");
    const RoofGeometry g = roofOf(r, plan, in.ceiling);
    const Style base = draw2d::styleOf(scene, *e);
    Style eaves = dashed(base, kSymbol);
    if (!g.problem.empty()) eaves.rgba = kProblemColour;
    for (const Ring& ring : g.eaves) {
      b.outline(layerOf(*e), eaves, ring);
      for (size_t i = 0, n = ring.size(); i < n; ++i) b.snap.curves.push_back(geom2d::Line{ring[i], ring[(i + 1) % n]});
    }
    for (const auto& [p, q] : g.folds) b.line(layerOf(*e), dashed(base, kLight), p, q);
    if (g.eaves.empty() && !r.outline.empty()) b.outline(layerOf(*e), eaves, r.outline);
    finish(r.id, std::move(b));
  }

  // ---- plots and north arrows
  scene.forEach([&](const doc::Entity& e) {
    const doc::Ref* on = prop<doc::Ref>(e, "owner");
    if ((on ? on->id : doc::kNoEntity) != in.floor) return;
    if (e.type == "plot") {
      const doc::Points* v = prop<doc::Points>(e, "vertices");
      if (!v || v->size() < 3) return;
      Ring r;
      for (const auto& p : *v) r.push_back({p.x, p.y});
      Builder b = start(e.id, "C-PROP");
      const Style base = draw2d::styleOf(scene, e);
      for (size_t i = 0, n = r.size(); i < n; ++i) b.line(layerOf(e), weighted(base, kPlot), r[i], r[(i + 1) % n]);
      const doc::Numbers* set = prop<doc::Numbers>(e, "setbacks");
      if (set && set->size() == r.size() && std::any_of(set->begin(), set->end(), [](double x) { return x > 0; })) {
        Ring ccw = r;
        std::vector<double> by = *set;
        if (area(ccw) < 0) {
          // Reversed, edge i runs from vertex n-1-i to n-2-i: its setback is that of edge n-2-i.
          std::reverse(ccw.begin(), ccw.end());
          const size_t n = by.size();
          std::vector<double> rev(n);
          for (size_t i = 0; i < n; ++i) rev[i] = (*set)[(2 * n - 2 - i) % n];
          by = rev;
        }
        b.outline(layerOf(e), dashed(base, kLight), inset(ccw, by));
      }
      finish(e.id, std::move(b));
    } else if (e.type == "north_arrow") {
      const doc::Point* pos = prop<doc::Point>(e, "position");
      if (!pos) return;
      const Vec2 p{pos->x, pos->y};
      const double s = num(&e, "size", 1000), r = s / 2;
      const Vec2 d = geom2d::polar(num(document, "north_angle", 90) * doc::kDegToRad), q = perp(d);
      Builder b = start(e.id, "A-ANNO-SYMB");
      const Style base = draw2d::styleOf(scene, e);
      const EntityId layer = layerOf(e);
      b.circle(layer, weighted(base, kLight), p, r, tol);
      const Vec2 tip = p + d * (r * 0.9), left = p - d * (r * 0.7) + q * (r * 0.45),
                 right = p - d * (r * 0.7) - q * (r * 0.45), notch = p - d * (r * 0.35);
      b.outline(layer, weighted(base, kSymbol), {tip, left, notch, right});
      b.fill(layer, filled(base, 0xFF), {{tip, notch, right}});
      b.text(layer, weighted(base, kSymbol), "N", p + d * (r + s * 0.2), s * 0.25, tol);
      b.snap.points.push_back({p, draw2d::kSnapInsertion});
      finish(e.id, std::move(b));
    }
  });

  // ---- under the floor's own id (they aren't entities; not picked): the stairs that arrive from
  // below, and the automatic dimensions
  const EntityId notesOf = in.floor ? in.floor : doc::kDocumentEntity;
  Builder notes = start(notesOf, "A-FLOR-STRS");
  for (const Stair& s : in.stairsBelow) {
    const doc::Entity* e = scene.find(s.id);
    const StairGeometry g = stairOf(s);
    if (!e || wellOf(g, in.belowCeiling).empty()) continue;
    drawStair(notes, g, layerOf(*e), weighted(draw2d::styleOf(scene, *e), kLight), HUGE_VAL, "DN", opt.scale, tol);
  }
  const bool* autoDims = document ? prop<bool>(*document, "auto_dimensions") : nullptr;
  if (!autoDims || *autoDims) {
    const draw2d::DimStyle ds = planDimStyle(document, opt.scale);
    Builder& b = notes;
    b.standard = "A-ANNO-DIMS";
    for (const AutoDimension& ad : autoDimensions(in, plan, ds)) {
      const doc::Entity& dim = ad.entity;
      const Style st = weighted(draw2d::styleOf(scene, dim), kLight);
      const EntityId layer = layerOf(dim);
      b.marks(layer, st, draw2d::dimensionMarks(dim, ds, tol));
      if (b.rec) {
        doc::Entity e = blank("dimension");
        for (const char* k : {"kind", "points", "rotation"}) {
          if (auto it = dim.props.find(k); it != dim.props.end()) e.props[k] = it->second;
        }
        b.add(std::move(e), layer, st);
      }
    }
  }
  if (!notes.item.parts.empty()) finish(notesOf, std::move(notes));
  return out;
}

}  // namespace aiocad::plan
