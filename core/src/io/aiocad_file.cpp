// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/aiocad_file.h"

#include "document/box.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <set>
#include <string_view>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "document/shapes.h"
#include "error.h"
#include "io/atomic_file.h"
#include "io/thumbnail.h"

namespace aiocad::io {

using nlohmann::json;
namespace doc = aiocad::doc;

namespace {

constexpr const char* kManifest = "manifest.json";
constexpr const char* kDocument = "document.json";
constexpr const char* kThumbnail = "thumb.png";
const std::string kMedia = "media/";
constexpr const char* kFormatName = "aiocad";
// Fixed member timestamps keep saved files byte-identical for identical documents.
constexpr MZ_TIME_T kMemberTime = 1577836800;  // 2020-01-01

[[noreturn]] void bad(const std::string& msg) { throw Error(ErrorKind::Format, msg); }

// Schema upgrades: kUpgrades[i] turns a schema i+1 document.json into schema i+2.
using Upgrade = void (*)(json& document);
// Add one entry per new schema; documentFromJson runs them in order.
json encodeValue(const doc::Value& v);
doc::Value decodeValue(const json& j, const std::string& where);

// 1 → 2 (M2): the document and layers gained properties (drawing settings, dimension style,
// layer line types and weights); give them their defaults. New entity types need nothing.
void upgrade1to2(json& d) {
  if (!d.is_object() || !d.contains("entities") || !d["entities"].is_array()) return;  // reported later
  for (json& e : d["entities"]) {
    if (!e.is_object() || !e.contains("type") || !e["type"].is_string() || !e.contains("props") ||
        !e["props"].is_object()) {
      continue;
    }
    const std::string type = e["type"].get<std::string>();
    if (type != "document" && type != "layer") continue;
    const doc::TypeSpec* t = doc::findType(type);
    for (const auto& ps : t->props) {
      if (!e["props"].contains(ps.name)) e["props"][ps.name] = encodeValue(ps.def);
    }
  }
}

// Gives entities of these types the properties they lack, with their defaults.
void addDefaults(json& d, std::initializer_list<std::string_view> types) {
  if (!d.is_object() || !d.contains("entities") || !d["entities"].is_array()) return;  // reported later
  for (json& e : d["entities"]) {
    if (!e.is_object() || !e.contains("type") || !e["type"].is_string() || !e.contains("props") ||
        !e["props"].is_object()) {
      continue;
    }
    const std::string type = e["type"].get<std::string>();
    if (std::find(types.begin(), types.end(), type) == types.end()) continue;
    for (const auto& ps : doc::findType(type)->props) {
      if (!e["props"].contains(ps.name)) e["props"][ps.name] = encodeValue(ps.def);
    }
  }
}

// 2 → 3 (M3, ADR-019): plan settings on the document, the original handle on raw DXF records
// (empty: M2 didn't keep it) and the library source on blocks. New entity types need nothing.
void upgrade2to3(json& d) { addDefaults(d, {"document", "dxf_raw", "block"}); }

// 3 → 4 (M4, ADR-020): dimensions and hatches can be attached to geometry; old ones aren't.
void upgrade3to4(json& d) { addDefaults(d, {"dimension", "hatch"}); }

// 4 → 5 (M5, ADR-021): the document gained the rollback bar, and boxes became parts: the body
// keeps the box's id, name, layer and colour. A box that isn't right stays and is refused later.
void upgrade4to5(json& d) {
  addDefaults(d, {"document"});
  if (!d.is_object() || !d.contains("entities") || !d["entities"].is_array()) return;
  if (!d.contains("next_id") || !d["next_id"].is_number_unsigned()) return;
  uint64_t next = d["next_id"].get<uint64_t>();
  json added = json::array();
  int boxes = 0;
  double order = 0;
  for (json& e : d["entities"]) {
    if (!e.is_object() || !e.contains("type") || e["type"] != "box" || !e.contains("props") || !e["props"].is_object()) continue;
    if (!e.contains("id") || !e["id"].is_number_unsigned() || next > (uint64_t(1) << 62)) continue;
    doc::BoxShape b;
    std::map<std::string, double*> numbers{{"x", &b.x},         {"y", &b.y},         {"z", &b.z},
                                           {"width", &b.width}, {"depth", &b.depth}, {"height", &b.height}};
    const json& props = e["props"];
    bool good = props.size() == numbers.size() + 2 && props.contains("layer") && props.contains("colour");
    for (const auto& [name, to] : numbers) {
      if (!props.contains(name)) good = false;
      if (!good) break;
      const doc::Value v = decodeValue(props[name], "box property '" + name + "'");
      good = std::holds_alternative<double>(v);
      if (good) *to = std::get<double>(v);
    }
    std::map<std::string, std::string, std::less<>> exprs;
    if (good && e.contains("exprs")) {
      good = e["exprs"].is_object();
      for (const auto& [prop, text] : e["exprs"].items()) {
        good = good && numbers.contains(prop) && text.is_string();
        if (good) exprs[prop] = text.get<std::string>();
      }
    }
    if (!good || !(b.width > 0 && b.depth > 0 && b.height > 0)) continue;
    ++boxes;
    const json layer = props["layer"], colour = props["colour"];
    for (const doc::Entity& part : doc::boxParts(e["id"].get<uint64_t>(), next, b, exprs)) {
      const doc::TypeSpec* t = doc::findType(part.type);
      json own = json::object();
      for (const auto& ps : t->props) {
        const auto it = part.props.find(ps.name);
        own[ps.name] = encodeValue(it == part.props.end() ? ps.def : it->second);
      }
      if (own.contains("layer")) own["layer"] = layer;
      if (t->step) own["order"] = encodeValue(++order);
      json je = {{"id", part.id}, {"type", part.type}, {"props", std::move(own)}};
      je["name"] = t->step ? t->displayName + " " + std::to_string(boxes) : "";
      if (!part.exprs.empty()) je["exprs"] = part.exprs;
      added.push_back(std::move(je));
      ++next;
    }
    e["type"] = "body";
    e["props"] = {{"layer", layer}, {"colour", colour}, {"visible", encodeValue(true)}};
    e.erase("exprs");
  }
  for (json& e : added) d["entities"].push_back(std::move(e));
  d["next_id"] = next;
}

// 5 → 6 (M6, ADR-022): dimensions can be on a view, inserts can fill in fields; old ones aren't
// and don't.
void upgrade5to6(json& d) { addDefaults(d, {"dimension", "insert"}); }

// 6 → 7 (M6b, ADR-023): the drawing became the ground floor. A floor above it would lie on its walls.
void upgrade6to7(json& d) {
  addDefaults(d, {"block", "view", "wall", "opening", "room", "column", "plot", "north_arrow"});
  if (d.is_object() && d.contains("entities") && d["entities"].is_array()) {
    for (json& e : d["entities"]) {
      if (!e.is_object() || !e.contains("type") || e["type"] != "document" || !e.contains("props") || !e["props"].is_object()) continue;
      json& p = e["props"];
      double height = 0;
      for (const char* part : {"wall_height", "slab_thickness"}) {
        if (p.contains(part) && p[part].is_object() && p[part].contains("number") && p[part]["number"].is_number()) {
          height += p[part]["number"].get<double>();
        }
      }
      if (height > 0 && height <= doc::kMaxLength && !p.contains("storey_height")) p["storey_height"] = encodeValue(height);
    }
  }
  addDefaults(d, {"document"});
}

// 7 → 8 (M7, ADR-024): bodies have a material, views may show an assembly.
void upgrade7to8(json& d) { addDefaults(d, {"body", "view", "leader", "table"}); }

// 8 → 9 (M8, ADR-025): dimension styles, fonts in leaders and tables.
void upgrade8to9(json& d) { addDefaults(d, {"document", "dimension", "leader", "table"}); }

constexpr Upgrade kUpgrades[] = {upgrade1to2, upgrade2to3, upgrade3to4, upgrade4to5, upgrade5to6,
                                  upgrade6to7, upgrade7to8, upgrade8to9};
static_assert(std::size(kUpgrades) == kSchemaVersion - 1);

json encodeValue(const doc::Value& v) {
  switch (doc::kindOf(v)) {
    case doc::ValueKind::Number: return {{"number", std::get<double>(v)}};
    case doc::ValueKind::Int: return {{"int", std::get<int64_t>(v)}};
    case doc::ValueKind::Bool: return {{"bool", std::get<bool>(v)}};
    case doc::ValueKind::String: return {{"string", std::get<std::string>(v)}};
    case doc::ValueKind::Colour: {
      char hex[10];
      std::snprintf(hex, sizeof hex, "#%08" PRIX32, std::get<doc::Colour>(v).rgba);
      return {{"colour", hex}};
    }
    case doc::ValueKind::Ref: return {{"ref", std::get<doc::Ref>(v).id}};
    case doc::ValueKind::Point: {
      const auto& p = std::get<doc::Point>(v);
      return {{"point", {p.x, p.y}}};
    }
    case doc::ValueKind::Points: {
      json a = json::array();
      for (const auto& p : std::get<doc::Points>(v)) a.push_back({p.x, p.y, p.w});
      return {{"points", std::move(a)}};
    }
    case doc::ValueKind::Numbers: return {{"numbers", std::get<doc::Numbers>(v)}};
    case doc::ValueKind::Anchors: {
      json a = json::array();
      for (const auto& x : std::get<doc::Anchors>(v)) a.push_back({x.id, x.part});
      return {{"anchors", std::move(a)}};
    }
    case doc::ValueKind::Shapes: {
      json a = json::array();
      for (const auto& s : std::get<doc::Shapes>(v)) a.push_back({s.kind, s.of, s.name, s.around, s.hint});
      return {{"shapes", std::move(a)}};
    }
    case doc::ValueKind::Strings: return {{"strings", std::get<doc::Strings>(v)}};
    case doc::ValueKind::Refs: return {{"refs", std::get<doc::Refs>(v)}};
  }
  return nullptr;
}

doc::Value decodeValue(const json& j, const std::string& where) {
  if (!j.is_object() || j.size() != 1) bad(where + ": a value must be an object with one key");
  const auto it = j.begin();  // (not items(): its proxy would dangle)
  const std::string& kind = it.key();
  const json& v = it.value();
  if (kind == "number") {
    if (!v.is_number()) bad(where + ": 'number' must be a number");
    return v.get<double>();
  }
  if (kind == "int") {
    if (!v.is_number_integer()) bad(where + ": 'int' must be an integer");
    return v.get<int64_t>();
  }
  if (kind == "bool") {
    if (!v.is_boolean()) bad(where + ": 'bool' must be true or false");
    return v.get<bool>();
  }
  if (kind == "string") {
    if (!v.is_string()) bad(where + ": 'string' must be a string");
    return v.get<std::string>();
  }
  if (kind == "colour") {
    if (!v.is_string()) bad(where + ": 'colour' must be \"#RRGGBBAA\"");
    const std::string s = v.get<std::string>();
    if (s.size() != 9 || s[0] != '#') bad(where + ": 'colour' must be \"#RRGGBBAA\"");
    uint32_t rgba = 0;
    for (size_t i = 1; i < 9; ++i) {
      const char c = s[i];
      uint32_t d;
      if (c >= '0' && c <= '9') d = uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') d = uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') d = uint32_t(c - 'A' + 10);
      else bad(where + ": 'colour' must be \"#RRGGBBAA\"");
      rgba = (rgba << 4) | d;
    }
    return doc::Colour{rgba};
  }
  if (kind == "ref") {
    if (!v.is_number_unsigned()) bad(where + ": 'ref' must be an entity id");
    return doc::Ref{v.get<uint64_t>()};
  }
  auto numbersOf = [&](const json& a, size_t n, const char* what) {
    if (!a.is_array() || (n && a.size() != n)) bad(where + ": '" + what + "' has the wrong shape");
    std::vector<double> out;
    out.reserve(a.size());
    for (const json& x : a) {
      if (!x.is_number()) bad(where + ": '" + what + "' must hold numbers");
      out.push_back(x.get<double>());
    }
    return out;
  };
  if (kind == "point") {
    const auto xy = numbersOf(v, 2, "point");
    return doc::Point{xy[0], xy[1]};
  }
  if (kind == "points") {
    if (!v.is_array()) bad(where + ": 'points' must be an array");
    if (v.size() > doc::kMaxListItems) bad(where + ": too many points");
    doc::Points pts;
    pts.reserve(v.size());
    for (const json& q : v) {
      const auto xyw = numbersOf(q, 3, "points");
      pts.push_back({xyw[0], xyw[1], xyw[2]});
    }
    return pts;
  }
  if (kind == "numbers") {
    if (v.is_array() && v.size() > doc::kMaxListItems) bad(where + ": too many numbers");
    return numbersOf(v, 0, "numbers");
  }
  if (kind == "anchors") {
    if (!v.is_array()) bad(where + ": 'anchors' must be an array");
    if (v.size() > doc::kMaxListItems) bad(where + ": too many anchors");
    doc::Anchors out;
    out.reserve(v.size());
    for (const json& a : v) {
      if (!a.is_array() || a.size() != 2 || !a[0].is_number_unsigned() || !a[1].is_string()) {
        bad(where + ": an anchor is an entity id and a part");
      }
      out.push_back({a[0].get<uint64_t>(), a[1].get<std::string>()});
    }
    return out;
  }
  if (kind == "shapes") {
    if (!v.is_array()) bad(where + ": 'shapes' must be an array");
    if (v.size() > doc::kMaxShapeRefs) bad(where + ": too many shapes");
    doc::Shapes out;
    out.reserve(v.size());
    for (const json& s : v) {
      if (!s.is_array() || s.size() != 5 || !s[0].is_string() || !s[1].is_number_unsigned() || !s[2].is_string() ||
          !s[3].is_string()) {
        bad(where + ": a shape is a kind, an entity id, two names and numbers");
      }
      if (s[4].is_array() && s[4].size() > doc::kShapeHintSize) bad(where + ": a shape has too many numbers");
      out.push_back({s[0].get<std::string>(), s[1].get<uint64_t>(), s[2].get<std::string>(), s[3].get<std::string>(),
                     numbersOf(s[4], 0, "shapes")});
    }
    return out;
  }
  if (kind == "strings") {
    if (!v.is_array()) bad(where + ": 'strings' must be an array");
    if (v.size() > doc::kMaxListItems) bad(where + ": too many strings");
    doc::Strings out;
    out.reserve(v.size());
    for (const json& x : v) {
      if (!x.is_string()) bad(where + ": 'strings' must hold strings");
      out.push_back(x.get<std::string>());
    }
    return out;
  }
  if (kind == "refs") {
    if (!v.is_array()) bad(where + ": 'refs' must be an array");
    if (v.size() > doc::kMaxListItems) bad(where + ": too many refs");
    doc::Refs out;
    out.reserve(v.size());
    for (const json& x : v) {
      if (!x.is_number_unsigned()) bad(where + ": 'refs' must hold entity ids");
      out.push_back(x.get<uint64_t>());
    }
    return out;
  }
  bad(where + ": unknown value kind '" + kind + "'");
}

json parseJson(std::string_view text, const char* member, int maxDepth) {
  // Depth-limited parse: deeply nested input can't exhaust the stack.
  json::parser_callback_t limit = [maxDepth, member](int depth, json::parse_event_t, json&) {
    if (depth > maxDepth) bad(std::string(member) + " is nested too deeply");
    return true;
  };
  try {
    return json::parse(text.begin(), text.end(), limit);
  } catch (const json::exception& e) {
    bad(std::string(member) + " is not valid JSON (" + e.what() + ")");
  }
}

struct ZipReader {
  // Our own bounds-checked reader instead of mz_zip_reader_init_mem: miniz's in-memory reader
  // forms an out-of-range pointer for offsets past the end (UB found by the fuzzer).
  struct Source {
    const uint8_t* data;
    size_t size;
  };
  static size_t readAt(void* opaque, mz_uint64 offset, void* buf, size_t n) {
    const auto* src = static_cast<const Source*>(opaque);
    if (offset >= src->size) return 0;
    const size_t avail = src->size - size_t(offset);
    const size_t count = n < avail ? n : avail;
    std::memcpy(buf, src->data + offset, count);
    return count;
  }

