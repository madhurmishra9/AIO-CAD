// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/build.h"

#include <algorithm>
#include <set>

#include <Standard_Failure.hxx>
#include <TopoDS.hxx>

#include "document/geometry.h"
#include "document/schema.h"
#include "part/project.h"

namespace aiocad::part {

namespace {

double number(const doc::Entity& e, const char* p) { return std::get<double>(e.props.at(p)); }
bool flag(const doc::Entity& e, const char* p) { return std::get<bool>(e.props.at(p)); }
const std::string& text(const doc::Entity& e, const char* p) { return std::get<std::string>(e.props.at(p)); }
EntityId ref(const doc::Entity& e, const char* p) {
  const auto it = e.props.find(std::string_view(p));
  if (it == e.props.end()) return 0;
  const auto* r = std::get_if<doc::Ref>(&it->second);
  return r ? r->id : 0;
}
const doc::Shapes& shapes(const doc::Entity& e, const char* p) { return std::get<doc::Shapes>(e.props.at(p)); }

bool isStep(const doc::Entity& e) {
  const doc::TypeSpec* t = doc::findType(e.type);
  return t && t->step;
}

// References of a step that mean nothing now.
struct Lost {
  std::string message, property;
  std::vector<size_t> bad;
};

// The faces or edges that a step's references mean.
std::vector<TopoDS_Shape> resolve(const Solid& s, const doc::Shapes& refs, const char* property) {
  std::vector<TopoDS_Shape> out;
  TopTools_IndexedMapOfShape seen;
  std::vector<size_t> gone, unsure;
  for (size_t i = 0; i < refs.size(); ++i) {
    const Solid::Found f = s.find(refs[i]);
    if (f.unsure) {
      unsure.push_back(i);
    } else if (f.shapes.empty()) {
      gone.push_back(i);
    }
    for (const auto& x : f.shapes) {
      if (seen.Contains(x)) continue;
      seen.Add(x);
      out.push_back(x);
    }
  }
  const std::string what = !refs.empty() && refs[0].kind == "edge" ? "edge" : "face";
  const bool one = refs.size() == 1;
  const auto count = [&](size_t n) { return std::to_string(n) + " of its " + std::to_string(refs.size()) + " " + what + "s"; };
  if (!gone.empty()) {
    throw Lost{one ? "its " + what + " no longer exists" : count(gone.size()) + (gone.size() == 1 ? " no longer exists" : " no longer exist"),
               property, gone};
  }
  if (!unsure.empty()) {
    throw Lost{one ? "it isn't clear any more which " + what + " is meant"
                   : "it isn't clear any more which " + what + "s are meant (" + count(unsure.size()) + ")",
               property, unsure};
  }
  return out;
}

bool sameFrame(const Frame& a, const Frame& b) {
  return a.axes.Location().Distance(b.axes.Location()) == 0 && a.axes.Direction().XYZ().IsEqual(b.axes.Direction().XYZ(), 0) &&
         a.axes.XDirection().XYZ().IsEqual(b.axes.XDirection().XYZ(), 0);
}
bool sameEntities(const std::map<EntityId, doc::Entity>& a, const std::map<EntityId, doc::Entity>& b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
    return x.first == y.first && x.second.type == y.second.type && x.second.props == y.second.props;
  });
}

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::Geometry, m); }

}  // namespace

