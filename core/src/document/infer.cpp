// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/infer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <variant>

#include "document/geometry.h"
#include "document/snapshot.h"
#include "error.h"
#include "solver/sketch.h"

namespace aiocad::doc {

namespace {

using geom2d::Vec2;
using Cancelled = std::function<bool()>;

void check(const Cancelled& cancelled) {
  if (cancelled && cancelled()) throw Error(ErrorKind::Cancelled, "cancelled");
}

// ---------------------------------------------------------------- what fits together

// The document with constraints tried on it, and the geometry as they leave it.
class Trial {
 public:
  Trial(const RuleView& base, double reach, const Cancelled& cancelled) : base_(base), reach_(reach), cancelled_(cancelled) {
    view_ = {[this](EntityId id) -> const Entity* {
               const auto it = own_.find(id);
               return it != own_.end() ? &it->second : base_.find(id);
             },
             [this](EntityId id) {
               std::set<EntityId> out = base_.holders(id);
               if (const auto it = holders_.find(id); it != holders_.end()) out.insert(it->second.begin(), it->second.end());
               return out;
             }};
  }

  // Adds what can be added of `rules`.
  void add(const std::vector<const NewRule*>& rules) {
    std::vector<EntityId> batch;
    for (const NewRule* r : rules) {
      if (const auto id = put(*r)) batch.push_back(*id);
    }
    std::set<EntityId> done;
    for (EntityId id : batch) {
      if (done.count(id)) continue;
      check(cancelled_);
      const std::vector<EntityId> group = connectedRules(view_, id);
      std::set<EntityId> mine;
      for (EntityId r : group) {
        if (std::binary_search(batch.begin(), batch.end(), r)) mine.insert(r);
      }
      done.insert(mine.begin(), mine.end());
      if (settle(group, mine)) continue;
      // Not all of them: try each half.
      std::vector<const NewRule*> half[2];
      size_t i = 0;
      for (EntityId r : mine) half[i++ * 2 / mine.size()].push_back(names_.at(r));
      for (EntityId r : mine) drop(r);
      if (mine.size() < 2) continue;
      add(half[0]);
      add(half[1]);
    }
  }

  std::vector<NewRule> result() const {
    std::vector<NewRule> out;
    for (const auto& [_, r] : names_) out.push_back(*r);
    return out;
  }

 private:
  // Nothing if it isn't a constraint that `r`'s objects can have.
  std::optional<EntityId> put(const NewRule& r) {
    const EntityId id = next_++;
    Entity e;
    e.id = id;
    e.type = "constraint";
    e.props["kind"] = r.kind;
    e.props["anchors"] = r.anchors;
    try {
      checkAnchors(e, view_.find);
    } catch (const Error&) {
      return std::nullopt;
    }
    own_[id] = std::move(e);
    names_[id] = &r;
    for (const Anchor& a : r.anchors) holders_[a.id].insert(id);
    return id;
  }

  void drop(EntityId id) {
    for (const Anchor& a : names_.at(id)->anchors) holders_[a.id].erase(id);
    names_.erase(id);
    own_.erase(id);
  }

