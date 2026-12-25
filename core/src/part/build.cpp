// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/build.h"

#include <algorithm>
#include <functional>
#include <set>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Torus.hxx>

#include "document/features.h"
#include "document/geometry.h"
#include "document/schema.h"
#include "geom/exchange.h"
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

// What a step added to its body or cut from it, for the steps that repeat it.
struct Tool {
  SolidPtr solid;
  Result how;
};

using SolidOf = std::function<SolidPtr(EntityId)>;

// The one face or edge a property names, on whichever body it is.
TopoDS_Shape named(const doc::Entity& e, const char* property, const SolidOf& solidOf) {
  const doc::ShapeRef& r = shapes(e, property).at(0);
  const SolidPtr s = solidOf(r.of);
  if (!s) throw Lost{"the body it refers to isn't there yet", property, {0}};
  return resolve(*s, {r}, property).at(0);
}

// The outward normal of a flat face, at its plane's origin.
gp_Ax3 planeOf(const TopoDS_Face& f, const char* need) {
  const BRepAdaptor_Surface a(f);
  if (a.GetType() != GeomAbs_Plane) bad(need);
  gp_Dir n = a.Plane().Axis().Direction();
  if (!a.Plane().Direct()) n.Reverse();
  if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
  return {a.Plane().Location(), n};
}

// A direction with a place: a base axis, a straight edge, the axis of a round edge or face, or
// square to a flat face.
gp_Ax1 axisOf(const doc::Entity& e, const char* axis, const char* shape, const SolidOf& solidOf) {
  const std::string& a = text(e, axis);
  if (a != "shape") return {gp_Pnt(0, 0, 0), a == "x" ? gp_Dir(1, 0, 0) : a == "y" ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1)};
  const TopoDS_Shape s = named(e, shape, solidOf);
  if (s.ShapeType() == TopAbs_EDGE) {
    const BRepAdaptor_Curve c(TopoDS::Edge(s));
    if (c.GetType() == GeomAbs_Line) return c.Line().Position();
    if (c.GetType() == GeomAbs_Circle) return c.Circle().Axis();
    bad("that edge has no direction: choose a straight or round one");
  }
  const TopoDS_Face f = TopoDS::Face(s);
  const BRepAdaptor_Surface c(f);
  switch (c.GetType()) {
    case GeomAbs_Plane: return planeOf(f, "").Axis();
    case GeomAbs_Cylinder: return c.Cylinder().Axis();
    case GeomAbs_Cone: return c.Cone().Axis();
    case GeomAbs_Torus: return c.Torus().Axis();
    default: bad("that face has no direction: choose a flat or round one");
  }
}

// A base plane moved along its normal, or a flat face with its normal into the body.
gp_Ax3 planeFor(const doc::Entity& e, const char* face, const SolidOf& solidOf) {
  const std::string& p = text(e, "plane");
  gp_Ax3 a;
  if (p == "face") {
    a = planeOf(TopoDS::Face(named(e, face, solidOf)), "it needs a flat face");
    a = gp_Ax3(a.Location(), a.Direction().Reversed());
  } else {
    a = gp_Ax3(gp_Pnt(0, 0, 0), p == "xy" ? gp_Dir(0, 0, 1) : p == "xz" ? gp_Dir(0, 1, 0) : gp_Dir(1, 0, 0));
  }
  a.Translate(gp_Vec(a.Direction()) * number(e, "offset"));
  return a;
}