const StepState* PartState::step(EntityId id) const {
  for (const auto& s : steps) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

bool concernsParts(const doc::Entity& e) {
  // What belongs to a block is redrawn with it, not built; its owner isn't known here.
  return e.type == "body" || e.type == "document" || e.type == "projection" || isStep(e) || ref(e, "owner") != 0;
}

template <class F>
Builder::Outcome Builder::remember(EntityId step, int slot, Props props,
                                   std::vector<std::shared_ptr<const void>> from, F make) {
  for (const char* p : {"order", "suppressed", "visible"}) props.erase(p);
  auto& kept = memo_[{step, slot}];
  const auto same = std::find_if(kept.begin(), kept.end(), [&](const Memo& m) { return m.props == props && m.from == from; });
  if (same != kept.end()) {
    std::rotate(kept.begin(), same, same + 1);
    return kept.front().outcome;
  }
  ++ran_;
  Outcome out;
  try {
    out.solid = std::make_shared<const Solid>(make());
  } catch (const EdgeError& e) {
    out = {nullptr, e.what(), "edges", e.edges()};
  } catch (const Lost& e) {
    out = {nullptr, e.message, e.property, e.bad};
  } catch (const Error& e) {
    if (e.kind() == ErrorKind::Cancelled) throw;
    out.message = e.what();
  } catch (const Standard_Failure&) {
    out.message = "the geometry can't be worked out";
  } catch (const std::bad_alloc&) {
    out.message = "there isn't enough memory";
  }
  kept.push_front({std::move(props), std::move(from), out});
  if (kept.size() > kKept) kept.pop_back();
  return out;
}

std::optional<gp_Ax1> axisOf(const SketchState& sketch, const std::string& axis, EntityId line) {
  geom2d::Vec2 a{0, 0}, b = axis == "y" ? geom2d::Vec2{0, 1} : geom2d::Vec2{1, 0};
  if (axis == "line") {
    const auto l = sketch.entities.find(line);
    if (l == sketch.entities.end() || l->second.type != "line") return {};
    const auto p = std::get<doc::Point>(l->second.props.at("start")), q = std::get<doc::Point>(l->second.props.at("end"));
    a = {p.x, p.y}, b = {q.x, q.y};
  }
  const gp_Vec along(sketch.frame.at(a), sketch.frame.at(b));
  if (along.Magnitude() < 1e-9) return {};
  return gp_Ax1(sketch.frame.at(a), gp_Dir(along));
}

PartPtr Builder::build(const std::vector<doc::Entity>& entities, Progress* progress) {
  ran_ = 0;
  auto out = std::make_shared<PartState>();
  std::map<EntityId, std::map<EntityId, doc::Entity>> drawn;  // by sketch
  std::vector<const doc::Entity*> steps;
  EntityId bar = 0;
  std::set<EntityId> sketchIds;
  std::map<EntityId, const doc::Entity*> all;  // if anything is projected
  if (std::any_of(entities.begin(), entities.end(), [](const auto& e) { return e.type == "projection"; })) {
    for (const auto& e : entities) all.emplace(e.id, &e);
  }
  for (const auto& e : entities) {
    if (e.type == "sketch") sketchIds.insert(e.id);
    if (isStep(e)) steps.push_back(&e);
    if (e.type == "document") bar = ref(e, "rollback");
  }
  if (steps.empty()) {
    memo_.clear();
    sketches_.clear();
    return out;
  }
  for (const auto& e : entities) {
    if (sketchIds.contains(ref(e, "owner")) && doc::isCurveType(e.type)) drawn[ref(e, "owner")].emplace(e.id, e);
  }
  std::stable_sort(steps.begin(), steps.end(), [](const auto* a, const auto* b) {
    const double x = number(*a, "order"), y = number(*b, "order");
    return x != y ? x < y : a->id < b->id;
  });

  std::map<EntityId, SketchPtr> ready;
  bool reached = true;
  for (size_t at = 0; at < steps.size(); ++at) {
    checkCancel(progress);
    report(progress, double(at) / double(steps.size()));
    const doc::Entity& e = *steps[at];
    StepState st{.id = e.id, .type = e.type};
    st.body = ref(e, "body");
    reached = reached && e.id != bar;
    if (!reached || flag(e, "suppressed")) {
      st.status = reached ? StepState::Suppressed : StepState::NotReached;
      if (const auto it = out->bodies.find(st.body); it != out->bodies.end()) st.before = st.after = it->second;
      out->steps.push_back(std::move(st));
      continue;
    }
    const auto solidOf = [&](EntityId body) -> SolidPtr {
      const auto it = out->bodies.find(body);
      return it == out->bodies.end() ? nullptr : it->second;
    };
    st.before = solidOf(st.body);
    Outcome done;
    try {
      if (e.type == "sketch") {
        TopoDS_Face on;
        const bool onFace = text(e, "plane") == "face";
        if (onFace) {
          const doc::ShapeRef& r = shapes(e, "face").at(0);
          const SolidPtr s = solidOf(r.of);
          if (!s) throw Lost{"the body it is drawn on isn't there yet", "face", {0}};
          on = TopoDS::Face(resolve(*s, {r}, "face").at(0));  // pieces of one face lie in one plane
        }
        const Frame frame = frameOf(e, onFace ? &on : nullptr);
        st.bodies = out->bodies;
        if (!all.empty()) {
          Followed f = follow(e.id, all, frame, out->bodies, [&] { return progress && progress->cancelled(); });
          for (auto& [id, x] : f.changed) {
            if (const auto d = drawn[e.id].find(id); d != drawn[e.id].end()) d->second = x;
            out->followed.insert_or_assign(id, std::move(x));
          }
          st.message = std::move(f.warning);
        }
        auto& kept = sketches_[e.id];
        const auto same = std::find_if(kept.begin(), kept.end(), [&](const SketchPtr& s) {
          return sameFrame(s->frame, frame) && sameEntities(s->entities, drawn[e.id]);
        });
        if (same != kept.end()) {
          std::rotate(kept.begin(), same, same + 1);
        } else {
          ++ran_;
          auto s = std::make_shared<SketchState>();
          s->frame = frame;
          s->entities = drawn[e.id];
          std::vector<doc::Entity> list;
          for (const auto& [_, x] : s->entities) list.push_back(x);
          s->curves = curvesOf(list);
          s->areas = areasOf(s->curves, frame);
          kept.push_front(std::move(s));
          if (kept.size() > kKept) kept.pop_back();
        }
        st.sketch = ready[e.id] = kept.front();
        st.status = StepState::Built;
        out->steps.push_back(std::move(st));
        continue;
      }

      if (e.type == "extrude" || e.type == "revolve") {
        const auto it = ready.find(ref(e, "sketch"));
        if (it == ready.end()) bad("its sketch isn't there: it comes later, failed or is suppressed");
        const SketchPtr sketch = it->second;
        const std::string& result = text(e, "result");
        if (result == "new" && st.before) bad("its body already has a solid: add to it instead, or use another body");
        if (result != "new" && !st.before) bad("its body has no solid yet");
        const ProfileOn profile = [&](const Frame& f) {
          const Areas moved = sameFrame(f, sketch->frame) ? Areas{} : areasOf(sketch->curves, f);
          const Areas& areas = moved.areas.empty() ? sketch->areas : moved;
          if (areas.areas.empty()) {
            const size_t n = areas.openEnds.size();
            bad(n == 0 ? "there is nothing closed in the sketch"
                       : "the sketch's outline is open at " + std::to_string(n) + (n == 1 ? " place" : " places"));
          }
          try {
            return profileOf(areas, pickAreas(areas, shapes(e, "areas")));
          } catch (const Error& x) {
            if (x.kind() == ErrorKind::NotFound) throw Lost{x.what(), "areas", {}};
            throw;
          }
        };
        Props shape = e.props;  // what the tool's shape depends on
        shape.erase("result");
        shape.erase("body");
        SolidPtr target;
        std::vector<std::shared_ptr<const void>> from{sketch};
        const std::string extent = e.type == "extrude" ? text(e, "extent") : "";
        if (extent == "to_face") {
          target = solidOf(shapes(e, "target").at(0).of);
          from.push_back(target);
        }
        if (extent == "through") from.push_back(st.before);
        done = remember(e.id, 0, std::move(shape), std::move(from), [&]() -> Solid {
          if (e.type == "revolve") {
            const auto axis = axisOf(*sketch, text(e, "axis"), ref(e, "axis_line"));
            if (!axis) bad("the line it turns about isn't in its sketch");
            return revolve(profile, sketch->frame, *axis, number(e, "angle"), flag(e, "symmetric"), flag(e, "reverse"), e.id);
          }
          Extent x{Extent::Length, number(e, "length"), flag(e, "reverse"), {}};
          if (extent == "symmetric") x.kind = Extent::Symmetric;
          if (extent == "through") x.kind = Extent::Through;
          if (extent == "to_face") {
            x.kind = Extent::ToFace;
            if (!target) throw Lost{"the face it goes up to isn't there yet", "target", {0}};
            x.target = TopoDS::Face(resolve(*target, shapes(e, "target"), "target").at(0));
          }
          return extrude(profile, sketch->frame, x, st.before.get(), e.id, progress);
        });
        if (done.solid && result != "new") {
          const SolidPtr tool = done.solid;
          const Result how = result == "add" ? Result::Add : result == "cut" ? Result::Cut : Result::Keep;
          done = remember(e.id, 1, {{"result", result}}, {st.before, tool},
                          [&] { return combine(*st.before, *tool, how, e.id, progress); });
        }
      } else if (e.type == "combine") {
        const SolidPtr tool = solidOf(ref(e, "tool"));
        if (!st.before) bad("its body has no solid yet");
        if (!tool) bad("the body it combines with has no solid");
        const std::string& result = text(e, "result");
        const Result how = result == "add" ? Result::Add : result == "cut" ? Result::Cut : Result::Keep;
        done = remember(e.id, 0, e.props, {st.before, tool}, [&] { return combine(*st.before, *tool, how, e.id, progress); });
        if (done.solid && !flag(e, "keep_tool")) out->bodies.erase(ref(e, "tool"));
      } else {
        if (!st.before) bad("its body has no solid yet");
        done = remember(e.id, 0, e.props, {st.before}, [&]() -> Solid {
          if (e.type == "shell") {
            return shell(*st.before, resolve(*st.before, shapes(e, "faces"), "faces"), number(e, "thickness"), e.id, progress);
          }
          const doc::Shapes& refs = shapes(e, "edges");
          const auto edges = resolve(*st.before, refs, "edges");
          try {
            if (e.type == "fillet") return fillet(*st.before, edges, number(e, "radius"), e.id, progress);
            return chamfer(*st.before, edges, number(e, "distance"), e.id, progress);
          } catch (const EdgeError& x) {
            // From edges to the references that mean them.
            std::set<size_t> which;
            for (size_t i = 0; i < refs.size(); ++i) {
              for (const auto& s : st.before->find(refs[i]).shapes) {
                for (size_t k : x.edges()) {
                  if (s.IsSame(edges[k])) which.insert(i);
                }
              }
            }
            throw EdgeError(x.what(), {which.begin(), which.end()});
          }
        });
      }
    } catch (const Lost& x) {
      done = {nullptr, x.message, x.property, x.bad};
    } catch (const Error& x) {
      if (x.kind() == ErrorKind::Cancelled) throw;
      done = {nullptr, x.what(), "", {}};
    } catch (const Standard_Failure&) {
      done = {nullptr, "the geometry can't be worked out", "", {}};
    }
    if (done.solid) {
      out->bodies[st.body] = done.solid;
      st.status = StepState::Built;
    } else {
      st.status = StepState::Failed;
      st.message = done.message;
      st.property = done.property;
      st.bad = done.bad;
    }
    st.after = solidOf(st.body);
    out->steps.push_back(std::move(st));
  }

  // Forget what belongs to steps that are gone. Steps past the bar or suppressed keep their result.
  std::set<EntityId> alive;
  for (const auto* s : steps) alive.insert(s->id);
  std::erase_if(memo_, [&](const auto& m) { return !alive.contains(m.first.first); });
  std::erase_if(sketches_, [&](const auto& m) { return !alive.contains(m.first); });
  report(progress, 1);
  return out;
}

}  // namespace aiocad::part