  // Solves a group. If it works out, drops the ones of `mine` that said nothing new.
  bool settle(const std::vector<EntityId>& group, const std::set<EntityId>& mine) {
    const RuleSketch sketch(group, view_, nullptr, mine);
    if (sketch.valueCount() > kMaxGroupValues) return false;
    const solver::Solution s = solver::solve(sketch.sketch(), {}, cancelled_);
    check(cancelled_);
    if (s.status != solver::Status::Solved) return false;
    const solver::Sketch& was = sketch.sketch();
    for (size_t i = 0; i < s.points.size(); ++i) {
      if (dist(s.points[i], was.points[i].at) > reach_) return false;
    }
    for (size_t i = 0; i < s.radii.size(); ++i) {
      if (was.curves[i].kind != solver::CurveKind::Line && std::abs(s.radii[i] - was.curves[i].radius) > reach_) return false;
    }
    std::map<EntityId, Entity> moved;
    try {
      moved = sketch.apply(s);
    } catch (const RuleError&) {
      return false;  // it would change a value that an expression sets
    }
    if (!valid(moved, group)) return false;
    solver::Sketch at = was;
    for (size_t i = 0; i < s.points.size(); ++i) at.points[i].at = s.points[i];
    for (size_t i = 0; i < s.radii.size(); ++i) {
      if (at.curves[i].kind != solver::CurveKind::Line) at.curves[i].radius = s.radii[i];
    }
    const solver::Analysis a = solver::analyse(at, cancelled_);
    check(cancelled_);
    // A constraint can be several rules of the sketch: it goes if none of them is needed.
    std::map<EntityId, int> needed;
    for (size_t i = 0; i < sketch.owners().size(); ++i) ++needed[sketch.owners()[i]];
    for (const auto& r : a.redundant) --needed[sketch.owners()[size_t(r.rule)]];
    for (EntityId id : mine) {
      if (needed[id] <= 0) drop(id);
    }
    for (auto& [id, e] : moved) own_[id] = std::move(e);
    return true;
  }

  // What a commit asks of solved geometry: a polyline's segment that a constraint is on may not
  // shrink to nothing, for one.
  bool valid(const std::map<EntityId, Entity>& moved, const std::vector<EntityId>& group) const {
    const auto find = [&](EntityId id) {
      const auto it = moved.find(id);
      return it != moved.end() ? &it->second : view_.find(id);
    };
    try {
      for (const auto& [_, e] : moved) validateEntity(e, find);
      for (EntityId id : group) checkAnchors(*find(id), find);
    } catch (const Error&) {
      return false;
    }
    return true;
  }

  const RuleView& base_;
  double reach_;
  const Cancelled& cancelled_;
  RuleView view_;
  EntityId next_ = EntityId{1} << 62;  // above any in a document
  std::map<EntityId, Entity> own_;     // tried constraints and moved geometry
  std::map<EntityId, const NewRule*> names_;
  std::unordered_map<EntityId, std::set<EntityId>> holders_;
};

// ---------------------------------------------------------------- what geometry nearly keeps

struct End {
  Anchor anchor;
  Vec2 at;
};

struct Shape {
  Anchor anchor;
  geom2d::Curve curve;
  geom2d::Box2 box;
};

// Points by where they are, to find near ones.
class Near {
 public:
  explicit Near(double cell) : cell_(cell) {}
  void add(Vec2 p, size_t i) { cells_[key(p, 0, 0)].push_back(i); }
  template <typename F>
  void around(Vec2 p, F f) const {
    for (int dx = -1; dx <= 1; ++dx) {
      for (int dy = -1; dy <= 1; ++dy) {
        if (const auto it = cells_.find(key(p, dx, dy)); it != cells_.end()) {
          for (size_t i : it->second) f(i);
        }
      }
    }
  }

 private:
  using Key = std::pair<int64_t, int64_t>;
  Key key(Vec2 p, int dx, int dy) const {
    return {int64_t(std::floor(p.x / cell_)) + dx, int64_t(std::floor(p.y / cell_)) + dy};
  }
  double cell_;
  std::map<Key, std::vector<size_t>> cells_;
};

// Joins each point to the first one near it. `joined(i, j)`: i goes to j, an earlier one.
template <typename At, typename F>
void cluster(size_t count, double tolerance, At at, F joined) {
  Near near(tolerance);
  for (size_t i = 0; i < count; ++i) {
    const Vec2 p = at(i);
    std::optional<size_t> first;
    double best = tolerance;
    near.around(p, [&](size_t j) {
      if (const double d = dist(at(j), p); d <= best) best = d, first = j;
    });
    if (first) joined(i, *first);
    else near.add(p, i);  // only the first of a cluster is found again, so clusters don't creep
  }
}

// Groups values that are nearly the same; `joined` as above.
template <typename F>
void alike(const std::vector<std::pair<double, size_t>>& values, double tolerance, F joined) {
  auto v = values;
  std::sort(v.begin(), v.end());
  for (size_t i = 0; i < v.size();) {
    size_t j = i;
    std::vector<size_t> group;
    while (j < v.size() && v[j].first - v[i].first <= tolerance) group.push_back(v[j++].second);
    std::sort(group.begin(), group.end());
    for (size_t k = 1; k < group.size(); ++k) joined(group[k], group[0]);
    i = j;
  }
}

class Finder {
 public:
  Finder(const RuleView& view, const std::vector<EntityId>& ids, const InferOptions& o, const Cancelled& cancelled)
      : o_(o), cancelled_(cancelled), rad_(o.angle * kDegToRad) {
    for (EntityId id : std::set<EntityId>(ids.begin(), ids.end())) {
      const Entity* e = view.find(id);
      if (e && anchorable(*e)) read(*e);
    }
  }