std::vector<Copy> copiesOf(const doc::Entity& e, const SolidOf& solidOf) {
  std::vector<Copy> out;
  if (e.type == "mirror") {
    const gp_Ax3 plane = planeFor(e, "face", solidOf);
    gp_Trsf t;
    t.SetMirror(plane.Ax2());
    return {{t, ""}};
  }
  const auto whole = [&](const char* p) { return std::get<int64_t>(e.props.at(p)); };
  const gp_Ax1 axis = axisOf(e, "axis", "along", solidOf);
  const int64_t n = whole("count");
  const double side = flag(e, "reverse") ? -1 : 1;
  if (text(e, "kind") == "circular") {
    const double angle = number(e, "angle"), step = angle >= 360 - 1e-9 ? 360.0 / double(n) : angle / double(n - 1);
    for (int64_t i = 1; i < n; ++i) {
      gp_Trsf t;
      t.SetRotation(axis, side * step * double(i) * geom2d::kPi / 180);
      out.push_back({t, "*" + std::to_string(i + 1)});
    }
    return out;
  }
  const int64_t m = whole("count2");
  const gp_Vec one = gp_Vec(axis.Direction()) * (side * number(e, "distance"));
  gp_Vec other;
  if (m > 1) {
    other = gp_Vec(axisOf(e, "axis2", "along2", solidOf).Direction()) * ((flag(e, "reverse2") ? -1 : 1) * number(e, "distance2"));
    if (n > 1 && gp_Dir(one).IsParallel(gp_Dir(other), 1e-6)) bad("its two directions are the same");
  }
  for (int64_t k = 0; k < m; ++k) {
    for (int64_t i = 0; i < n; ++i) {
      if (i == 0 && k == 0) continue;
      gp_Trsf t;
      t.SetTranslation(one * double(i) + other * double(k));
      out.push_back({t, "*" + std::to_string(i + 1) + (k ? "." + std::to_string(k + 1) : "")});
    }
  }
  return out;
}

// Where a sketch's holes go: its points, and the middles of its circles.
std::vector<HoleAt> holesOf(const SketchState& s) {
  std::vector<HoleAt> out;
  for (const auto& [id, e] : s.entities) {
    if ((e.type != "point" && e.type != "circle") || flag(e, "construction")) continue;
    const auto p = std::get<doc::Point>(e.props.at(e.type == "point" ? "position" : "centre"));
    const auto same = [&](const HoleAt& h) { return geom2d::norm(h.at - geom2d::Vec2{p.x, p.y}) < 1e-6; };
    if (std::none_of(out.begin(), out.end(), same)) out.push_back({std::to_string(id), {p.x, p.y}});
  }
  if (out.size() > size_t(doc::kMaxCopies)) bad("the sketch has too many points: at most " + std::to_string(doc::kMaxCopies));
  return out;
}

HoleForm formOf(const doc::Entity& e) {
  HoleForm h;
  const std::string& kind = text(e, "kind");
  h.head = kind == "plain" ? HoleForm::Plain : kind == "counterbore" ? HoleForm::Counterbore : HoleForm::Countersink;
  h.diameter = number(e, "diameter"), h.depth = number(e, "depth"), h.tip = number(e, "tip");
  h.through = text(e, "extent") == "through", h.reverse = flag(e, "reverse");
  h.headDiameter = number(e, "head_diameter"), h.headDepth = number(e, "head_depth"), h.headAngle = number(e, "head_angle");
  return h;
}

Result resultOf(const std::string& r) { return r == "cut" ? Result::Cut : r == "keep" ? Result::Keep : Result::Add; }

}  // namespace

