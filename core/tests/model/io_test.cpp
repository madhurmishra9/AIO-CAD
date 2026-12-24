// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <miniz.h>

#include "document/document.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "io/atomic_file.h"

using namespace aiocad;
using namespace aiocad::doc;
namespace fs = std::filesystem;

namespace {

ErrorKind errorOf(const std::function<void()>& f, std::string* message = nullptr) {
  try {
    f();
  } catch (const Error& e) {
    if (message) *message = e.what();
    return e.kind();
  }
  ADD_FAILURE() << "no error thrown";
  return ErrorKind::Internal;
}

std::unique_ptr<Document> sample() {
  auto d = std::make_unique<Document>();
  d->begin("setup");
  const EntityId walls = d->create("layer", "Wände · 墙");
  d->set(walls, "colour", Colour{0xA1B2C3D4});
  d->set(walls, "locked", true);
  const EntityId a = d->create("column");
  d->set(a, "width", 0.1);
  d->set(a, "rotation", -1234.5678901234567);
  d->set(a, "layer", Ref{walls});
  const EntityId b = d->create("column", "Ünïcode \"quoted\" \\ name");
  d->set(b, "height", kMaxLength);
  d->set(b, "colour", Colour{0xFF000080});
  d->set(kDocumentEntity, "units", std::string("ft-in"));
  d->rename(kDocumentEntity, "Plot 20×30");
  d->commit();
  return d;
}

// A zip with arbitrary members, for malformed-input tests.
std::vector<uint8_t> zipOf(const std::vector<std::pair<std::string, std::string>>& members) {
  mz_zip_archive zip{};
  EXPECT_TRUE(mz_zip_writer_init_heap(&zip, 0, 0));
  for (const auto& [name, data] : members) {
    EXPECT_TRUE(mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_DEFAULT_LEVEL));
  }
  void* buf = nullptr;
  size_t size = 0;
  EXPECT_TRUE(mz_zip_writer_finalize_heap_archive(&zip, &buf, &size));
  std::vector<uint8_t> out(static_cast<uint8_t*>(buf), static_cast<uint8_t*>(buf) + size);
  mz_free(buf);
  mz_zip_writer_end(&zip);
  return out;
}

const std::string kManifest = R"({"format":"aiocad","schema":1,"app":"test"})";

std::string validDocumentJson() { return io::documentJson(Document().snapshotForSave()); }

ErrorKind loadError(const std::vector<std::pair<std::string, std::string>>& members, std::string* msg = nullptr,
                    const io::LoadLimits& limits = {}) {
  const auto bytes = zipOf(members);
  return errorOf([&] { io::deserialize(bytes.data(), bytes.size(), limits); }, msg);
}

fs::path tempDir() {
  fs::path p = fs::path(AIOCAD_TEST_OUTPUT_DIR) / "io_test";
  fs::create_directories(p);
  return p;
}

}  // namespace

TEST(AiocadFile, RoundTripIsExact) {
  auto d = sample();
  const SaveSnapshot snap = d->snapshotForSave();
  const auto bytes = io::serialize(snap);
  auto loaded = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(loaded->snapshot(), d->snapshot());  // doubles, colours, refs and UTF-8 names bit-exact
  EXPECT_EQ(loaded->nextId(), d->nextId());
  EXPECT_FALSE(loaded->dirty());
}

TEST(AiocadFile, SerialisationIsDeterministic) {
  auto d = sample();
  EXPECT_EQ(io::serialize(d->snapshotForSave()), io::serialize(d->snapshotForSave()));
}

TEST(AiocadFile, SaveAndLoadOnDisk) {
  const std::string path = (tempDir() / "plan.aiocad").string();
  auto d = sample();
  EXPECT_TRUE(d->dirty());
  io::saveFile(*d, path);
  EXPECT_FALSE(d->dirty());
  EXPECT_FALSE(fs::exists(path + ".tmp"));
  auto loaded = io::loadFile(path);
  EXPECT_EQ(loaded->snapshot(), d->snapshot());

  // Saving again replaces the file; the document stays clean.
  d->begin("edit");
  d->set(kDefaultLayer, "visible", false);
  d->commit();
  EXPECT_TRUE(d->dirty());
  io::saveFile(*d, path);
  EXPECT_FALSE(d->dirty());
  EXPECT_EQ(std::get<bool>(io::loadFile(path)->get(kDefaultLayer)->props.at("visible")), false);
}