  // In the order they are tried: what joins shapes first, what only compares them last.
  std::vector<std::vector<NewRule>> all() {
    std::vector<std::vector<NewRule>> out;
    const auto pass = [&](const char* kind, auto f) {
      check(cancelled_);
      if (o_.skip.count(kind)) return;
      std::vector<NewRule> found;
      f([&](const Anchor& a, std::optional<Anchor> b = std::nullopt) {
        found.push_back({kind, b ? Anchors{a, *b} : Anchors{a}});
      });
      out.push_back(std::move(found));
    };
    pass("coincident", [&](auto add) {
      cluster(ends_.size(), o_.distance, [&](size_t i) { return ends_[i].at; }, [&](size_t i, size_t j) {
        if (ends_[i].anchor.id == ends_[j].anchor.id) return;
        add(ends_[j].anchor, ends_[i].anchor);
        joined_.insert(i), joined_.insert(j);
      });
    });
    pass("point_on_curve", [&](auto add) { touching(add); });
    pass("concentric", [&](auto add) {
      cluster(round_.size(), o_.distance, [&](size_t i) { return centre(round_[i]); },
              [&](size_t i, size_t j) { add(shapes_[round_[j]].anchor, shapes_[round_[i]].anchor); });
    });
    pass("horizontal", [&](auto add) {
      for (size_t i : lines_) {
        if (axis(i) == 0) add(shapes_[i].anchor);
      }
    });
    pass("vertical", [&](auto add) {
      for (size_t i : lines_) {
        if (axis(i) == 1) add(shapes_[i].anchor);
      }
    });
    pass("tangent", [&](auto add) { tangents(add); });
    // Directions of the lines that aren't along an axis (or all, if that isn't looked for).
    std::vector<std::pair<double, size_t>> directions;
    for (size_t i : lines_) {
      const int along = axis(i);
      if (along >= 0 && !o_.skip.count(along == 0 ? "horizontal" : "vertical")) continue;
      directions.push_back({direction(i), i});
    }
    std::map<size_t, std::vector<size_t>> parallel;  // the first of each direction, with the others
    for (const auto& [_, i] : directions) parallel[i];
    alike(directions, rad_, [&](size_t i, size_t j) {
      parallel[j].push_back(i);
      parallel.erase(i);
    });
    pass("perpendicular", [&](auto add) {
      for (auto i = parallel.begin(); i != parallel.end(); ++i) {
        for (auto j = std::next(i); j != parallel.end(); ++j) {
          const double t = std::abs(direction(i->first) - direction(j->first));
          if (std::abs(t - geom2d::kPi / 2) <= rad_) add(shapes_[i->first].anchor, shapes_[j->first].anchor);
        }
      }
    });
    pass("parallel", [&](auto add) {
      for (const auto& [first, others] : parallel) {
        for (size_t i : others) add(shapes_[first].anchor, shapes_[i].anchor);
      }
    });
    pass("equal", [&](auto add) {
      std::vector<std::pair<double, size_t>> lengths, radii;
      for (size_t i : lines_) lengths.push_back({length(i), i});
      for (size_t i : round_) {
        if (!std::holds_alternative<geom2d::Ellipse>(shapes_[i].curve)) radii.push_back({radius(i), i});
      }
      const auto join = [&](size_t i, size_t j) { add(shapes_[j].anchor, shapes_[i].anchor); };
      alike(radii, o_.distance, join);
      alike(lengths, o_.distance, join);
    });
    return out;
  }

