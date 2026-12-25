// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/building.h"

#include <algorithm>
#include <cmath>

#include "document/document.h"
#include "error.h"

namespace aiocad::doc {

namespace {

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

template <class T>
const T& get(const Entity& e, const char* prop) {
  return std::get<T>(e.props.at(prop));
}

void checkOutline(const Points& p) {
  if (p.size() < 3) bad("its outline needs at least 3 corners");
  double twice = 0, around = 0;
  for (size_t i = 0; i < p.size(); ++i) {
    const auto &a = p[i], &b = p[(i + 1) % p.size()];
    if (a.w != 0) bad("its outline can't have arcs");
    twice += (a.x - p[0].x) * (b.y - p[0].y) - (b.x - p[0].x) * (a.y - p[0].y);
    around += std::hypot(b.x - a.x, b.y - a.y);
  }
  if (!(std::fabs(twice) > 1e-6 * around)) bad("its outline has no area");
}

}  // namespace

std::vector<Storey> storeysOf(const std::vector<const Entity*>& entities) {
  std::vector<Storey> all;
  for (const Entity* e : entities) {
    if (e->type == "document") {
      all.push_back({kNoEntity, get<std::string>(*e, "ground_name"), 0, 0, get<double>(*e, "storey_height"),
                     get<double>(*e, "slab_thickness"), false});
    } else if (e->type == "level") {
      all.push_back({e->id, e->name, get<int64_t>(*e, "order"), 0, get<double>(*e, "height"),
                     get<double>(*e, "slab_thickness"), get<bool>(*e, "below")});
    }
  }
  if (std::none_of(all.begin(), all.end(), [](const Storey& s) { return s.id == kNoEntity; })) all.push_back({});
  std::sort(all.begin(), all.end(), [](const Storey& a, const Storey& b) {
    return a.order != b.order ? a.order < b.order : a.id < b.id;
  });
  const size_t ground = size_t(std::find_if(all.begin(), all.end(), [](const Storey& s) { return s.id == kNoEntity; }) - all.begin());
  for (size_t i = ground + 1; i < all.size(); ++i) all[i].floor = all[i - 1].floor + all[i - 1].height;
  for (size_t i = ground; i-- > 0;) all[i].floor = all[i + 1].floor - all[i].height;
  return all;
}

namespace {
std::vector<Storey> storeysAmong(const std::vector<Entity>& found) {
  std::vector<const Entity*> at;
  for (const Entity& e : found) at.push_back(&e);
  return storeysOf(at);
}
}  // namespace

std::vector<Storey> storeysOf(const Document& d) {
  std::vector<Entity> found;
  if (auto e = d.get(kDocumentEntity)) found.push_back(std::move(*e));
  for (EntityId id : d.list("level")) {
    if (auto e = d.get(id)) found.push_back(std::move(*e));
  }
  return storeysAmong(found);
}

std::vector<Storey> pendingStoreysOf(const Document& d) {
  std::vector<Entity> found;
  if (auto e = d.getPending(kDocumentEntity)) found.push_back(std::move(*e));
  for (EntityId id : d.listPending("level")) {
    if (auto e = d.getPending(id)) found.push_back(std::move(*e));
  }
  return storeysAmong(found);
}

const Storey& storeyAt(const std::vector<Storey>& all, EntityId id) {
  const Storey* ground = &all.front();
  for (const Storey& s : all) {
    if (s.id == id) return s;
    if (s.id == kNoEntity) ground = &s;
  }
  return *ground;
}

void checkLevel(const Entity& e) {
  if (get<int64_t>(e, "order") == 0) bad("0 is the ground floor's place");
}

void checkStair(const Entity& e) {
  const int64_t steps = get<int64_t>(e, "steps"), first = get<int64_t>(e, "first");
  if (steps == 1) bad("a stair needs at least 2 steps");
  if (steps && first >= steps) bad("its first flight has as many steps as the stair");
}

void checkBeam(const Entity& e) {
  const Point a = get<Point>(e, "start"), b = get<Point>(e, "end");
  if (std::hypot(b.x - a.x, b.y - a.y) < 1e-6) bad("its ends are the same point");
}

void checkSlab(const Entity& e) { checkOutline(get<Points>(e, "vertices")); }

void checkRoof(const Entity& e) {
  const Points& p = get<Points>(e, "vertices");
  if (!p.empty()) checkOutline(p);
  for (double g : get<Numbers>(e, "gables")) {
    if (!(g >= 0) || g != std::floor(g) || g > 1e6 || (!p.empty() && g >= double(p.size()))) bad("its gables name edges it doesn't have");
  }
}

void checkImage(const Entity& e) {
  const std::string& m = get<std::string>(e, "media");
  if (m.empty()) return;  // none yet
  if (m.size() != 64 || m.find_first_not_of("0123456789abcdef") != std::string::npos) bad("its picture has no valid name");
}

void checkOnFloor(const Entity& e, const std::function<const Entity*(EntityId)>& find) {
  const Entity* wall = find(get<Ref>(e, "wall").id);
  if (wall && wall->props.at("owner") != e.props.at("owner")) bad("it is on another floor than its wall");
}

}  // namespace aiocad::doc
