// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/shapes.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <nlohmann/json.hpp>

#include "error.h"

namespace aiocad::doc {

using nlohmann::json;

namespace {
[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::InvalidArgument, m); }

// Names are ASCII that AIO-CAD writes itself.
bool plain(const std::string& s) {
  return s.size() <= kMaxShapeName && std::all_of(s.begin(), s.end(), [](char c) { return c >= ' ' && c <= '~'; });
}
}  // namespace

void checkShapes(const PropSpec& prop, const Shapes& shapes, const std::function<const Entity*(EntityId)>& find) {
  if (shapes.size() > (prop.maxItems ? prop.maxItems : kMaxShapeRefs)) bad("'" + prop.name + "' has too many entries");
  for (const ShapeRef& s : shapes) {
    if (std::find(prop.choices.begin(), prop.choices.end(), s.kind) == prop.choices.end()) {
      bad("'" + prop.name + "' can't refer to " + (plain(s.kind) ? "'" + s.kind + "'" : "that"));
    }
    const Entity* of = find(s.of);
    // Schema 8: a mate's faces, and what is measured on a view of an assembly, are those of a part in it.
    if (!of || (s.kind == "area" ? of->type != "sketch" : of->type != (prop.name == "shapes" && of->type == "instance" ? "instance" : "body"))) {
      bad("'" + prop.name + "' points to a missing " + (s.kind == "area" ? "sketch" : "body"));
    }
    if (s.name.empty() || !plain(s.name) || !plain(s.around)) bad("'" + prop.name + "' holds an invalid name");
    if (!s.hint.empty() && s.hint.size() != kShapeHintSize) bad("'" + prop.name + "' holds an invalid shape");
    for (double x : s.hint) {
      if (!std::isfinite(x)) bad("'" + prop.name + "' holds an invalid shape");
    }
  }
}

std::vector<EntityId> stepsNamedIn(std::string_view name) {
  std::set<EntityId> out;
  bool start = true;  // of a face's name
  for (size_t i = 0; i < name.size();) {
    EntityId id = 0;
    size_t k = i;
    while (k < name.size() && name[k] >= '0' && name[k] <= '9' && k - i < 18) id = id * 10 + EntityId(name[k++] - '0');
    if (k == i) {
      start = name[i] == '<' || name[i] == '&';
      ++i;
      continue;
    }
    if (start && k < name.size() && std::string_view("/<#?").find(name[k]) != std::string_view::npos) out.insert(id);
    start = false;
    i = k;
  }
  return {out.begin(), out.end()};
}

const Entity* holeOf(const Entity& leader, const std::function<const Entity*(EntityId)>& find) {
  if (leader.type != "leader" || std::get<std::string>(leader.props.at("note")) != "hole") return nullptr;
  const Entity* hole = nullptr;
  for (const ShapeRef& r : std::get<Shapes>(leader.props.at("shapes"))) {
    for (EntityId id : stepsNamedIn(r.name)) {
      if (const Entity* e = find(id); e && e->type == "hole") hole = e;
    }
  }
  return hole;
}

namespace {

std::string sorted(std::vector<std::string> parts, char between) {
  std::sort(parts.begin(), parts.end());
  std::string out;
  for (const auto& p : parts) out += (out.empty() ? "" : std::string(1, between)) + p;
  return out;
}

std::string renamedParts(std::string_view name, char between, const std::function<EntityId(EntityId)>& to) {
  std::vector<std::string> parts(1);
  size_t depth = 0, inner = 0;
  bool id = true;  // digits here are one
  for (size_t i = 0; i < name.size(); ++i) {
    const char c = name[i];
    if (c == '>' && depth > 0 && --depth == 0) {
      parts.back() += renamedParts(name.substr(inner, i - inner), between, to) + ">";
      id = false;
    } else if (c == '<' && depth++ == 0) {
      parts.back() += c;
      inner = i + 1;
    } else if (depth > 0) {
      continue;
    } else if (c == between) {
      parts.emplace_back();
      id = true;
    } else if (id && c >= '0' && c <= '9') {
      EntityId n = 0;
      size_t k = i;
      while (k < name.size() && name[k] >= '0' && name[k] <= '9' && k - i < 18) n = n * 10 + EntityId(name[k++] - '0');
      parts.back() += std::to_string(to(n));
      i = k - 1, id = false;
    } else {
      parts.back() += c;
      id = c == '/' || c == '@';
    }
  }
  if (depth > 0) parts.back() += name.substr(inner);  // broken: as it is
  return sorted(std::move(parts), between);
}

}  // namespace

std::string renamed(std::string_view kind, std::string_view name, const std::function<EntityId(EntityId)>& to) {
  return renamedParts(name, kind == "area" ? ' ' : '&', to);
}

std::string shapesText(const Shapes& shapes) {
  json out = json::array();
  for (const ShapeRef& s : shapes) {
    out.push_back({{"kind", s.kind}, {"of", s.of}, {"name", s.name}, {"around", s.around}, {"hint", s.hint}});
  }
  return out.dump(-1, ' ', false, json::error_handler_t::replace);
}

Shapes parseShapes(std::string_view text) {
  const json j = json::parse(text.begin(), text.end(), nullptr, false);
  if (!j.is_array()) bad("shapes must be a JSON list");
  Shapes out;
  for (const json& s : j) {
    const auto str = [&](const char* key) {
      if (!s.contains(key) || !s[key].is_string()) bad(std::string("a shape needs '") + key + "'");
      return s[key].get<std::string>();
    };
    if (!s.is_object() || s.size() != 5 || !s.contains("of") || !s["of"].is_number_unsigned() || !s.contains("hint") ||
        !s["hint"].is_array()) {
      bad("a shape needs a kind, of, name, around and hint");
    }
    ShapeRef r{str("kind"), s["of"].get<EntityId>(), str("name"), str("around"), {}};
    for (const json& x : s["hint"]) {
      if (!x.is_number()) bad("a shape's hint holds numbers");
      r.hint.push_back(x.get<double>());
    }
    out.push_back(std::move(r));
  }
  return out;
}

}  // namespace aiocad::doc
