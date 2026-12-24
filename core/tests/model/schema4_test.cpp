// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 4 (ADR-020): anchors, constraints, attached dimensions and hatches: what is valid, what
// happens when something they are attached to goes, and the file format.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "document/anchors.h"
#include "document/document.h"
#include "document/edit.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

struct Things {
  Document d;
  EntityId line, other, circle, arc, corner, point, spline;
  Things() {
    d.begin("shapes");
    line = d.create("line");
    other = d.create("line");
    d.set(other, "end", Point{0, 80});
    circle = d.create("circle");
    arc = d.create("arc");
    corner = d.create("polyline");
    d.set(corner, "vertices", Points{{0, 0, 0}, {40, 0, 0.41421356237309503}, {50, 10, 0}, {50, 60, 0}});
    point = d.create("point");
    spline = d.create("spline");
    d.commit();
  }
  EntityId add(const char* kind, Anchors a) {
    d.begin("constrain");
    const EntityId id = d.create("constraint");
    d.set(id, "kind", std::string(kind));
    d.set(id, "anchors", std::move(a));
    d.commit();
    return id;
  }
  std::string refuse(const char* kind, Anchors a) {
    try {
      add(kind, std::move(a));
    } catch (const Error& e) {
      return e.what();
    }
    return "";
  }
};

}  // namespace

TEST(Schema4, PartNames) {
  for (const char* ok : {"", "start", "end", "centre", "mid", "v0", "v12", "s0", "s999999"}) {
    ASSERT_TRUE(parsePart(ok)) << ok;
    EXPECT_EQ(partName(*parsePart(ok)), ok);
  }
  for (const char* no : {"v", "s", "v01", "v-1", "v1x", "Start", "x1", "v12345678", " "}) EXPECT_FALSE(parsePart(no)) << no;
}

TEST(Schema4, AnchorsAsText) {
  const Anchors a{{12, "start"}, {15, "v3"}, {9, ""}};
  EXPECT_EQ(anchorsText(a), "12:start 15:v3 9");
  EXPECT_EQ(parseAnchors("12:start  15:v3 9 "), a);
  EXPECT_EQ(parseAnchors(""), Anchors{});
  for (const char* no : {"x", "12:", "12:foo", "-1", "12:start:end", "99999999999999999999999"}) {
    EXPECT_THROW(parseAnchors(no), Error) << no;
  }
}

TEST(Schema4, WhereAnchorsAre) {
  Things s;
  const auto at = [&](EntityId id, const char* part) { return anchorPoint(*s.d.get(id), *parsePart(part)); };
  EXPECT_EQ(*at(s.line, "mid"), (geom2d::Vec2{50, 0}));
  EXPECT_EQ(*at(s.arc, "start"), (geom2d::Vec2{50, 0}));
  EXPECT_NEAR(at(s.arc, "end")->y, 50, 1e-9);
  EXPECT_EQ(*at(s.corner, "v2"), (geom2d::Vec2{50, 10}));
  EXPECT_EQ(*at(s.spline, "end"), (geom2d::Vec2{100, 0}));
  EXPECT_FALSE(at(s.corner, "v4"));
  EXPECT_FALSE(at(s.circle, "start"));
  bool reversed = true;
  const auto c = anchorCurve(*s.d.get(s.corner), *parsePart("s1"), &reversed);
  ASSERT_TRUE(c && std::holds_alternative<geom2d::Arc>(*c));
  EXPECT_NEAR(std::get<geom2d::Arc>(*c).r, 10, 1e-9);
  EXPECT_FALSE(reversed);
  EXPECT_FALSE(anchorCurve(*s.d.get(s.corner), *parsePart("s3")));  // it's open
}

