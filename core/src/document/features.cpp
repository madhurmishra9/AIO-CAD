// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/features.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "error.h"

namespace aiocad::doc {

namespace {

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

template <class T>
const T& get(const Entity& e, const char* p) {
  return std::get<T>(e.props.at(p));
}
double num(const Entity& e, const char* p) { return get<double>(e, p); }
const std::string& str(const Entity& e, const char* p) { return get<std::string>(e, p); }
size_t count(const Entity& e, const char* p) { return get<Shapes>(e, p).size(); }

void checkMedia(const Entity& e) {
  if (!isMediaId(str(e, "media"))) bad("its file has no valid name");
}

bool repeats(const Refs& r) { return std::set<EntityId>(r.begin(), r.end()).size() != r.size(); }

}  // namespace

bool isMediaId(const std::string& s) { return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos; }

void checkHole(const Entity& e) {
  const std::string& kind = str(e, "kind");
  const double d = num(e, "diameter");
  if (kind != "plain" && !(num(e, "head_diameter") > d)) bad("its head must be wider than the hole");
  if (kind == "counterbore" && !(num(e, "head_depth") > 0)) bad("its head needs a depth");
  if (kind == "counterbore" && str(e, "extent") == "depth" && !(num(e, "head_depth") < num(e, "depth"))) {
    bad("it must be deeper than its head");
  }
  if (kind == "countersink" && str(e, "extent") == "depth" &&
      !((num(e, "head_diameter") - d) / 2 / std::tan(num(e, "head_angle") * 3.14159265358979323846 / 360) < num(e, "depth"))) {
    bad("it must be deeper than its head");
  }
}

void checkPattern(const Entity& e) {
  const bool circular = str(e, "kind") == "circular";
  const int64_t a = get<int64_t>(e, "count"), b = circular ? 1 : get<int64_t>(e, "count2");
  if (a * b < 2) bad("a pattern needs at least 2 of them");
  if (a * b > kMaxCopies) bad("a pattern can have at most " + std::to_string(kMaxCopies));
  if (str(e, "axis") == "shape" && count(e, "along") != 1) bad("it needs the edge or face that gives its direction");
  if (!circular && b > 1 && str(e, "axis2") == "shape" && count(e, "along2") != 1) {
    bad("it needs the edge or face that gives its second direction");
  }
  if (repeats(get<Refs>(e, "steps"))) bad("it names a step twice");
}

void checkMirror(const Entity& e) {
  if (str(e, "plane") == "face" && count(e, "face") != 1) bad("it needs the face it is mirrored in");
  if (repeats(get<Refs>(e, "steps"))) bad("it names a step twice");
}

void checkSweep(const Entity& e) {
  if (get<Ref>(e, "sketch") == get<Ref>(e, "path")) bad("its outline and its path must be two sketches");
}

void checkLoft(const Entity& e) {
  const Refs& s = get<Refs>(e, "sections");
  if (s.size() < 2) bad("it needs at least two outlines");
  if (repeats(s)) bad("it names a sketch twice");
}

void checkDraft(const Entity& e) {
  if (count(e, "faces") == 0) bad("it needs at least one face to slant");
  if (str(e, "plane") == "face" && count(e, "neutral") != 1) bad("it needs the flat face that stays as it is");
}

void checkImported(const Entity& e) { checkMedia(e); }
void checkMesh(const Entity& e) { checkMedia(e); }

void checkInstance(const Entity& e) {
  const Numbers& p = get<Numbers>(e, "place");
  if (p.size() != 7) bad("its place needs 7 numbers");
  const double n = p[3] * p[3] + p[4] * p[4] + p[5] * p[5] + p[6] * p[6];
  if (std::abs(n - 1) > 1e-6) bad("its place needs a unit quaternion");
}

void checkMate(const Entity& e) {
  const Shapes& on = get<Shapes>(e, "shapes");
  if (on.size() != 2) bad("a mate needs two faces or edges");
  if (on[0].of == on[1].of) bad("a mate needs two different parts");
}

void checkFeatureLinks(const Entity& e, const std::function<const Entity*(EntityId)>& find) {
  if (e.type == "pattern" || e.type == "mirror") {
    for (EntityId id : get<Refs>(e, "steps")) {
      const Entity* s = find(id);
      if (id == e.id) bad("it can't repeat itself");
      if (s && get<Ref>(*s, "body") != get<Ref>(e, "body")) bad("it can only repeat steps of its own body");
    }
  } else if (e.type == "mate") {
    for (const ShapeRef& s : get<Shapes>(e, "shapes")) {
      const Entity* i = find(s.of);
      if (i && get<Ref>(*i, "owner") != get<Ref>(e, "owner")) bad("it holds parts of another assembly");
    }
  } else if (e.type == "view") {
    const bool assembly = str(e, "kind") == "assembly";
    if (assembly != (get<Ref>(e, "assembly").id != kNoEntity)) bad("only a view of an assembly names one, and it has to");
  }
}

}  // namespace aiocad::doc