  // How far something may move for all this.
  double reach() const {
    double longest = 0;
    for (size_t i : lines_) longest = std::max(longest, length(i));
    return 4 * o_.distance + 2 * rad_ * longest;
  }

 private:
  void read(const Entity& e) {
    const auto shape = [&](const Part& part) {
      const auto c = anchorCurve(e, part);
      if (!c) return;
      const size_t i = shapes_.size();
      shapes_.push_back({{e.id, partName(part)}, *c, geom2d::bounds(*c).inflated(o_.distance)});
      (std::holds_alternative<geom2d::Line>(*c) ? lines_ : round_).push_back(i);
    };
    const auto end = [&](const Part& part) {
      if (const auto p = anchorPoint(e, part)) ends_.push_back({{e.id, partName(part)}, *p});
    };
    if (e.type == "polyline") {
      const size_t n = std::get<Points>(e.props.at("vertices")).size();
      for (size_t i = 0; i < n; ++i) {
        end({PartKind::Vertex, i});
        shape({PartKind::Segment, i});
      }
      return;
    }
    for (PartKind k : {PartKind::Whole, PartKind::Start, PartKind::End}) end({k});
    shape({});
  }

  const geom2d::Line& line(size_t i) const { return std::get<geom2d::Line>(shapes_[i].curve); }
  double length(size_t i) const { return dist(line(i).a, line(i).b); }
  // Without a sense; horizontal is in the middle of the range rather than at its ends.
  double direction(size_t i) const {
    double a = geom2d::angleOf(line(i).b - line(i).a);
    if (a < -geom2d::kPi / 4) a += geom2d::kPi;
    return a >= geom2d::kPi * 3 / 4 ? a - geom2d::kPi : a;
  }
  // 0: nearly horizontal, 1: nearly vertical, -1: neither.
  int axis(size_t i) const {
    const double a = direction(i);
    if (std::abs(a) <= rad_) return 0;
    return std::abs(a - geom2d::kPi / 2) <= rad_ ? 1 : -1;
  }
  Vec2 centre(size_t i) const {
    return std::visit(
        [](const auto& c) -> Vec2 {
          if constexpr (requires { c.c; }) return c.c;
          else return {};
        },
        shapes_[i].curve);
  }
  double radius(size_t i) const {
    if (const auto* c = std::get_if<geom2d::Circle>(&shapes_[i].curve)) return c->r;
    if (const auto* a = std::get_if<geom2d::Arc>(&shapes_[i].curve)) return a->r;
    return 0;
  }
  // Is `p` within the drawn part of a shape?
  bool on(size_t i, Vec2 p) const { return geom2d::closest(shapes_[i].curve, p).distance <= 2 * o_.distance; }

  // Ends on a curve of another object, away from its ends.
  template <typename Add>
  void touching(Add add) {
    for (size_t k = 0; k < ends_.size(); ++k) {
      if (joined_.count(k)) continue;
      if (k % 64 == 0) check(cancelled_);
      const Vec2 p = ends_[k].at;
      std::optional<size_t> best;
      double nearest = o_.distance;
      for (size_t i = 0; i < shapes_.size(); ++i) {
        const Shape& s = shapes_[i];
        if (s.anchor.id == ends_[k].anchor.id || !s.box.contains(p)) continue;
        if (const double d = geom2d::closest(s.curve, p).distance; d <= nearest) nearest = d, best = i;
      }
      if (best) add(ends_[k].anchor, shapes_[*best].anchor);
    }
  }