  Source src;
  mz_zip_archive zip{};
  ZipReader(const uint8_t* data, size_t size) : src{data, size} {
    zip.m_pRead = &ZipReader::readAt;
    zip.m_pIO_opaque = &src;
    if (!data || !mz_zip_reader_init(&zip, size, 0)) bad("not an AIO-CAD file (not a zip archive)");
  }
  ~ZipReader() { mz_zip_reader_end(&zip); }
  ZipReader(const ZipReader&) = delete;
  ZipReader& operator=(const ZipReader&) = delete;

  std::string read(const char* name, size_t maxBytes, bool required) {
    const int idx = mz_zip_reader_locate_file(&zip, name, nullptr, 0);
    if (idx < 0) {
      if (required) bad(std::string("not an AIO-CAD file (no ") + name + ")");
      return {};
    }
    mz_zip_archive_file_stat st{};
    if (!mz_zip_reader_file_stat(&zip, mz_uint(idx), &st)) bad(std::string(name) + " is damaged");
    if (st.m_is_directory || st.m_is_encrypted || !st.m_is_supported) bad(std::string(name) + " can't be read");
    if (st.m_uncomp_size > maxBytes) bad(std::string(name) + " is too large");
    std::string out(size_t(st.m_uncomp_size), '\0');
    if (!out.empty() && !mz_zip_reader_extract_to_mem(&zip, mz_uint(idx), out.data(), out.size(), 0)) {
      bad(std::string(name) + " is damaged (" + mz_zip_get_error_string(mz_zip_get_last_error(&zip)) + ")");
    }
    return out;
  }
};

void addMember(mz_zip_archive& zip, const char* name, const void* data, size_t size, mz_uint level = MZ_DEFAULT_LEVEL) {
  MZ_TIME_T t = kMemberTime;
  if (!mz_zip_writer_add_mem_ex_v2(&zip, name, data, size, nullptr, 0, level, 0, 0, &t,
                                   nullptr, 0, nullptr, 0)) {
    throw Error(ErrorKind::Internal, std::string("zip: can't add ") + name);
  }
}

void addMember(mz_zip_archive& zip, const char* name, const std::string& data) { addMember(zip, name, data.data(), data.size()); }

// The pictures and imported files that its entities name. One that is missing or damaged doesn't keep
// the drawing from opening.
void readMedia(ZipReader& zip, doc::Document& d, const LoadLimits& limits) {
  const auto each = [&](std::initializer_list<const char*> types, size_t most, size_t together, auto&& keep) {
    std::set<std::string> wanted;
    for (const char* type : types) {
      for (const doc::EntityId id : d.list(type)) {
        if (const auto e = d.get(id)) wanted.insert(std::get<std::string>(e->props.at("media")));
      }
    }
    size_t total = 0;
    for (const std::string& id : wanted) {
      if (id.empty()) continue;
      try {
        std::string bytes = zip.read((kMedia + id).c_str(), std::min(most, together - total), true);
        total += bytes.size();
        keep(id, std::move(bytes));
      } catch (const Error&) {
      }
    }
  };
  each({"image"}, media::kMaxPictureBytes, limits.maxPictureBytes, [&](const std::string& id, std::string bytes) {
    if (auto p = media::readPicture({bytes.begin(), bytes.end()}); p->id == id) d.addPicture(std::move(p));
  });
  each({"imported", "mesh", "font"}, media::kMaxFileBytes, limits.maxImportedBytes, [&](const std::string& id, std::string bytes) {
    if (auto f = media::keepFile(std::move(bytes)); f->id == id) d.addFile(std::move(f));
  });
}

}  // namespace

