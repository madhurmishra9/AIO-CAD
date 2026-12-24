// SPDX-License-Identifier: GPL-3.0-or-later
// Text in outline fonts and any script (draw2d/text.h).
#include "draw2d/text.h"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <map>
#include <thread>

#include "document/document.h"
#include "draw2d/annotate.h"
#include "draw2d/drawing.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "io/dxf.h"
#include "media/picture.h"
#include "plan/link.h"

using namespace aiocad;
using namespace aiocad::draw2d;
using doc::Document;
using geom2d::Box2;

namespace {

Box2 boxOf(const Marks& m) {
  Box2 b;
  for (const auto& s : m.strokes) {
    for (auto p : s) b.add(p);
  }
  for (const auto& f : m.fills) {
    for (auto p : f[0]) b.add(p);
  }
  return b;
}
Marks line(const char* font, std::u32string_view text, double* width = nullptr) {
  Marks m;
  const double w = layoutLine(font, text, 0.05, &m);
  if (width) *width = w;
  return m;
}
double inked(const Marks& m) {
  double a = 0;
  for (const auto& f : m.fills) a += area(f);
  return a;
}
std::string noto(const char* file) {
  std::ifstream f(std::string(AIOCAD_FIXTURES_DIR "/../../third_party/fonts/noto/") + file, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

}  // namespace

TEST(Text, OutlineLettersAreAsTallAsTheText) {
  double w = 0;
  const Marks h = line("sans", U"H", &w);
  EXPECT_TRUE(h.strokes.empty());
  ASSERT_EQ(h.fills.size(), 1u);
  const Box2 b = boxOf(h);
  EXPECT_NEAR(b.max.y - b.min.y, 9, 0.02);
  EXPECT_NEAR(b.min.y, 0, 0.02);
  EXPECT_GT(w, b.max.x);
  EXPECT_EQ(line("sans", U"o").fills[0].size(), 2u);  // with its hole
  EXPECT_GT(inked(line("sans-bold", U"H")), 1.3 * inked(h));
  EXPECT_LT(line("sans", U"ii", &w).fills[0].size(), 3u);
  EXPECT_LT(lineWidth("sans", U"ii"), lineWidth("sans", U"MM") / 2);
}

TEST(Text, LettersAStrokeFontLacksComeFromTheOutlineFonts) {
  // कमरा ("room") beside letters and digits of the stroke font.
  const Marks m = line("standard", U"\u0915\u092E\u0930\u093E 12");
  EXPECT_FALSE(m.fills.empty());
  EXPECT_FALSE(m.strokes.empty());
  Box2 letters, digits;
  for (const auto& f : m.fills) {
    for (auto p : f[0]) letters.add(p);
  }
  for (const auto& s : m.strokes) {
    for (auto p : s) digits.add(p);
  }
  EXPECT_LT(letters.max.x, digits.min.x);
  // Text the stroke font has stays as it was.
  std::vector<Stroke> before;
  const double w = StrokeFont::named("standard").layoutLine(U"Room 12", 0.05, &before);
  EXPECT_EQ(line("standard", U"Room 12").strokes, before);
  EXPECT_EQ(lineWidth("standard", U"Room 12"), w);
  // The signs of hole notes, which outline fonts lack, are drawn by the stroke font.
  EXPECT_FALSE(line("sans", U"\u21A7").strokes.empty() && line("sans", U"\u21A7").fills.empty());
}

TEST(Text, ScriptsAreShaped) {
  // Devanagari: क + virama + ष is one sign, narrower than its letters.
  EXPECT_LT(lineWidth("sans", U"\u0915\u094D\u0937"), 0.8 * (lineWidth("sans", U"\u0915") + lineWidth("sans", U"\u0937")));
  // The vowel sign ि is written before the letter it follows: the line starts with it.
  EXPECT_NE(boxOf(line("sans", U"\u0915\u093F")).max.x, boxOf(line("sans", U"\u0915")).max.x);
  // Arabic letters join: two of them take less room, and are one area.
  EXPECT_LT(lineWidth("sans", U"\u0628\u0628"), 0.9 * 2 * lineWidth("sans", U"\u0628"));
  EXPECT_EQ(line("sans", U"\u0644\u0644\u0644").fills.size(), 1u);
  // Every bundled script draws something other than the sign for "missing".
  const Marks missing = line("sans", U"\U0001F600");
  for (const char32_t c : {0x0905, 0x0985, 0x0A05, 0x0A85, 0x0B05, 0x0B85, 0x0C05, 0x0C85, 0x0D05, 0x0627, 0x05D0, 0x0E01, 0x0416, 0x03A9}) {
    const Marks m = line("sans", std::u32string(1, c));
    EXPECT_FALSE(m.fills.empty()) << std::hex << uint32_t(c);
    EXPECT_NE(m.fills, missing.fills) << std::hex << uint32_t(c);
  }
}

TEST(Text, RightToLeftTextRunsTheOtherWay) {
  // אב: the first letter stands on the right.
  const double alef = lineWidth("sans", U"\u05D0"), bet = lineWidth("sans", U"\u05D1");
  const Marks both = line("sans", U"\u05D0\u05D1"), one = line("sans", U"\u05D0");
  EXPECT_NEAR(boxOf(both).max.x, bet + boxOf(one).max.x, 0.05);
  EXPECT_NEAR(lineWidth("sans", U"\u05D0\u05D1"), alef + bet, 0.05);
  // Digits inside it read from left to right, and brackets are mirrored, in a stroke font as well.
  const Marks room = line("standard", U"\u05D0 (12)");
  EXPECT_FALSE(room.strokes.empty());
  EXPECT_LT(boxOf(Marks{room.strokes, {}}).max.x, boxOf(Marks{{}, room.fills}).min.x);
  double w = 0;
  const Marks alone = line("standard", U"(", &w);
  const Marks turned = line("standard", U"\u05D0(\u05D0");
  ASSERT_EQ(turned.strokes.size(), alone.strokes.size());
  const auto bulge = [](const Stroke& s) { return s[s.size() / 2].x - s[0].x; };
  EXPECT_LT(bulge(alone.strokes[0]) * bulge(turned.strokes[0]), 0);
}

TEST(Text, OddTextDoesNoHarm) {
  std::u32string all;
  for (char32_t c : {0u, 9u, 0x85u, 0x200Eu, 0x200Fu, 0x202Eu, 0x2029u, 0xD800u, 0xFFFDu, 0x10FFFFu, 0x110000u, 0x0301u, 0x094Du}) all += c;
  for (const char* font : {"standard", "sans", "nothing", "", "0000000000000000000000000000000000000000000000000000000000000000"}) {
    double w = -1;
    line(font, all, &w);
    EXPECT_GE(w, 0) << font;
    EXPECT_GE(lineWidth(font, U"\u0301"), 0);
  }
  EXPECT_GT(lineSpacing("sans", {U"\u0915", U"\u0915"}), lineSpacing("sans", {U"a", U"a"}));
}

TEST(Text, FontsOfADocument) {
  const std::string bytes = noto("NotoSans-Bold.ttf");
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(readFontName(bytes), "Noto Sans Bold");
  EXPECT_THROW(readFontName(""), Error);
  EXPECT_THROW(readFontName("not a font at all"), Error);
  EXPECT_THROW(readFontName(std::string("\0\1\0\0\0\0\0\0\0\0\0\0", 12)), Error);
  std::string id;
  {
    const auto file = media::keepFile(bytes);
    id = file->id;
    EXPECT_EQ(media::findFile(id), file);
    EXPECT_NEAR(inked(line(id.c_str(), U"H")), inked(line("sans-bold", U"H")), 0.1);
    // A letter it lacks is taken from the app's own fonts.
    EXPECT_FALSE(line(id.c_str(), U"\u0915").fills.empty());
  }
  // Damaged ones draw as text without a font does.
  std::string torn = bytes.substr(0, bytes.size() / 3);
  const auto file = media::keepFile(torn);
  EXPECT_FALSE(line(file->id.c_str(), U"H").fills.empty());
}

TEST(Text, DocumentsKeepTheirFonts) {
  const std::string bytes = noto("NotoSans-Bold.ttf");
  Document d;
  d.begin("t");
  const auto font = addFont(d, bytes, "NotoSans-Bold.ttf");
  EXPECT_EQ(addFont(d, bytes, "again.ttf"), font);
  EXPECT_EQ(d.getPending(font)->name, "Noto Sans Bold");
  const std::string id = std::get<std::string>(d.getPending(font)->props.at("media"));
  const auto text = d.create("text"), leader = d.create("leader"), style = d.create("dim_style", "Mine");
  d.set(text, "text", std::string("Abc"));
  d.set(text, "font", id);
  d.set(leader, "font", id);
  d.set(leader, "text", std::string("x"));
  d.set(leader, "points", doc::Points{{0, 0}, {5, 5}});
  d.set(style, "dim_font", id);
  d.set(doc::kDocumentEntity, "dim_font", id);
  d.commit();
  const auto fontOf = [&](doc::EntityId e, const char* k = "font") { return std::get<std::string>(d.get(e)->props.at(k)); };
  // Saved and read again.
  const std::string path = testing::TempDir() + "fonts.aiocad";
  io::saveFile(d, path);
  const auto again = io::loadFile(path);
  ASSERT_TRUE(again->file(id));
  EXPECT_EQ(again->file(id)->bytes, bytes);
  // Deleted: its texts are written in the app's own.
  d.begin("delete");
  d.remove(font);
  d.commit();
  EXPECT_EQ(fontOf(text), "sans");
  EXPECT_EQ(fontOf(leader), "sans");
  EXPECT_EQ(fontOf(style, "dim_font"), "sans");
  EXPECT_EQ(fontOf(doc::kDocumentEntity, "dim_font"), "sans");
  d.undo();
  EXPECT_EQ(fontOf(text), id);
  EXPECT_TRUE(d.get(font));
  // A linked drawing brings its fonts, once.
  Document host;
  for (int i = 0; i < 2; ++i) {
    host.begin("link");
    plan::link(host, doc::kNoEntity, "Part", "x.aiocad", "1", *again);
    host.commit();
  }
  ASSERT_EQ(host.list("font").size(), 1u);
  EXPECT_TRUE(host.file(id));
}

TEST(Text, FontsInDxfAndDwg) {
  Document d;
  d.begin("t");
  const auto font = addFont(d, noto("NotoSans-Bold.ttf"), "NotoSans-Bold.ttf");
  const std::string id = std::get<std::string>(d.getPending(font)->props.at("media"));
  const std::pair<const char*, std::string> texts[] = {
      {"plain", "standard"}, {"simplex", "simplex"}, {"sans", "sans"}, {"bold", "sans-bold"}, {"mine", id}};
  for (const auto& [t, f] : texts) {
    const auto e = d.create("text");
    d.set(e, "text", std::string(t));
    d.set(e, "font", f);
    d.set(e, "multiline", f == "sans");
  }
  const auto hindi = d.create("text");
  d.set(hindi, "text", std::string("\u0915\u092E\u0930\u093E"));
  const auto style = d.create("dim_style", "Mine");
  d.set(style, "dim_font", std::string("sans-bold"));
  const auto dim = d.create("dimension");
  d.set(dim, "points", doc::Points{{0, 0}, {100, 0}, {50, 20}});
  d.set(dim, "style", doc::Ref{style});
  d.commit();
  const auto check = [&](const Document& r, const char* what) {
    std::map<std::string, std::string> found;
    for (const auto e : r.list("text")) found[std::get<std::string>(r.get(e)->props.at("text"))] = std::get<std::string>(r.get(e)->props.at("font"));
    EXPECT_EQ(found["plain"], "standard") << what;
    EXPECT_EQ(found["simplex"], "simplex") << what;
    EXPECT_EQ(found["sans"], "sans") << what;
    EXPECT_EQ(found["bold"], "sans-bold") << what;
    EXPECT_EQ(found["mine"], "sans-bold") << what;
    EXPECT_EQ(found["\u0915\u092E\u0930\u093E"], "sans") << what;
    bool styled = false;
    for (const auto e : r.list("dim_style")) styled = styled || std::get<std::string>(r.get(e)->props.at("dim_font")) == "sans-bold";
    EXPECT_TRUE(styled) << what;
  };
  const std::string dxf = testing::TempDir() + "fonts.dxf", dwg = testing::TempDir() + "fonts.dwg";
  io::exportDxf(d, dxf, "AC1027");
  check(*io::importDxfFile(dxf).document, "dxf");
  io::exportDwg(d, dwg, "AC1027");
  check(*io::importDwgFile(dwg).document, "dwg");
  // Again, with the styles kept from the first time.
  const auto once = io::importDxfFile(dxf).document;
  io::exportDxf(*once, dxf, "AC1027");
  check(*io::importDxfFile(dxf).document, "dxf again");
}

TEST(Text, ManyThreadsAtOnce) {
  std::vector<std::thread> all;
  std::vector<double> widths(8);
  for (size_t i = 0; i < widths.size(); ++i) {
    all.emplace_back([&, i] {
      for (int k = 0; k < 20; ++k) {
        Marks m;
        widths[i] = layoutLine("sans", U"\u0928\u092E\u0938\u094D\u0924\u0947 Hello \u0633\u0644\u0627\u0645", 0.01 * (k + 1), &m);
      }
    });
  }
  for (auto& t : all) t.join();
  for (const double w : widths) EXPECT_EQ(w, widths[0]);
}