TEST(AiocadFile, EditDuringSaveKeepsDocumentDirty) {
  auto d = sample();
  const SaveSnapshot snap = d->snapshotForSave();
  d->begin("edit after snapshot");
  d->set(kDefaultLayer, "visible", false);
  d->commit();
  d->markSavedAt(snap.seq);  // the save of the older snapshot completes
  EXPECT_TRUE(d->dirty());
}

TEST(AtomicFile, FailuresLeaveTheOldFileAlone) {
  const fs::path dir = tempDir();
  const std::string path = (dir / "keep.aiocad").string();
  io::writeFileAtomically(path, {1, 2, 3});
  std::string msg;
  EXPECT_EQ(errorOf([&] { io::writeFileAtomically((dir / "no" / "such" / "dir.aiocad").string(), {9}); }, &msg),
            ErrorKind::Io);
  EXPECT_NE(msg.find("Can't create"), std::string::npos);
  // A directory in the way of the rename.
  fs::create_directories(dir / "blocker.aiocad");
  fs::create_directories(dir / "blocker.aiocad" / "child");
  EXPECT_EQ(errorOf([&] { io::writeFileAtomically((dir / "blocker.aiocad").string(), {9}); }), ErrorKind::Io);
  EXPECT_FALSE(fs::exists(dir / "blocker.aiocad.tmp"));
  EXPECT_EQ(io::readFile(path, 100), (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_EQ(errorOf([&] { io::readFile(path, 2); }), ErrorKind::Format);
  EXPECT_EQ(errorOf([&] { io::readFile((dir / "missing").string(), 100); }), ErrorKind::Io);
  EXPECT_EQ(errorOf([&] { io::readFile(dir.string(), 100); }), ErrorKind::Io);
}

#if !defined(_WIN32)
// The macOS sandbox lets the app write the file the user chose but create nothing else in its
// folder. A folder the user can't write to, holding a file they can, behaves the same way.
TEST(AtomicFile, SavesWhenOnlyTheFileIsWritable) {
  if (::geteuid() == 0) GTEST_SKIP() << "root ignores permissions";
  const fs::path dir = tempDir() / "locked";
  fs::create_directories(dir);
  const std::string path = (dir / "chosen.aiocad").string();
  io::writeFileAtomically(path, {1, 2, 3});
  fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec);
  io::writeFileAtomically(path, {4, 5, 6, 7});
  EXPECT_EQ(io::readFile(path, 100), (std::vector<uint8_t>{4, 5, 6, 7}));
  EXPECT_FALSE(fs::exists(dir / "chosen.aiocad.tmp"));
  // A new file still can't be created there.
  EXPECT_EQ(errorOf([&] { io::writeFileAtomically((dir / "new.aiocad").string(), {9}); }), ErrorKind::Io);
  fs::permissions(dir, fs::perms::owner_all);
}
#endif

TEST(AiocadFile, RejectsNonArchives) {
  const std::vector<uint8_t> empty;
  EXPECT_EQ(errorOf([&] { io::deserialize(empty.data(), 0); }), ErrorKind::Format);
  const std::vector<uint8_t> junk(1000, 0x5A);
  std::string msg;
  EXPECT_EQ(errorOf([&] { io::deserialize(junk.data(), junk.size()); }, &msg), ErrorKind::Format);
  EXPECT_NE(msg.find("not a zip"), std::string::npos);
  EXPECT_EQ(loadError({{"readme.txt", "hi"}}, &msg), ErrorKind::Format);
  EXPECT_NE(msg.find("manifest.json"), std::string::npos);
}

TEST(AiocadFile, ManifestChecks) {
  std::string msg;
  const std::string doc = validDocumentJson();
  EXPECT_EQ(loadError({{"manifest.json", R"({"format":"dxf","schema":1})"}, {"document.json", doc}}), ErrorKind::Format);
  EXPECT_EQ(loadError({{"manifest.json", R"({"format":"aiocad"})"}, {"document.json", doc}}), ErrorKind::Format);
  EXPECT_EQ(loadError({{"manifest.json", R"({"format":"aiocad","schema":0})"}, {"document.json", doc}}),
            ErrorKind::Format);
  const std::string newer = R"({"format":"aiocad","schema":)" + std::to_string(io::kSchemaVersion + 1) + "}";
  EXPECT_EQ(loadError({{"manifest.json", newer}, {"document.json", doc}}, &msg), ErrorKind::Format);
  EXPECT_NE(msg.find("newer version"), std::string::npos);
  EXPECT_EQ(loadError({{"manifest.json", "[1,2"}, {"document.json", doc}}), ErrorKind::Format);
  EXPECT_EQ(loadError({{"manifest.json", kManifest}}), ErrorKind::Format);  // no document.json
}

TEST(AiocadFile, DocumentJsonChecks) {
  const std::string layer =
      R"({"id":2,"type":"layer","name":"0","props":{"visible":{"bool":true},"locked":{"bool":false},"colour":{"colour":"#5B7FB5FF"}}})";
  const std::string settings =
      R"({"id":1,"type":"document","name":"x","props":{"units":{"string":"mm"},"current_layer":{"ref":2}}})";
  auto docWith = [&](const std::string& extra, const std::string& next = "10") {
    return R"({"next_id":)" + next + R"(,"entities":[)" + settings + "," + layer + extra + "]}";
  };
  auto loads = [&](const std::string& json) {
    const auto bytes = zipOf({{"manifest.json", kManifest}, {"document.json", json}});
    return io::deserialize(bytes.data(), bytes.size());
  };
  auto rejects = [&](const std::string& json, const std::string& expect = {}) {
    std::string msg;
    const ErrorKind k = loadError({{"manifest.json", kManifest}, {"document.json", json}}, &msg);
    EXPECT_EQ(k, ErrorKind::Format) << json;
    if (!expect.empty()) EXPECT_NE(msg.find(expect), std::string::npos) << msg;
  };

  EXPECT_EQ(loads(docWith(""))->size(), 2u);
  const std::string box =
      R"(,{"id":5,"type":"box","name":"b","props":{"width":{"number":1},"depth":{"number":2},"height":{"number":3},)"
      R"("x":{"number":0},"y":{"number":0},"z":{"number":0},"layer":{"ref":2},"colour":{"colour":"#00000000"}}})";
  {
    // An old file's box is a part now: a body with its id, a sketch, its outline, five rules, two
    // dimensions and an extrude.
    const auto d = loads(R"({"next_id":10,"entities":[)" + docWith(box).substr(docWith(box).find("[") + 1));
    EXPECT_EQ(d->size(), 2u + 11u);
    EXPECT_EQ(d->get(5)->type, "body");
  }

  rejects("not json", "not valid JSON");
  rejects("[]", "must be an object");
  rejects(R"({"entities":[]})", "next_id");
  rejects(R"({"next_id":5})", "entities");
  rejects(R"({"next_id":5,"entities":[],"extra":1})", "unknown key");
  rejects(docWith("", "2"), "next id");  // every id must be below next_id
  rejects(docWith(R"(,{"id":2,"type":"layer","name":"dup","props":{}})"), "duplicate");
  rejects(docWith(R"(,{"id":7,"type":"teapot","name":"t","props":{}})"), "teapot");
  rejects(docWith(R"(,{"id":7,"type":"box","name":"b","props":{}})"), "box");
  rejects(docWith(R"(,{"id":-7,"type":"box","name":"b","props":{}})"), "'id'");
  rejects(docWith(R"(,{"id":7,"type":"box","name":"b","props":{},"colour":1})"), "unknown key");
  std::string badKind = box;
  badKind.replace(badKind.find(R"({"number":1})"), 12, R"({"text":"1"})");
  rejects(docWith(badKind), "unknown value kind");
  std::string badColour = box;
  badColour.replace(badColour.find("#00000000"), 9, "#0000000G");
  rejects(docWith(badColour), "colour");
  std::string negative = box;
  negative.replace(negative.find(R"({"number":1})"), 12, R"({"number":-1})");
  rejects(docWith(negative), "box");  // left as it is, and there are none any more
  std::string badRef = box;
  badRef.replace(badRef.find(R"({"ref":2})"), 9, R"({"ref":99})");
  rejects(docWith(badRef), "missing entity");
  std::string twoKeys = box;
  twoKeys.replace(twoKeys.find(R"({"number":1})"), 12, R"({"number":1,"int":1})");
  rejects(docWith(twoKeys), "one key");
  rejects("{\"next_id\":5,\"entities\":[{\"id\":1,\"type\":\"document\",\"name\":\"\xC3\x28\"}]}", "not valid JSON");

  // Depth limit: deeply nested input is refused before it can exhaust the stack.
  std::string deep = R"({"next_id":5,"entities":)" + std::string(100000, '[') + std::string(100000, ']') + "}";
  rejects(deep, "nested too deeply");
}

TEST(AiocadFile, Limits) {
  const auto snapBytes = io::serialize(sample()->snapshotForSave());
  io::LoadLimits tiny;
  tiny.maxFileBytes = 100;
  EXPECT_EQ(errorOf([&] { io::deserialize(snapBytes.data(), snapBytes.size(), tiny); }), ErrorKind::Format);
  io::LoadLimits fewEntities;
  fewEntities.maxEntities = 2;
  EXPECT_EQ(errorOf([&] { io::deserialize(snapBytes.data(), snapBytes.size(), fewEntities); }), ErrorKind::Format);
  io::LoadLimits smallMembers;
  smallMembers.maxEntryBytes = 10;
  EXPECT_EQ(errorOf([&] { io::deserialize(snapBytes.data(), snapBytes.size(), smallMembers); }), ErrorKind::Format);

  std::vector<std::pair<std::string, std::string>> many{{"manifest.json", kManifest}, {"document.json", validDocumentJson()}};
  for (size_t i = 0; i < io::LoadLimits{}.maxEntries; ++i) many.emplace_back("extra" + std::to_string(i), "x");
  std::string msg;
  EXPECT_EQ(loadError(many, &msg), ErrorKind::Format);
  EXPECT_NE(msg.find("too many members"), std::string::npos);
}

TEST(Document, RejectsInvalidUtf8) {
  Document d;
  d.begin("bad name");
  d.rename(kDefaultLayer, "\xC3\x28");
  EXPECT_EQ(errorOf([&] { d.commit(); }), ErrorKind::InvalidArgument);
  for (const char* bad : {"\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE2\x82"}) {
    d.begin("bad");
    d.rename(kDefaultLayer, bad);
    EXPECT_EQ(errorOf([&] { d.commit(); }), ErrorKind::InvalidArgument) << bad;
  }
  d.begin("good");
  d.rename(kDefaultLayer, "Küche 厨房 🏠");
  d.commit();
  EXPECT_EQ(d.get(kDefaultLayer)->name, "Küche 厨房 🏠");
}

// Every fuzz corpus file (seeds and past crashes) must load or fail with a Format error.
TEST(AiocadFile, FuzzCorpusRegressions) {
  int files = 0;
  for (const auto& entry : fs::directory_iterator(fs::path(AIOCAD_FUZZ_CORPUS_DIR) / "load")) {
    const auto bytes = io::readFile(entry.path().string(), size_t(16) << 20);
    try {
      io::deserialize(bytes.data(), bytes.size());
    } catch (const Error& e) {
      EXPECT_EQ(e.kind(), ErrorKind::Format) << entry.path() << ": " << e.what();
    }
    ++files;
  }
  EXPECT_GE(files, 3);
}