  template <typename Add>
  void tangents(Add add) {
    for (size_t r = 0; r < round_.size(); ++r) {
      check(cancelled_);
      const size_t i = round_[r];
      const double ri = radius(i);
      if (ri <= 0) continue;  // ellipses are left to the user
      const Vec2 c = centre(i);
      for (size_t j : lines_) {
        if (length(j) <= o_.distance || !shapes_[j].box.overlaps(shapes_[i].box)) continue;
        const Vec2 u = geom2d::unit(line(j).b - line(j).a), foot = line(j).a + u * dot(c - line(j).a, u);
        if (std::abs(dist(c, foot) - ri) <= o_.distance && on(i, foot) && on(j, foot)) add(shapes_[j].anchor, shapes_[i].anchor);
      }
      for (size_t s = 0; s < r; ++s) {
        const size_t j = round_[s];
        const double rj = radius(j), d = dist(c, centre(j));
        if (rj <= 0 || d <= o_.distance || !shapes_[j].box.overlaps(shapes_[i].box)) continue;
        const Vec2 u = (centre(j) - c) / d;
        for (double sign : {1.0, -1.0}) {
          const Vec2 p = c + u * (sign * ri);
          if (std::abs(dist(p, centre(j)) - rj) <= o_.distance && on(i, p) && on(j, p)) {
            add(shapes_[j].anchor, shapes_[i].anchor);
            break;
          }
        }
      }
    }
  }

  const InferOptions& o_;
  const Cancelled& cancelled_;
  double rad_;
  std::vector<End> ends_;
  std::vector<Shape> shapes_;
  std::vector<size_t> lines_, round_;  // into shapes_
  std::set<size_t> joined_;            // ends that are coincident with another
};

}  // namespace

std::vector<NewRule> fittingRules(const RuleView& view, const std::vector<NewRule>& candidates, double reach,
                                  const Cancelled& cancelled) {
  Trial t(view, reach, cancelled);
  std::vector<const NewRule*> all;
  for (const NewRule& r : candidates) all.push_back(&r);
  t.add(all);
  return t.result();
}

std::vector<NewRule> inferRules(const Document& d, const std::vector<EntityId>& ids, const InferOptions& o,
                                const Cancelled& cancelled) {
  if (!(o.distance >= 1e-6 && o.distance <= 1e6)) throw Error(ErrorKind::InvalidArgument, "the distance is out of range");
  if (!(o.angle >= 1e-6 && o.angle <= 20)) throw Error(ErrorKind::InvalidArgument, "the angle must be at most 20 degrees");
  const Snapshot now(d);
  Finder finder(now.view(), ids, o, cancelled);
  const auto passes = finder.all();
  Trial t(now.view(), finder.reach(), cancelled);
  for (const auto& pass : passes) {
    std::vector<const NewRule*> all;
    for (const NewRule& r : pass) all.push_back(&r);
    t.add(all);
  }
  return t.result();
}

std::string rulesText(const std::vector<NewRule>& rules) {
  std::string out;
  for (size_t i = 0; i < rules.size(); ++i) {
    if (i == 0 || rules[i].kind != rules[i - 1].kind) out += (i ? "\n" : "") + rules[i].kind;
    out += "\t" + anchorsText(rules[i].anchors);
  }
  return out.empty() ? out : out + "\n";
}

std::vector<NewRule> parseRules(std::string_view text) {
  std::vector<NewRule> out;
  while (!text.empty()) {
    const size_t eol = std::min(text.find('\n'), text.size());
    std::string_view line = text.substr(0, eol);
    text.remove_prefix(std::min(eol + 1, text.size()));
    std::string kind;
    for (bool first = true; first || !line.empty(); first = false) {
      const size_t tab = std::min(line.find('\t'), line.size());
      const std::string_view word = line.substr(0, tab);
      line.remove_prefix(std::min(tab + 1, line.size()));
      if (first) kind = word;
      else out.push_back({kind, parseAnchors(word)});
    }
  }
  return out;
}

}  // namespace aiocad::doc