std::string documentJson(const doc::SaveSnapshot& snap, Progress* progress) {
  json entities = json::array();
  const size_t n = snap.entities.size();
  for (size_t i = 0; i < n; ++i) {
    const doc::Entity& e = snap.entities[i];
    if ((i & 1023) == 0) {
      checkCancel(progress);
      if (progress) progress->part(0.0, 0.4, double(i) / double(n));
    }
    json props = json::object();
    for (const auto& [name, v] : e.props) props[name] = encodeValue(v);
    json je = {{"id", e.id}, {"type", e.type}, {"name", e.name}, {"props", std::move(props)}};
    if (!e.exprs.empty()) je["exprs"] = e.exprs;  // schema 2
    entities.push_back(std::move(je));
  }
  json d = {{"next_id", snap.nextId}, {"entities", std::move(entities)}};
  return d.dump(-1, ' ', false, json::error_handler_t::strict);
}

std::unique_ptr<doc::Document> documentFromJson(std::string_view text, int schema, const LoadLimits& limits,
                                                Progress* progress) {
  json d = parseJson(text, kDocument, limits.maxJsonDepth);
  checkCancel(progress);
  report(progress, 0.5);
  for (int s = schema; s < kSchemaVersion; ++s) {
    if (Upgrade up = kUpgrades[s - 1]) up(d);
  }
  if (!d.is_object()) bad("document.json must be an object");
  for (const auto& [key, v] : d.items()) {
    if (key != "next_id" && key != "entities") bad("document.json: unknown key '" + key + "'");
  }
  if (!d.contains("next_id") || !d["next_id"].is_number_unsigned()) bad("document.json: 'next_id' is missing");
  if (!d.contains("entities") || !d["entities"].is_array()) bad("document.json: 'entities' is missing");
  const json& arr = d["entities"];
  if (arr.size() > limits.maxEntities) bad("document has too many entities");

  std::vector<doc::Entity> entities;
  entities.reserve(arr.size());
  for (size_t i = 0; i < arr.size(); ++i) {
    if ((i & 1023) == 0) {
      checkCancel(progress);
      if (progress) progress->part(0.5, 0.8, double(i) / double(arr.size()));
    }
    const json& je = arr[i];
    const std::string where = "entity " + std::to_string(i);
    if (!je.is_object()) bad(where + " must be an object");
    for (const auto& [key, v] : je.items()) {
      if (key != "id" && key != "type" && key != "name" && key != "props" && key != "exprs") {
        bad(where + ": unknown key '" + key + "'");
      }
    }
    if (!je.contains("id") || !je["id"].is_number_unsigned()) bad(where + ": 'id' is missing");
    if (!je.contains("type") || !je["type"].is_string()) bad(where + ": 'type' is missing");
    if (!je.contains("name") || !je["name"].is_string()) bad(where + ": 'name' is missing");
    if (!je.contains("props") || !je["props"].is_object()) bad(where + ": 'props' is missing");
    doc::Entity e;
    e.id = je["id"].get<uint64_t>();
    e.type = je["type"].get<std::string>();
    e.name = je["name"].get<std::string>();
    for (const auto& [pname, pv] : je["props"].items()) {
      e.props.emplace(pname, decodeValue(pv, where + " property '" + pname + "'"));
    }
    if (je.contains("exprs")) {
      const json& x = je["exprs"];
      if (!x.is_object()) bad(where + ": 'exprs' must be an object");
      for (const auto& [pname, text] : x.items()) {
        if (!text.is_string()) bad(where + ": expressions must be strings");
        e.exprs.emplace(pname, text.get<std::string>());
      }
    }
    entities.push_back(std::move(e));
  }
  checkCancel(progress);
  auto result = doc::Document::fromEntities(std::move(entities), d["next_id"].get<uint64_t>());
  report(progress, 1.0);
  return result;
}

