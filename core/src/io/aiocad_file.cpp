// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/aiocad_file.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "error.h"
#include "io/atomic_file.h"

namespace aiocad::io {

using nlohmann::json;
namespace doc = aiocad::doc;

namespace {

constexpr const char* kManifest = "manifest.json";
constexpr const char* kDocument = "document.json";
constexpr const char* kFormatName = "aiocad";
// Fixed member timestamps keep saved files byte-identical for identical documents.
constexpr MZ_TIME_T kMemberTime = 1577836800;  // 2020-01-01

[[noreturn]] void bad(const std::string& msg) { throw Error(ErrorKind::Format, msg); }

// Schema upgrades: kUpgrades[i] turns a schema i+1 document.json into schema i+2.
using Upgrade = void (*)(json& document);
// Add one entry per new schema; documentFromJson runs them in order.
constexpr Upgrade kUpgrades[] = {nullptr};  // none yet: schema 1 is the first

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

void addMember(mz_zip_archive& zip, const char* name, const std::string& data) {
  MZ_TIME_T t = kMemberTime;
  if (!mz_zip_writer_add_mem_ex_v2(&zip, name, data.data(), data.size(), nullptr, 0, MZ_DEFAULT_LEVEL, 0, 0, &t,
                                   nullptr, 0, nullptr, 0)) {
    throw Error(ErrorKind::Internal, std::string("zip: can't add ") + name);
  }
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
    entities.push_back({{"id", e.id}, {"type", e.type}, {"name", e.name}, {"props", std::move(props)}});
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
      if (key != "id" && key != "type" && key != "name" && key != "props") bad(where + ": unknown key '" + key + "'");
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
    entities.push_back(std::move(e));
  }
  checkCancel(progress);
  auto result = doc::Document::fromEntities(std::move(entities), d["next_id"].get<uint64_t>());
  report(progress, 1.0);
  return result;
}

std::vector<uint8_t> serialize(const doc::SaveSnapshot& snap, Progress* progress) {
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
  return documentFromJson(document, int(schema), limits, progress);
}

void saveFile(doc::Document& d, const std::string& path, Progress* progress) {
  const doc::SaveSnapshot snap = d.snapshotForSave();
  const std::vector<uint8_t> bytes = serialize(snap, progress);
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