const StepState* PartState::step(EntityId id) const {
  for (const auto& s : steps) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

SolidPtr solidOf(const PartState& state, const ShapeRef& ref) {
  const bool cut = state.section && ref.name.find(kCutFace) != std::string::npos;
  const auto& from = cut ? state.section->bodies : state.bodies;
  if (const auto body = from.find(ref.of); body != from.end()) return body->second;
  if (cut) return nullptr;
  for (const auto& [_, a] : state.assemblies) {
    if (const auto i = a->instances.find(ref.of); i != a->instances.end()) return placed(i->second.solid, i->second.place);
  }
  return nullptr;
}

Placement placementOf(const doc::Entity& e) {
  return {number(e, "x"), number(e, "y"), number(e, "z"), number(e, "rx"), number(e, "ry"), number(e, "rz"), number(e, "scale")};
}
decltype(doc::Entity::props) placeOf(const doc::Entity& e) {
  decltype(doc::Entity::props) out;
  for (const char* p : {"x", "y", "z", "rx", "ry", "rz", "scale"}) out.emplace(p, e.props.at(p));
  return out;
}

bool concernsParts(const doc::Entity& e) {
  // What belongs to a block is redrawn with it, not built; its owner isn't known here.
  return e.type == "body" || e.type == "assembly" || e.type == "mesh" || e.type == "document" || e.type == "projection" || isStep(e) || ref(e, "owner") != 0;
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
    if (sketchIds.contains(ref(e, "owner")) && (doc::isCurveType(e.type) || e.type == "point")) drawn[ref(e, "owner")].emplace(e.id, e);
  }
  std::stable_sort(steps.begin(), steps.end(), [](const auto* a, const auto* b) {
    const double x = number(*a, "order"), y = number(*b, "order");
    return x != y ? x < y : a->id < b->id;
  });

  std::map<EntityId, SketchPtr> ready;
  std::map<EntityId, std::vector<Tool>> tools;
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

      const auto sketchFor = [&](EntityId id, const char* what) -> SketchPtr {
        const auto it = ready.find(id);
        if (it == ready.end()) bad(std::string(what) + " isn't there: it comes later, failed or is suppressed");
        return it->second;
      };
      // The chosen areas of a sketch, on its own plane or on another.
      const auto profileFrom = [&](const SketchPtr& sketch, const doc::Shapes& chosen) -> ProfileOn {
        return [sketch, &chosen](const Frame& f) {
          const Areas moved = sameFrame(f, sketch->frame) ? Areas{} : areasOf(sketch->curves, f);
          const Areas& areas = moved.areas.empty() ? sketch->areas : moved;
          if (areas.areas.empty()) {
            const size_t n = areas.openEnds.size();
            bad(n == 0 ? "there is nothing closed in the sketch"
                       : "the sketch's outline is open at " + std::to_string(n) + (n == 1 ? " place" : " places"));
          }
          try {
            return profileOf(areas, pickAreas(areas, chosen));
          } catch (const Error& x) {
            if (x.kind() == ErrorKind::NotFound) throw Lost{x.what(), "areas", {}};
            throw;
          }
        };
      };
      Props shape = e.props;  // what a tool's shape depends on
      shape.erase("result");
      shape.erase("body");
      const auto checkResult = [&](const std::string& result) {
        if (result == "new" && st.before) bad("its body already has a solid: add to it instead, or use another body");
        if (result != "new" && !st.before) bad("its body has no solid yet");
      };
      // The tool becomes the body, or changes it.
      const auto use = [&](const std::string& result) {
        if (!done.solid) return;
        const SolidPtr tool = done.solid;
        if (result != "keep") tools[e.id] = {{tool, resultOf(result)}};
        if (result == "new") return;
        done = remember(e.id, 1, {{"result", result}}, {st.before, tool},
                        [&] { return combine(*st.before, *tool, resultOf(result), e.id, progress); });
      };

      if (e.type == "extrude" || e.type == "revolve") {
        const SketchPtr sketch = sketchFor(ref(e, "sketch"), "its sketch");
        const std::string& result = text(e, "result");
        checkResult(result);
        const ProfileOn profile = profileFrom(sketch, shapes(e, "areas"));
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
        use(result);
      } else if (e.type == "sweep") {
        const SketchPtr sketch = sketchFor(ref(e, "sketch"), "its sketch"), path = sketchFor(ref(e, "path"), "its path");
        checkResult(text(e, "result"));
        done = remember(e.id, 0, std::move(shape), {sketch, path}, [&] {
          return sweep(profileFrom(sketch, shapes(e, "areas"))(sketch->frame), path->curves, path->frame, e.id, progress);
        });
        use(text(e, "result"));
      } else if (e.type == "loft") {
        std::vector<SketchPtr> sections;
        for (EntityId id : std::get<doc::Refs>(e.props.at("sections"))) sections.push_back(sketchFor(id, "one of its sketches"));
        checkResult(text(e, "result"));
        done = remember(e.id, 0, std::move(shape), {sections.begin(), sections.end()}, [&] {
          std::vector<Profile> outlines;
          for (const SketchPtr& s : sections) outlines.push_back(profileFrom(s, {})(s->frame));
          return loft(outlines, flag(e, "ruled"), e.id, progress);
        });
        use(text(e, "result"));
      } else if (e.type == "hole") {
        const SketchPtr sketch = sketchFor(ref(e, "sketch"), "its sketch");
        checkResult("cut");
        const HoleForm form = formOf(e);
        for (const char* p : {"thread", "thread_depth"}) shape.erase(p);
        done = remember(e.id, 0, std::move(shape), {sketch, form.through ? st.before : nullptr},
                        [&] { return holes(holesOf(*sketch), sketch->frame, form, st.before.get(), e.id); });
        if (const SolidPtr tool = done.solid) {
          tools[e.id] = {{tool, Result::Cut}};
          done = remember(e.id, 1, {}, {st.before, tool}, [&] { return combineAll(*st.before, *tool, Result::Cut, e.id, progress); });
        }
      } else if (e.type == "pattern" || e.type == "mirror") {
        checkResult("add");
        std::vector<Tool> of;
        const doc::Refs& repeated = std::get<doc::Refs>(e.props.at("steps"));
        for (EntityId id : repeated) {
          const auto t = tools.find(id);
          if (t == tools.end()) bad("a step it repeats isn't there: it comes later, failed, is suppressed or keeps only an overlap");
          of.insert(of.end(), t->second.begin(), t->second.end());
        }
        if (repeated.empty()) of.push_back({st.before, Result::Add});
        const std::vector<Copy> to = copiesOf(e, solidOf);
        if (to.size() * of.size() > size_t(doc::kMaxCopies)) bad("that would be more than " + std::to_string(doc::kMaxCopies) + " copies");
        doc::Numbers places;  // they depend on faces and edges too, so the copies are made from them
        for (const Copy& c : to) {
          for (int r = 1; r <= 3; ++r) {
            for (int k = 1; k <= 4; ++k) places.push_back(c.by.Value(r, k));
          }
        }
        const Props from{{"places", std::move(places)}, {"count", e.type == "pattern" ? e.props.at("count") : doc::Value(int64_t(1))}};
        std::vector<Tool> made;
        done.solid = st.before;
        for (size_t i = 0; i < of.size() && done.solid; ++i) {
          const SolidPtr source = of[i].solid, body = done.solid;
          done = remember(e.id, int(2 * i), from, {source}, [&] { return copies(*source, to, e.id, progress); });
          if (!done.solid) break;
          const SolidPtr tool = done.solid;
          made.push_back({tool, of[i].how});
          done = remember(e.id, int(2 * i + 1), {}, {body, tool}, [&] { return combineAll(*body, *tool, of[i].how, e.id, progress); });
        }
        if (done.solid) tools[e.id] = std::move(made);
      } else if (e.type == "imported") {
        checkResult("new");
        const std::string id = text(e, "media");
        const auto file = files_ ? files_(id) : nullptr;
        if (!file) bad("the file it was imported from is missing");
        const bool iges = text(e, "format") == "iges";
        const auto index = std::get<int64_t>(e.props.at("index"));
        done = remember(e.id, 1, {{"index", index}, {"iges", iges}}, {file}, [&] {
          const auto in = geom::readExchange(*file, iges, progress);
          if (size_t(index) > in->solids.size()) bad("there is no such solid in its file");
          const TopoDS_Shape& solid = in->solids[size_t(index - 1)].solid;
          if (solid.IsNull()) bad("the solid is damaged in its file");
          return imported(solid, e.id);
        });
        if (const SolidPtr from = done.solid) done = remember(e.id, 0, placeOf(e), {from}, [&] { return placed(*from, placementOf(e), e.id); });
      } else if (e.type == "combine") {
        const SolidPtr tool = solidOf(ref(e, "tool"));
        if (!st.before) bad("its body has no solid yet");
        if (!tool) bad("the body it combines with has no solid");
        const std::string& result = text(e, "result");
        done = remember(e.id, 0, e.props, {st.before, tool},
                        [&] { return combine(*st.before, *tool, resultOf(result), e.id, progress); });
        if (done.solid && !flag(e, "keep_tool")) out->bodies.erase(ref(e, "tool"));
      } else {
        if (!st.before) bad("its body has no solid yet");
        std::vector<std::shared_ptr<const void>> from{st.before};
        if (e.type == "draft" && text(e, "plane") == "face") from.push_back(solidOf(shapes(e, "neutral").at(0).of));
        done = remember(e.id, 0, e.props, std::move(from), [&]() -> Solid {
          if (e.type == "shell") {
            return shell(*st.before, resolve(*st.before, shapes(e, "faces"), "faces"), number(e, "thickness"), e.id, progress);
          }
          if (e.type == "draft") {
            const auto faces = resolve(*st.before, shapes(e, "faces"), "faces");
            return draft(*st.before, faces, planeFor(e, "neutral", solidOf), number(e, "angle"), flag(e, "reverse"), e.id, progress);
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