std::vector<uint8_t> serialize(const doc::SaveSnapshot& snap, Progress* progress,
                               const std::vector<ShadedBody>& solids) {
  const std::string manifest =
      json{{"format", kFormatName}, {"schema", kSchemaVersion}, {"app", AIOCAD_VERSION}}.dump();
  const std::string document = documentJson(snap, progress);
  checkCancel(progress);

  mz_zip_archive zip{};
  if (!mz_zip_writer_init_heap(&zip, 0, 0)) throw Error(ErrorKind::Internal, "zip: init failed");
  void* buf = nullptr;
  size_t size = 0;
  try {
    addMember(zip, kManifest, manifest);
    addMember(zip, kDocument, document);
    for (const auto& p : snap.pictures) {  // compressed as they are
      addMember(zip, (kMedia + p->id).c_str(), p->bytes.data(), p->bytes.size(), MZ_NO_COMPRESSION);
      checkCancel(progress);
    }
    std::set<std::string> there;
    for (const auto& p : snap.pictures) there.insert(p->id);
    for (const auto& f : snap.files) {
      if (there.insert(f->id).second) addMember(zip, (kMedia + f->id).c_str(), f->bytes);
      checkCancel(progress);
    }
    checkCancel(progress);
    // The thumbnail is a convenience: a drawing it can't render still saves.
    std::vector<uint8_t> thumb;
    try {
      thumb = thumbnailPng(snap.entities, kThumbnailSize, solids);
    } catch (const Error&) {
    }
    if (!thumb.empty()) addMember(zip, kThumbnail, std::string(thumb.begin(), thumb.end()));
    checkCancel(progress);
    if (!mz_zip_writer_finalize_heap_archive(&zip, &buf, &size)) throw Error(ErrorKind::Internal, "zip: finalize failed");
  } catch (...) {
    mz_zip_writer_end(&zip);
    throw;
  }
  std::vector<uint8_t> out(static_cast<uint8_t*>(buf), static_cast<uint8_t*>(buf) + size);
  mz_free(buf);
  mz_zip_writer_end(&zip);
  report(progress, 0.8);
  return out;
}