TEST(Schema4, EachConstraintTakesWhatFits) {
  Things s;
  const auto ok = [&](const char* kind, Anchors a) { EXPECT_EQ(s.refuse(kind, a), "") << kind; };
  ok("coincident", {{s.line, "start"}, {s.corner, "v0"}});
  ok("point_on_curve", {{s.point, ""}, {s.circle, ""}});
  ok("horizontal", {{s.line, ""}});
  ok("horizontal", {{s.line, "start"}, {s.corner, "v1"}});
  ok("parallel", {{s.line, ""}, {s.corner, "s0"}});
  ok("tangent", {{s.corner, "s0"}, {s.corner, "s1"}});
  ok("equal", {{s.circle, ""}, {s.arc, ""}});
  ok("concentric", {{s.circle, ""}, {s.arc, ""}});
  ok("symmetric", {{s.circle, "centre"}, {s.arc, "centre"}, {s.other, ""}});
  ok("symmetric", {{s.line, "end"}, {s.other, "end"}, {s.point, ""}});
  ok("midpoint", {{s.point, ""}, {s.corner, "s2"}});
  ok("fixed", {{s.corner, ""}});
  ok("fixed", {{s.spline, "start"}});
  const auto no = [&](const char* kind, Anchors a, const char* why) {
    EXPECT_NE(s.refuse(kind, a).find(why), std::string::npos) << kind << ": " << s.refuse(kind, a);
  };
  no("parallel", {{s.line, ""}, {s.circle, ""}}, "can't join");
  no("tangent", {{s.line, ""}, {s.other, ""}}, "can't join");
  no("equal", {{s.line, ""}, {s.circle, ""}}, "can't join");
  no("coincident", {}, "can't join");
  no("coincident", {{s.line, "start"}, {s.line, "start"}}, "twice");
  no("coincident", {{s.line, "start"}, {s.circle, "start"}}, "can't be attached");
  no("coincident", {{s.line, "start"}, {4711, "start"}}, "can't be attached");
  no("coincident", {{s.line, "start"}, {s.other, "nose"}}, "isn't a part");
  no("fixed", {{s.spline, ""}}, "can't join");
}

TEST(Schema4, DrivingDimensions) {
  Things s;
  const auto dim = [&](const char* kind, Anchors a, double length, double angle, double rotation = 0) -> std::string {
    s.d.begin("dim");
    try {
      const EntityId id = s.d.create("dimension");
      s.d.set(id, "kind", std::string(kind));
      if (std::string(kind) == "angular") s.d.set(id, "points", Points{{0, 0, 0}, {100, 0, 0}, {0, 80, 0}, {9, 9, 0}});
      s.d.set(id, "anchors", std::move(a));
      s.d.set(id, "driving", true);
      s.d.set(id, "length", length);
      s.d.set(id, "angle", angle);
      s.d.set(id, "rotation", rotation);
      s.d.commit();
    } catch (const Error& e) {
      s.d.abort();
      return e.what();
    }
    s.d.undo();
    return "";
  };
  EXPECT_EQ(dim("aligned", {{s.line, ""}}, 100, 0), "");
  EXPECT_EQ(dim("linear", {{s.line, "start"}, {s.line, "end"}}, 100, 0), "");
  EXPECT_EQ(dim("angular", {{s.line, ""}, {s.other, ""}}, 0, 90), "");
  EXPECT_EQ(dim("radial", {{s.arc, ""}}, 50, 0), "");
  EXPECT_NE(dim("aligned", {}, 100, 0).find("must be attached"), std::string::npos);
  EXPECT_NE(dim("aligned", {{s.line, ""}}, 0, 0).find("greater than 0"), std::string::npos);
  EXPECT_NE(dim("aligned", {{s.line, ""}}, -5, 0).find("at least 0"), std::string::npos);
  EXPECT_NE(dim("angular", {{s.line, ""}, {s.other, ""}}, 0, 360).find("between 0 and 360"), std::string::npos);
  EXPECT_NE(dim("radial", {{s.line, ""}}, 50, 0).find("can't measure"), std::string::npos);
  EXPECT_NE(dim("linear", {{s.line, ""}}, 50, 0, 30).find("horizontal, vertical"), std::string::npos);
}

