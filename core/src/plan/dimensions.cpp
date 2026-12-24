// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/dimensions.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "document/document.h"
#include "document/geometry.h"
#include "draw2d/font.h"
#include "error.h"

namespace aiocad::plan {

using geom2d::cross;
using geom2d::dot;
using geom2d::perp;

namespace {

constexpr double kOn = 1.0;         // a face or corner within this of a run is on it (mm)
// The united outline is on a grid of a thousandth of a millimetre; the walls themselves are exact.
constexpr double kGrid = 0.01;
constexpr double kParallel = 1e-6;  // sine of the angle between parallel walls

[[noreturn]] void bad(const std::string& what) { throw Error(ErrorKind::InvalidArgument, what); }

// A place along a string, and what is there.
struct Tick {
  double t;
  DimEnd end;
  bool exact = false;  // from a wall or an opening, not the outline
};

// A straight stretch of the building's outer face.
struct Run {
  Vec2 a, b;      // anticlockwise around the building
  Vec2 along;     // the direction measured: left to right or upwards
  Vec2 out;       // outward
  double rotation;
  double line;    // its coordinate along `out`
  double lo, hi;  // its ends along `along`
  Vec2 before, after;  // the outline's neighbouring corners
  double length() const { return hi - lo; }
};

struct Frame {
  Vec2 along;
  double rotation;
};

// The way a string along `u` is measured and read.
Frame frameOf(Vec2 u) {
  if (std::abs(u.y) < 1e-9) return {{1, 0}, 0};
  if (std::abs(u.x) < 1e-9) return {{0, 1}, 90};
  if (u.x < 0) u = -u;
  return {u, geom2d::angleOf(u) / doc::kDegToRad};
}

// The coordinate along n of the wall's face that p and q are on.
std::optional<double> faceUnder(const Wall& w, const WallGeometry& g, Vec2 p, Vec2 q) {
  if (g.length <= 0) return std::nullopt;
  for (double off : {g.left, g.right}) {
    if (std::abs(dot(p - w.start, g.n) - off) <= kGrid && std::abs(dot(q - w.start, g.n) - off) <= kGrid) return off;
  }
  return std::nullopt;
}

std::vector<Run> runsOf(const Input& in, const Plan& plan, const Ring& ring) {
  // Corners only: vertices on a straight stretch go.
  Ring r;
  const size_t n = ring.size();
  for (size_t i = 0; i < n; ++i) {
    const Vec2 p = ring[(i + n - 1) % n], q = ring[i], s = ring[(i + 1) % n];
    const double lp = geom2d::dist(p, q), ls = geom2d::dist(q, s);
    if (lp < 1e-3 || (ls > 0 && std::abs(cross(q - p, s - q)) <= 1e-6 * lp * ls && dot(q - p, s - q) > 0)) continue;
    r.push_back(q);
  }
  std::vector<Run> out;
  for (size_t i = 0, m = r.size(); m >= 3 && i < m; ++i) {
    Run run;
    run.a = r[i];
    run.b = r[(i + 1) % m];
    run.before = r[(i + m - 1) % m];
    run.after = r[(i + 2) % m];
    Vec2 u = geom2d::unit(run.b - run.a);
    std::optional<Vec2> on;  // a point of the wall's face
    for (size_t k = 0; k < plan.walls.size(); ++k) {
      const WallGeometry& g = plan.walls[k];
      if (std::abs(cross(g.u, u)) > 0.1) continue;  // before the closer look: a short edge's direction is rough
      if (const auto off = faceUnder(in.walls[k], g, run.a, run.b)) {
        u = dot(g.u, u) > 0 ? g.u : -g.u;
        on = in.walls[k].start + g.n * *off;
        break;
      }
    }
    const Frame f = frameOf(u);
    run.along = f.along;
    run.rotation = f.rotation;
    run.out = dot(u, f.along) > 0 ? -perp(f.along) : perp(f.along);
    run.line = dot(on.value_or(run.a), run.out);
    run.lo = std::min(dot(run.a, run.along), dot(run.b, run.along));
    run.hi = std::max(dot(run.a, run.along), dot(run.b, run.along));
    out.push_back(run);
  }
  return out;
}

struct Extent {
  double lo = 1e300, hi = -1e300;
  void add(double x) { lo = std::min(lo, x), hi = std::max(hi, x); }
};
Extent extentOf(const Plan& plan, Vec2 dir) {
  Extent e;
  for (const Region& r : plan.mass) {
    for (Vec2 p : r.outer) e.add(dot(p, dir));
  }
  return e;
}

// Is the rectangle from t0 to t1 along `run`, and from s0 to s1 outward, clear of the building?
bool isClear(const Plan& plan, const Run& run, double t0, double t1, double s0, double s1) {
  if (t0 >= t1 || s0 >= s1) return true;
  const Vec2 middle{(t0 + t1) / 2, (s0 + s1) / 2};
  for (const Region& r : plan.mass) {
    Ring local;
    for (Vec2 p : r.outer) local.push_back({dot(p, run.along), dot(p, run.out)});
    bool holds = false;  // the rectangle's middle, even-odd
    for (size_t i = 0, n = local.size(), j = n - 1; i < n; j = i++) {
      const Vec2 a = local[j], b = local[i];
      if ((a.y > middle.y) != (b.y > middle.y) && middle.x < (a.x - b.x) * (middle.y - b.y) / (a.y - b.y) + b.x) {
        holds = !holds;
      }
      // Does the edge pass through it? (Liang–Barsky)
      double u0 = 0, u1 = 1;
      const Vec2 d = b - a;
      const auto clip = [&](double p, double q) {
        if (p == 0) return q > 0;
        const double k = q / p;
        if (p < 0) u0 = std::max(u0, k);
        else u1 = std::min(u1, k);
        return u0 < u1;
      };
      if (clip(-d.x, a.x - t0) && clip(d.x, t1 - a.x) && clip(-d.y, a.y - s0) && clip(d.y, s1 - a.y)) return false;
    }
    if (holds) return false;
  }
  return true;
}

void addTo(DimEnd& e, const DimEnd& more) {
  for (EntityId w : more.walls) {
    if (std::find(e.walls.begin(), e.walls.end(), w) == e.walls.end()) e.walls.push_back(w);
  }
  if (!e.wallEnd) e.wallEnd = more.wallEnd;
  if (!e.opening) e.opening = more.opening;
}

// The walls with a face along the edge from p to q.
std::vector<size_t> facesAlong(const Input& in, const Plan& plan, Vec2 p, Vec2 q) {
  std::vector<size_t> out;
  for (size_t k = 0; k < plan.walls.size(); ++k) {
    const WallGeometry& g = plan.walls[k];
    if (!faceUnder(in.walls[k], g, p, q)) continue;
    // Beside each other, not just on the same line.
    const double a = dot(p - in.walls[k].start, g.u), b = dot(q - in.walls[k].start, g.u);
    const double pad = in.walls[k].thickness;
    if (std::max(a, b) < -pad || std::min(a, b) > g.length + pad) continue;
    out.push_back(k);
  }
  return out;
}

// A run's corner at `corner`, given the outline's next edge there.
Tick cornerOf(const Input& in, const Plan& plan, const Run& run, Vec2 corner, Vec2 beyond) {
  Tick k{dot(corner, run.along), {}, false};
  for (size_t i : facesAlong(in, plan, corner, beyond)) {
    const WallGeometry& g = plan.walls[i];
    k.end.walls.push_back(in.walls[i].id);
    if (k.exact || std::abs(cross(g.u, run.along)) <= kParallel) continue;
    // Where that face crosses the run's.
    const Vec2 p = in.walls[i].start + g.n * *faceUnder(in.walls[i], g, corner, beyond);
    k.t = dot(p + g.u * ((run.line - dot(p, run.out)) / dot(g.u, run.out)), run.along);
    k.exact = true;
  }
  if (!k.end.walls.empty()) return k;
  // No wall runs on from here: one of the run's own walls ends.
  for (size_t i = 0; i < plan.walls.size(); ++i) {
    const WallGeometry& g = plan.walls[i];
    if (g.length <= 0 || std::abs(cross(g.u, run.along)) > kParallel) continue;
    for (Vec2 p : g.outline) {
      if (geom2d::dist(p, corner) > kOn) continue;
      k.end.wallEnd = in.walls[i].id;
      k.t = dot(p, run.along);
      k.exact = true;
    }
  }
  return k;
}

std::vector<Tick> ticksOf(const Input& in, const Plan& plan, const Run& run, double thickest) {
  const bool forward = dot(run.b - run.a, run.along) > 0;
  std::vector<Tick> ts{cornerOf(in, plan, run, run.a, run.before), cornerOf(in, plan, run, run.b, run.after)};
  if (!forward) std::swap(ts[0], ts[1]);
  const auto on = [&](double t) { return t > run.lo - kOn && t < run.hi + kOn; };
  for (size_t k = 0; k < plan.walls.size() && k < in.walls.size(); ++k) {
    const WallGeometry& g = plan.walls[k];
    const Wall& w = in.walls[k];
    if (g.length <= 0) continue;
    if (std::abs(dot(g.u, run.out)) < kParallel) {
      // A wall along this run: the corners of its outline on it, and its openings.
      bool here = false;
      for (Vec2 p : g.outline) {
        if (std::abs(dot(p, run.out) - run.line) > kOn) continue;
        here = true;
        if (on(dot(p, run.along))) ts.push_back({dot(p, run.along), {}, true});
      }
      if (!here) continue;
      for (const OpeningGeometry& o : plan.openings) {
        if (o.wall != w.id || !o.fits) continue;
        for (double s : {o.from, o.to}) {
          const double t = dot(w.start + g.u * s, run.along);
          if (on(t)) ts.push_back({t, {{}, 0, o.id}, true});
        }
      }
    } else if (std::abs(dot(g.u, run.along)) < kParallel) {
      // A wall meeting this run from inside, or going through it: its faces.
      const double a = dot(w.start, run.out), b = dot(w.end, run.out);
      if (std::max(a, b) < run.line - thickest - kOn || std::min(a, b) > run.line + kOn) continue;
      for (double off : {g.left, g.right}) {
        const double t = dot(w.start + g.n * off, run.along);
        if (on(t)) ts.push_back({t, {{w.id}, 0, 0}, true});
      }
    }
  }
  std::stable_sort(ts.begin(), ts.end(), [](const Tick& a, const Tick& b) { return a.t < b.t; });
  std::vector<Tick> out;
  for (const Tick& k : ts) {
    if (out.empty() || k.t - out.back().t > kOn) {
      out.push_back(k);
      continue;
    }
    if (k.exact && !out.back().exact) out.back().t = k.t, out.back().exact = true;
    addTo(out.back().end, k.end);
  }
  return out;
}

double textWidth(const std::string& text, double height) {
  const auto& font = draw2d::StrokeFont::named("standard");
  return font.lineWidth(draw2d::utf32(text)) * height / draw2d::StrokeFont::kCapHeight;
}

// A string of dimensions: a chain, or one whole length.
struct String {
  Run run;
  std::vector<Tick> ticks;
  std::vector<int> rows;  // of each dimension's text
};

String stringOf(const Run& run, std::vector<Tick> ticks, const draw2d::DimStyle& style) {
  String s{run, std::move(ticks), {}};
  // Text that fits is on the line. The rest goes above, in the lowest row where it is clear of
  // its neighbours'.
  std::vector<std::vector<std::pair<double, double>>> taken;
  for (size_t i = 0; i + 1 < s.ticks.size(); ++i) {
    const double a = s.ticks[i].t, b = s.ticks[i + 1].t;
    const double w = textWidth(draw2d::formatLength(b - a, style.units, style.precision), style.textHeight);
    int row = 0;
    if (w > b - a) {
      const std::pair<double, double> span{(a + b - w) / 2 - style.textGap, (a + b + w) / 2 + style.textGap};
      for (row = 1;; ++row) {
        if (int(taken.size()) < row) taken.emplace_back();
        auto& others = taken[size_t(row - 1)];
        if (std::all_of(others.begin(), others.end(), [&](const auto& o) { return o.second <= span.first || o.first >= span.second; })) {
          others.push_back(span);
          break;
        }
      }
    }
    s.rows.push_back(row);
  }
  return s;
}

void emit(const String& s, double line, EntityId layer, std::vector<AutoDimension>& out) {
  const auto at = [&](double t) { return s.run.along * t + s.run.out * s.run.line; };
  const Vec2 on = s.run.out * line;
  for (size_t i = 0; i + 1 < s.ticks.size(); ++i) {
    const Vec2 a = at(s.ticks[i].t), b = at(s.ticks[i + 1].t);
    AutoDimension d;
    doc::Entity& e = d.entity;
    e.type = "dimension";
    e.props["kind"] = std::string("linear");
    e.props["points"] = doc::Points{{a.x, a.y, 0}, {b.x, b.y, 0}, {on.x, on.y, 0}};
    e.props["rotation"] = s.run.rotation;
    e.props["text"] = std::string();
    e.props["layer"] = doc::Ref{layer};
    e.props["colour"] = doc::Colour{0};
    e.props["linetype"] = std::string();
    e.props["lineweight"] = int64_t(-1);
    if (s.rows[i] > 0) e.props["text_row"] = int64_t(s.rows[i]);
    d.from = s.ticks[i].end;
    d.to = s.ticks[i + 1].end;
    d.value = s.ticks[i + 1].t - s.ticks[i].t;
    out.push_back(std::move(d));
  }
}

// ---- changing the plan by a dimension

struct Moved {
  Vec2 start, end;
};

// The walls after those in `group` moved by `by`. Every wall keeps its direction: the ones that
// join the moved walls get longer or shorter.
std::map<size_t, Moved> moveWalls(const Input& in, const Plan& plan, std::set<size_t> group, Vec2 by) {
  const auto& walls = in.walls;
  const auto parallel = [&](size_t a, size_t b) { return std::abs(cross(plan.walls[a].u, plan.walls[b].u)) <= kParallel; };
  const auto same = [](Vec2 a, Vec2 b) { return geom2d::dist(a, b) <= kJoinTolerance; };
  const auto endsTouch = [&](size_t a, size_t b) {
    return same(walls[a].start, walls[b].start) || same(walls[a].start, walls[b].end) || same(walls[a].end, walls[b].start) ||
           same(walls[a].end, walls[b].end);
  };
  // The end p of a wall is on the body of wall k, as build() joins them.
  const auto onBody = [&](Vec2 p, const WallGeometry& g, Vec2 start, double length) {
    const double s = dot(p - start, g.u), off = dot(p - start, g.n);
    return s >= -kJoinTolerance && s <= length + kJoinTolerance && off >= g.right - kJoinTolerance &&
           off <= g.left + kJoinTolerance;
  };
  // A straight run of walls moves as one.
  for (bool more = true; more;) {
    more = false;
    for (size_t k = 0; k < walls.size(); ++k) {
      if (group.count(k) || plan.walls[k].length <= 0) continue;
      for (size_t g : group) {
        if (parallel(k, g) && endsTouch(k, g)) {
          group.insert(k);
          more = true;
          break;
        }
      }
    }
  }
  // Where the line of wall g ends up on the line of wall k, for a point that was on both.
  const auto slide = [&](size_t g, size_t k) {
    const Vec2 u = plan.walls[k].u, n = plan.walls[g].n;
    return u * (dot(by, n) / dot(u, n));
  };
  std::map<size_t, Moved> out;
  for (size_t g : group) {
    Moved m;
    for (const bool start : {true, false}) {
      const Vec2 p = start ? walls[g].start : walls[g].end;
      std::optional<Vec2> shift;
      const auto want = [&](Vec2 v) {
        if (shift && geom2d::dist(*shift, v) > 1e-6) bad("walls at different angles meet at that wall, so it can't move on its own");
        shift = v;
      };
      bool corner = false;
      for (size_t k = 0; k < walls.size(); ++k) {
        if (group.count(k) || plan.walls[k].length <= 0 || parallel(g, k)) continue;
        if (same(p, walls[k].start) || same(p, walls[k].end)) want(slide(g, k)), corner = true;
      }
      for (size_t k = 0; !corner && k < walls.size(); ++k) {
        if (group.count(k) || plan.walls[k].length <= 0 || parallel(g, k)) continue;
        if (onBody(p, plan.walls[k], walls[k].start, plan.walls[k].length)) want(slide(g, k));
      }
      (start ? m.start : m.end) = p + shift.value_or(by);
    }
    out[g] = m;
  }
  for (size_t k = 0; k < walls.size(); ++k) {
    if (group.count(k) || plan.walls[k].length <= 0) continue;
    Moved m{walls[k].start, walls[k].end};
    bool changed = false;
    for (const bool start : {true, false}) {
      Vec2& p = start ? m.start : m.end;
      const Vec2 old = p;
      bool alone = true;  // an end that meets others at a corner isn't a T
      for (size_t j = 0; j < walls.size(); ++j) {
        if (j != k && (same(old, walls[j].start) || same(old, walls[j].end))) alone = false;
      }
      for (size_t g : group) {
        if (parallel(g, k)) continue;
        const bool corner = same(old, walls[g].start) || same(old, walls[g].end);
        if (!corner && !(alone && onBody(old, plan.walls[g], walls[g].start, plan.walls[g].length))) continue;
        p = old + slide(g, k);
        changed = true;
        break;
      }
    }
    if (changed) out[k] = m;
  }
  const auto now = [&](size_t k) {
    const auto it = out.find(k);
    return it == out.end() ? Moved{walls[k].start, walls[k].end} : it->second;
  };
  for (const auto& [k, m] : out) {
    if (dot(m.end - m.start, plan.walls[k].u) <= kJoinTolerance) bad("a wall would have no length left");
  }
  // What ended on a wall that got shorter must still end on it.
  for (size_t j = 0; j < walls.size(); ++j) {
    for (const bool start : {true, false}) {
      const Vec2 p = start ? walls[j].start : walls[j].end;
      for (const auto& [k, m] : out) {
        if (j == k || plan.walls[j].length <= 0 || parallel(j, k)) continue;
        if (!onBody(p, plan.walls[k], walls[k].start, plan.walls[k].length)) continue;
        const Moved q = now(j);
        if (!onBody(start ? q.start : q.end, plan.walls[k], m.start, geom2d::dist(m.start, m.end))) {
          bad("another wall is in the way");
        }
      }
    }
  }
  return out;
}

const doc::Entity entityOf(const doc::Document& d, EntityId id) {
  auto e = d.getPending(id);
  if (!e) bad("the plan has changed since: try again");
  return *e;
}

void setNumber(doc::Document& d, EntityId id, const char* prop, double v) {
  const doc::Entity e = entityOf(d, id);
  if (const auto x = e.exprs.find(prop); x != e.exprs.end()) {
    bad(std::string("the ") + e.type + "'s " + prop + " is computed from '" + x->second + "': change it there");
  }
  if (std::get<double>(e.props.at(prop)) != v) d.set(id, prop, v);
}

EntityId commonWall(const AutoDimension& dim) {
  if (dim.from.opening && dim.to.opening) return 0;
  for (EntityId w : dim.from.walls) {
    if (std::find(dim.to.walls.begin(), dim.to.walls.end(), w) != dim.to.walls.end()) return w;
  }
  return 0;
}

}  // namespace

draw2d::DimStyle planDimStyle(const doc::Entity* document, double scale) {
  draw2d::DimStyle s = draw2d::DimStyle::of(document);
  if (s.textHeight < 50) {
    s.textHeight *= scale;
    s.arrow *= scale;
    s.extOffset *= scale;
    s.extBeyond *= scale;
    s.textGap *= scale;
  }
  return s;
}

std::vector<AutoDimension> autoDimensions(const Input& in, const Plan& plan, const draw2d::DimStyle& style) {
  std::vector<AutoDimension> out;
  if (in.walls.empty() || plan.mass.empty()) return out;
  const EntityId layer = in.walls.front().layer;
  double thickest = 0;
  for (const Wall& w : in.walls) thickest = std::max(thickest, w.thickness);
  const double h = style.textHeight, row = draw2d::kDimTextRow * h;

  std::vector<Run> runs;
  for (const Region& r : plan.mass) {
    if (r.level > 0) continue;  // inside a courtyard
    for (const Run& run : runsOf(in, plan, r.outer)) runs.push_back(run);
  }
  // The building's own direction: the one most of its outside follows, square to it or along it.
  double best = 0;
  Vec2 main{1, 0};
  for (const Run& r : runs) {
    double total = 0;
    for (const Run& o : runs) {
      if (std::min(std::abs(cross(r.along, o.along)), std::abs(dot(r.along, o.along))) < kParallel) total += o.length();
    }
    if (total > best * (1 + 1e-9)) best = total, main = r.along;
  }

  // Sides: the building's four, then one for each other direction a run faces.
  std::vector<Vec2> sides;
  const Vec2 across = frameOf(perp(main)).along;
  const bool level = std::abs(main.x) >= std::abs(across.x);
  const Vec2 x = level ? main : across, y = level ? across : main;
  sides = {-perp(x), perp(x), perp(y), -perp(y)};  // below, above, left, right
  for (const Run& r : runs) {
    if (std::none_of(sides.begin(), sides.end(), [&](Vec2 s) { return dot(s, r.out) > 1 - 1e-12; })) sides.push_back(r.out);
  }

  for (size_t si = 0; si < sides.size(); ++si) {
    const Vec2 to = sides[si];
    const bool own = si < 4;
    const Frame f = frameOf(perp(to));
    const Extent depth = extentOf(plan, to), width = extentOf(plan, f.along);
    std::vector<String> outer;
    std::vector<String> inner;  // in a recess, beside its face
    bool spanned = false;
    for (const Run& r : runs) {
      if (dot(to, r.out) <= 1 - 1e-12 || r.length() <= thickest + kOn) continue;
      String s = stringOf(r, ticksOf(in, plan, r, thickest), style);
      if (isClear(plan, r, r.lo + kOn, r.hi - kOn, r.line + kOn, depth.hi)) {
        spanned = spanned || (r.lo <= width.lo + kOn && r.hi >= width.hi - kOn);
        outer.push_back(std::move(s));
      } else {
        inner.push_back(std::move(s));
      }
    }
    const auto rowsOf = [](const std::vector<String>& all) {
      int n = 0;
      for (const String& s : all) {
        for (int k : s.rows) n = std::max(n, k);
      }
      return n;
    };
    const double first = 4 * h;
    const auto step = [&](int rows) { return 2.5 * h + rows * row; };  // raised text goes outward
    const int rows = rowsOf(outer);
    const double line = depth.hi + first;
    for (const String& s : outer) emit(s, line, layer, out);
    double next = line + step(rows);
    bool wholes = false;
    for (const String& s : outer) {
      if (s.ticks.size() <= 2) continue;
      emit(stringOf(s.run, {s.ticks.front(), s.ticks.back()}, style), next, layer, out);
      wholes = true;
    }
    if (own && !spanned) {
      Run all;
      all.along = f.along;
      all.rotation = f.rotation;
      all.out = to;
      all.lo = width.lo;
      all.hi = width.hi;
      all.line = depth.hi;
      // The faces at the building's two ends.
      const auto endAt = [&](double t) {
        Tick e{t, {}, false};
        for (size_t k = 0; k < plan.walls.size(); ++k) {
          const WallGeometry& g = plan.walls[k];
          if (g.length <= 0 || std::abs(dot(g.u, f.along)) > kParallel) continue;
          for (double off : {g.left, g.right}) {
            const double at = dot(in.walls[k].start + g.n * off, f.along);
            if (std::abs(at - t) > kOn) continue;
            if (!e.exact) e.t = at, e.exact = true;
            addTo(e.end, {{in.walls[k].id}, 0, 0});
          }
        }
        return e;
      };
      if (outer.empty()) next = depth.hi + first;
      else if (wholes) next += step(0);
      const Tick lo = endAt(all.lo), hi = endAt(all.hi);
      if (hi.t - lo.t > kOn) emit(stringOf(all, {lo, hi}, style), next, layer, out);
    }
    for (const String& s : inner) {
      const double at = s.run.line + first;
      const double top = at + h * 1.5 + rowsOf({s}) * row;
      if (!isClear(plan, s.run, s.run.lo + kOn, s.run.hi - kOn, s.run.line + kOn, top)) continue;  // no room
      emit(s, at, layer, out);
    }
  }
  return out;
}

std::vector<AutoDimension> autoDimensions(const doc::Document& d, EntityId floor) {
  const auto document = d.get(doc::kDocumentEntity);
  if (!document || !std::get<bool>(document->props.at("auto_dimensions"))) return {};
  const Input in = inputFrom(d, floor);
  return autoDimensions(in, build(in), planDimStyle(&*document));
}

std::optional<size_t> dimensionAt(const std::vector<AutoDimension>& dims, const draw2d::DimStyle& style, Vec2 p,
                                  double tolerance) {
  std::optional<size_t> best;
  double bestD = tolerance;
  for (size_t i = 0; i < dims.size(); ++i) {
    const doc::Entity& e = dims[i].entity;
    const doc::Points& v = std::get<doc::Points>(e.props.at("points"));
    const Vec2 u = geom2d::polar(std::get<double>(e.props.at("rotation")) * doc::kDegToRad), n = perp(u);
    const Vec2 on{v[2].x, v[2].y};
    const double a = dot({v[0].x, v[0].y}, u), b = dot({v[1].x, v[1].y}, u), line = dot(on, n);
    const auto toBox = [&](double x0, double x1, double y0, double y1) {
      const double px = dot(p, u), py = dot(p, n);
      return std::hypot(std::max({x0 - px, 0.0, px - x1}), std::max({y0 - py, 0.0, py - y1}));
    };
    const auto row = e.props.find("text_row");
    double base = line + style.textGap;  // the bottom of the text
    if (row != e.props.end()) {
      const bool above = line >= dot({v[0].x, v[0].y}, n);
      const double off = draw2d::dimTextOffset(double(std::get<int64_t>(row->second)), above, style.textHeight);
      base = above ? base + off : line - off - style.textGap - style.textHeight;
    }
    const double w = textWidth(draw2d::dimensionText(e, style), style.textHeight);
    const double dist = std::min(toBox(std::min(a, b), std::max(a, b), line, line),
                                 toBox((a + b - w) / 2, (a + b + w) / 2, base, base + style.textHeight));
    if (dist <= bestD && (!best || dist < bestD)) best = i, bestD = dist;
  }
  return best;
}

DimEdit editOf(const AutoDimension& dim, bool moveFrom) {
  const DimEnd &moved = moveFrom ? dim.from : dim.to, &fixed = moveFrom ? dim.to : dim.from;
  if (moved.opening && moved.opening == fixed.opening) return DimEdit::Width;
  if (commonWall(dim)) return DimEdit::Thickness;
  if (moved.opening || fixed.opening) return DimEdit::Opening;
  return moved.walls.empty() && !moved.wallEnd ? DimEdit::None : DimEdit::Wall;
}

void setDimension(doc::Document& d, const AutoDimension& dim, double value, bool moveFrom) {
  if (!std::isfinite(value) || !(value > 0)) bad("the length must be more than 0");
  const double change = value - dim.value;
  if (std::abs(change) < 1e-9) return;
  const DimEdit what = editOf(dim, moveFrom);
  if (what == DimEdit::None) bad("no wall ends or turns there, so this length can't be typed: move the walls instead");
  const DimEnd &moved = moveFrom ? dim.from : dim.to, &fixed = moveFrom ? dim.to : dim.from;
  if (what == DimEdit::Thickness) return setNumber(d, commonWall(dim), "thickness", value);

  const Input in = inputFrom(d);
  const Plan plan = build(in);
  const Vec2 along = geom2d::polar(std::get<double>(dim.entity.props.at("rotation")) * doc::kDegToRad);
  const auto indexOf = [&](EntityId id) {
    for (size_t k = 0; k < in.walls.size(); ++k) {
      if (in.walls[k].id == id) return k;
    }
    bad("the plan has changed since: try again");
  };
  const auto fitted = [&](const Plan& p, EntityId id) {
    const auto o = std::find_if(p.openings.begin(), p.openings.end(), [&](const OpeningGeometry& g) { return g.id == id; });
    return o != p.openings.end() && o->fits;
  };
  if (what == DimEdit::Width || what == DimEdit::Opening) {
    // The opening at the moving end moves; if only the other end is one, it moves away from here.
    const EntityId id = moved.opening ? moved.opening : fixed.opening;
    const double by = (moved.opening ? 1 : -1) * (moveFrom ? -change : change);
    const doc::Entity o = entityOf(d, id);
    const double way = dot(plan.walls[indexOf(std::get<doc::Ref>(o.props.at("wall")).id)].u, along) > 0 ? 1 : -1;
    const double offset = std::get<double>(o.props.at("offset"));
    if (what == DimEdit::Width) {
      setNumber(d, id, "width", value);
      setNumber(d, id, "offset", offset + way * by / 2);
    } else {
      setNumber(d, id, "offset", offset + way * by);
    }
  } else if (moved.walls.empty()) {  // a wall that just ends here
    const size_t k = indexOf(moved.wallEnd);
    const Wall& w = in.walls[k];
    const Vec2 by = along * (moveFrom ? -change : change);
    const bool start = (dot(plan.walls[k].u, along) > 0) == moveFrom;
    if (dot((start ? w.end - w.start - by : w.end + by - w.start), plan.walls[k].u) <= kJoinTolerance) {
      bad("a wall would have no length left");
    }
    d.set(w.id, start ? "start" : "end", doc::pointOf((start ? w.start : w.end) + by));
  } else {
    std::set<size_t> group;
    for (EntityId id : moved.walls) group.insert(indexOf(id));
    const auto now = moveWalls(in, plan, group, along * (moveFrom ? -change : change));
    for (EntityId id : fixed.walls) {
      const auto m = now.find(indexOf(id));
      // It may get longer or shorter, but not leave its line.
      if (m != now.end() && std::abs(dot(m->second.start - in.walls[m->first].start, plan.walls[m->first].n)) > 1e-6) {
        bad("both ends are on walls that move together");
      }
    }
    for (const auto& [k, m] : now) {
      const Wall& w = in.walls[k];
      const double was = plan.walls[k].length, is = geom2d::dist(m.start, m.end);
      if (!(m.start == w.start)) d.set(w.id, "start", doc::pointOf(m.start));
      if (!(m.end == w.end)) d.set(w.id, "end", doc::pointOf(m.end));
      if (std::abs(is - was) < 1e-9) continue;
      for (const Opening& o : in.openings) {
        if (o.wall == w.id && o.offset > was / 2) setNumber(d, o.id, "offset", o.offset + is - was);
      }
    }
  }
  // What fitted before must still fit.
  std::vector<doc::Entity> after;
  for (const Wall& w : in.walls) after.push_back(entityOf(d, w.id));
  for (const Opening& o : in.openings) after.push_back(entityOf(d, o.id));
  const Plan then = build(inputFrom(after));
  for (const OpeningGeometry& o : then.openings) {
    if (!o.fits && fitted(plan, o.id)) bad("a door or window wouldn't fit: " + o.problem);
  }
}

}  // namespace aiocad::plan