std::vector<uint8_t> zipOf(const std::vector<std::pair<std::string, std::string>>& files) {
  mz_zip_archive zip{};
  if (!mz_zip_writer_init_heap(&zip, 0, 0)) throw Error(ErrorKind::Internal, "zip: init failed");
  void* buf = nullptr;
  size_t size = 0;
  try {
    for (const auto& [name, bytes] : files) addMember(zip, name.c_str(), bytes);
    if (!mz_zip_writer_finalize_heap_archive(&zip, &buf, &size)) throw Error(ErrorKind::Internal, "zip: finalize failed");
  } catch (...) {
    mz_zip_writer_end(&zip);
    throw;
  }
  std::vector<uint8_t> out(static_cast<uint8_t*>(buf), static_cast<uint8_t*>(buf) + size);
  mz_free(buf);
  mz_zip_writer_end(&zip);
  return out;
}

std::unique_ptr<doc::Document> deserialize(const uint8_t* data, size_t size, const LoadLimits& limits,
                                           Progress* progress) {
  if (!data && size) throw Error(ErrorKind::InvalidArgument, "null data");
  if (size > limits.maxFileBytes) bad("file is too large");
  ZipReader zip(data, size);
  if (mz_zip_reader_get_num_files(&zip.zip) > limits.maxEntries) bad("file has too many members");

  const json manifest = parseJson(zip.read(kManifest, 64 << 10, true), kManifest, limits.maxJsonDepth);
  if (!manifest.is_object() || !manifest.contains("format") || manifest["format"] != kFormatName) {
    bad("not an AIO-CAD file (wrong format in manifest.json)");
  }
  if (!manifest.contains("schema") || !manifest["schema"].is_number_integer()) bad("manifest.json: 'schema' is missing");
  const int64_t schema = manifest["schema"].get<int64_t>();
  if (schema > kSchemaVersion) {
    bad("This file was saved by a newer version of AIO-CAD (file schema " + std::to_string(schema) +
        "; this version reads up to " + std::to_string(kSchemaVersion) + "). Update the app to open it.");
  }
  if (schema < 1) bad("manifest.json: invalid schema " + std::to_string(schema));

  const std::string document = zip.read(kDocument, limits.maxEntryBytes, true);
  checkCancel(progress);
  report(progress, 0.3);
  auto out = documentFromJson(document, int(schema), limits, progress);
  readMedia(zip, *out, limits);
  return out;
}

void saveFile(doc::Document& d, const std::string& path, Progress* progress,
              const std::vector<ShadedBody>& solids) {
  const doc::SaveSnapshot snap = d.snapshotForSave();
  const std::vector<uint8_t> bytes = serialize(snap, progress, solids);
  checkCancel(progress);  // last point at which a save can be cancelled
  writeFileAtomically(path, bytes);
  d.markSavedAt(snap.seq);
  report(progress, 1.0);
}

std::unique_ptr<doc::Document> loadFile(const std::string& path, const LoadLimits& limits, Progress* progress) {
  const std::vector<uint8_t> bytes = readFile(path, limits.maxFileBytes);
  checkCancel(progress);
  return deserialize(bytes.data(), bytes.size(), limits, progress);
}

}  // namespace aiocad::io