TEST(Schema4, DeletingTakesWhatIsAttached) {
  Things s;
  const EntityId c1 = s.add("parallel", {{s.line, ""}, {s.corner, "s0"}});
  const EntityId c2 = s.add("tangent", {{s.corner, "s0"}, {s.corner, "s1"}});
  s.d.begin("dims");
  const EntityId attached = s.d.create("dimension"), loose = s.d.create("dimension");
  s.d.set(attached, "anchors", Anchors{{s.line, ""}});
  const EntityId hatch = s.d.create("hatch");
  s.d.set(hatch, "anchors", Anchors{{s.line, ""}, {s.other, ""}});
  s.d.commit();
  const auto before = s.d.snapshot();

  s.d.begin("delete");
  s.d.remove(s.line);
  s.d.commit();
  EXPECT_FALSE(s.d.get(c1));
  EXPECT_TRUE(s.d.get(c2));
  EXPECT_FALSE(s.d.get(attached));
  EXPECT_TRUE(s.d.get(loose));
  EXPECT_EQ(std::get<Anchors>(s.d.get(hatch)->props.at("anchors")), (Anchors{{s.other, ""}}));
  s.d.undo();
  EXPECT_EQ(s.d.snapshot(), before);  // one step
  s.d.redo();
  s.d.undo();
  // After undo the index is right again: deleting still cleans up.
  s.d.begin("delete");
  s.d.remove(s.corner);
  s.d.commit();
  EXPECT_TRUE(s.d.list("constraint").empty());
}

TEST(Schema4, AnchorsThatNoLongerFitAreDropped) {
  Things s;
  const EntityId c = s.add("perpendicular", {{s.corner, "s0"}, {s.corner, "s2"}});
  s.d.begin("dim");
  const EntityId dim = s.d.create("dimension");
  s.d.set(dim, "anchors", Anchors{{s.corner, "v3"}, {s.line, "start"}});
  s.d.commit();
  s.d.begin("fewer vertices");
  s.d.set(s.corner, "vertices", Points{{0, 0, 0}, {40, 0, 0}, {50, 10, 0}});
  s.d.commit();
  EXPECT_FALSE(s.d.get(c));
  ASSERT_TRUE(s.d.get(dim));  // kept, but no longer attached
  EXPECT_TRUE(std::get<Anchors>(s.d.get(dim)->props.at("anchors")).empty());

  // Going into a block lets go of constraints: they live in model space.
  const EntityId h = s.add("horizontal", {{s.line, ""}});
  s.d.begin("block");
  const EntityId b = s.d.create("block", "b");
  s.d.set(s.line, "owner", Ref{b});
  s.d.commit();
  EXPECT_FALSE(s.d.get(h));
}

TEST(Schema4, CopiesArentAttached) {
  Things s;
  s.d.begin("hatch");
  const EntityId hatch = s.d.create("hatch");
  s.d.set(hatch, "anchors", Anchors{{s.circle, ""}});
  s.d.commit();
  const auto copy = edit::transform(s.d, {hatch}, geom2d::Affine::translate({500, 0}), true);
  EXPECT_TRUE(std::get<Anchors>(s.d.get(copy[0])->props.at("anchors")).empty());
}

TEST(Schema4, SavedAndReadBack) {
  Things s;
  s.add("coincident", {{s.line, "start"}, {s.corner, "v0"}});
  const auto bytes = io::serialize(s.d.snapshotForSave());
  auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->snapshot(), s.d.snapshot());
  EXPECT_EQ(io::serialize(back->snapshotForSave()), bytes);
  // The loaded document knows what is attached to what.
  back->begin("delete");
  back->remove(s.corner);
  back->commit();
  EXPECT_TRUE(back->list("constraint").empty());
}

TEST(Schema4, DamagedAnchorsAreRefused) {
  Things s;
  s.add("coincident", {{s.line, "start"}, {s.corner, "v0"}});
  const std::string good = io::documentJson(s.d.snapshotForSave());
  EXPECT_NO_THROW(io::documentFromJson(good, io::kSchemaVersion));
  const auto with = [&](const std::string& from, const std::string& to) {
    std::string t = good;
    const size_t i = t.find(from);
    EXPECT_NE(i, std::string::npos) << from;
    return t.replace(i, from.size(), to);
  };
  for (const char* to : {"\"v9\"", "\"s0\"", "\"\"", "7", "null", "\"nose\""}) {
    EXPECT_THROW(io::documentFromJson(with("\"v0\"", to), io::kSchemaVersion), Error) << to;
  }
}

TEST(Schema4, Schema3FilesUpgrade) {
  // Written by M3's code (the M3 fuzz seed) and never regenerated.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema3_plan.aiocad", std::ios::binary);
  ASSERT_TRUE(f) << "fixture missing";
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("wall").size(), 2u);
  EXPECT_TRUE(std::get<Anchors>(d->get(d->list("hatch")[0])->props.at("anchors")).empty());
  EXPECT_FALSE(d->dirty());
}
