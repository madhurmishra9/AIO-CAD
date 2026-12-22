// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/thumbnail.h"

#include <miniz.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <numbers>

#include "document/schema.h"
#include "draw2d/drawing.h"
#include "error.h"
#include "plan/to_drawing.h"

namespace aiocad::io {
namespace {

using geom2d::Vec2;

struct Line {
  Vec2 a, b;
  uint32_t rgb;  // 0xRRGGBB
};

const doc::Ref* refProp(const doc::Entity& e, const char* name) {
  auto it = e.props.find(name);
  return it == e.props.end() ? nullptr : std::get_if<doc::Ref>(&it->second);
}

double numberProp(const doc::Entity& e, const char* name) {
  auto it = e.props.find(name);
  if (it == e.props.end()) return 0;
  if (auto d = std::get_if<double>(&it->second)) return *d;
  return 0;
}

// Light colours (white, ACI 7, pale yellow...) would vanish on the white thumbnail: draw them
// dark, as the light theme does.
uint32_t onWhite(uint32_t rgba) {
  const double r = ((rgba >> 24) & 0xFF) / 255.0, g = ((rgba >> 16) & 0xFF) / 255.0, b = ((rgba >> 8) & 0xFF) / 255.0;
  if (0.2126 * r + 0.7152 * g + 0.0722 * b > 0.8) return 0x303030;
  return rgba >> 8;
}

// Anti-aliased lines about 1.3 px wide (coverage from the distance to the segment), blended
// into an RGB float image.
class Canvas {
 public:
  explicit Canvas(int n) : n_(n), px_(size_t(n) * n * 3, 1.0f) {}

  void line(Vec2 a, Vec2 b, uint32_t rgb) {
    const float c[3] = {((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f};
    constexpr double kHalfWidth = 0.65;
    const Vec2 d = b - a;
    const double len2 = geom2d::dot(d, d);
    // Walk the major axis, covering a band of pixels across it.
    const bool steep = std::abs(d.y) > std::abs(d.x);
    const double lo = std::floor(std::min(steep ? a.y : a.x, steep ? b.y : b.x) - 1.5);
    const double hi = std::ceil(std::max(steep ? a.y : a.x, steep ? b.y : b.x) + 1.5);
    for (int u = static_cast<int>(std::max(lo, -1.0)); u <= static_cast<int>(std::min(hi, double(n_))); ++u) {
      const double cu = u + 0.5;
      // The segment's minor coordinate at this major coordinate (clamped to the segment).
      const double t = std::abs(steep ? d.y : d.x) < 1e-12 ? 0.0
                                                          : std::clamp((cu - (steep ? a.y : a.x)) / (steep ? d.y : d.x), 0.0, 1.0);
      const double mid = steep ? a.x + d.x * t : a.y + d.y * t;
      for (int v = static_cast<int>(std::floor(mid)) - 2; v <= static_cast<int>(std::floor(mid)) + 2; ++v) {
        const Vec2 p = steep ? Vec2{v + 0.5, cu} : Vec2{cu, v + 0.5};
        const double s = len2 > 0 ? std::clamp(geom2d::dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
        const double dist = geom2d::dist(p, a + d * s);
        const double alpha = std::clamp(kHalfWidth + 0.5 - dist, 0.0, 1.0);
        if (alpha > 0) plot(steep ? v : u, steep ? u : v, alpha, c);
      }
    }
  }

  std::vector<uint8_t> rgb8() const {
    std::vector<uint8_t> out(px_.size());
    for (size_t i = 0; i < px_.size(); ++i) {
      out[i] = static_cast<uint8_t>(std::lround(std::clamp(px_[i], 0.0f, 1.0f) * 255));
    }
    return out;
  }

 private:
  void plot(int x, int y, double alpha, const float* c) {
    if (x < 0 || y < 0 || x >= n_ || y >= n_) return;
    float* p = &px_[(size_t(y) * n_ + x) * 3];
    const float a = static_cast<float>(alpha);
    for (int k = 0; k < 3; ++k) p[k] = p[k] * (1 - a) + c[k] * a;
  }

  int n_;
  std::vector<float> px_;
};

// 2D geometry in model space on visible layers, tessellated to `tol` mm.
std::vector<Line> drawing(const draw2d::Scene& scene, const std::vector<const doc::Entity*>& items,
                          const std::map<doc::EntityId, bool>& layerVisible, double tol) {
  std::vector<Line> out;
  draw2d::DrawOptions opt;
  opt.tolerance = tol;
  opt.pointSize = tol * 4;
  for (const doc::Entity* e : items) {
    const draw2d::Item item = draw2d::draw(scene, *e, opt);
    for (const draw2d::Part& part : item.parts) {
      auto v = layerVisible.find(part.layer);
      if (v != layerVisible.end() && !v->second) continue;
      const uint32_t rgb = onWhite(part.style.rgba);
      for (const draw2d::Stroke& s : part.strokes) {
        for (size_t i = 0; i + 1 < s.size(); ++i) out.push_back({s[i], s[i + 1], rgb});
      }
    }
  }
  return out;
}

// Boxes as an isometric wireframe (x to the lower right, y to the lower left, z up).
std::vector<Line> boxes(const std::vector<const doc::Entity*>& items, const std::map<doc::EntityId, const doc::Entity*>& layers) {
  std::vector<Line> out;
  const double c = std::cos(std::numbers::pi / 6), s = 0.5;
  auto iso = [&](double x, double y, double z) { return Vec2{(x - y) * c, (x + y) * s + z}; };
  for (const doc::Entity* b : items) {
    uint32_t rgba = 0;
    if (auto it = b->props.find("colour"); it != b->props.end()) {
      if (auto col = std::get_if<doc::Colour>(&it->second)) rgba = col->rgba;
    }
    if (const doc::Ref* l = refProp(*b, "layer")) {
      auto layer = layers.find(l->id);
      if (layer != layers.end()) {
        if (auto it = layer->second->props.find("visible"); it != layer->second->props.end()) {
          if (auto vis = std::get_if<bool>(&it->second); vis && !*vis) continue;
        }
        if (rgba == 0) {
          if (auto it = layer->second->props.find("colour"); it != layer->second->props.end()) {
            if (auto col = std::get_if<doc::Colour>(&it->second)) rgba = col->rgba;
          }
        }
      }
    }
    const uint32_t rgb = rgba == 0 ? 0x303030 : onWhite(rgba);
    const double x = numberProp(*b, "x"), y = numberProp(*b, "y"), z = numberProp(*b, "z");
    const double w = numberProp(*b, "width"), d = numberProp(*b, "depth"), h = numberProp(*b, "height");
    Vec2 p[8];
    for (int i = 0; i < 8; ++i) p[i] = iso(x + (i & 1 ? w : 0), y + (i & 2 ? d : 0), z + (i & 4 ? h : 0));
    for (int i = 0; i < 8; ++i) {
      for (int bit : {1, 2, 4}) {
        if (!(i & bit)) out.push_back({p[i], p[i | bit], rgb});
      }
    }
  }
  return out;
}

double spanOf(const geom2d::Box2& b) { return std::max(b.max.x - b.min.x, b.max.y - b.min.y); }

geom2d::Box2 extent(const std::vector<Line>& lines) {
  geom2d::Box2 b;
  for (const Line& l : lines) {
    b.add(l.a);
    b.add(l.b);
  }
  return b;
}

}  // namespace

std::vector<uint8_t> thumbnailRgb(const std::vector<doc::Entity>& entities, int size) {
  if (size < 16 || size > 2048) throw Error(ErrorKind::InvalidArgument, "thumbnail size out of range");
  // A plan is drawn as its drawing (Plan to Draft), as PDF and DXF export draw it.
  if (plan::hasPlanObjects(entities)) {
    doc::EntityId next = 1;
    for (const doc::Entity& e : entities) next = std::max(next, e.id + 1);
    std::vector<doc::Entity> drawing = plan::asDrawing(entities, next).document->snapshot();
    if (!plan::hasPlanObjects(drawing)) return thumbnailRgb(drawing, size);
  }
  draw2d::Scene scene;
  std::map<doc::EntityId, bool> layerVisible;
  std::map<doc::EntityId, const doc::Entity*> layers;
  std::vector<const doc::Entity*> drawn, solids;
  for (const doc::Entity& e : entities) {
    scene.put(e);
    if (e.type == "layer") {
      layers[e.id] = &e;
      auto it = e.props.find("visible");
      const bool* vis = it == e.props.end() ? nullptr : std::get_if<bool>(&it->second);
      layerVisible[e.id] = !vis || *vis;
    } else if (e.type == "box") {
      solids.push_back(&e);
    } else if (const doc::TypeSpec* t = doc::findType(e.type); t && t->drawable2d) {
      const doc::Ref* owner = refProp(e, "owner");
      if (!owner || owner->id == doc::kNoEntity) drawn.push_back(&e);
    }
  }

  std::vector<Line> lines;
  if (!drawn.empty()) {
    // A coarse pass for the extent, then the tolerance for a quarter of a pixel.
    lines = drawing(scene, drawn, layerVisible, 1.0);
    const geom2d::Box2 rough = extent(lines);
    if (!rough.empty()) {
      const double tol = std::max(spanOf(rough) / (size * 4.0), 1e-6);
      if (tol < 0.5) lines = drawing(scene, drawn, layerVisible, tol);
    }
  }
  if (lines.empty()) lines = boxes(solids, layers);
  const geom2d::Box2 b = extent(lines);
  if (lines.empty() || b.empty()) return {};

  const double margin = size * 0.06;
  const double span = spanOf(b);
  const double scale = span > 0 ? (size - 2 * margin) / span : 1.0;
  const Vec2 centre = b.centre();
  auto toPixel = [&](Vec2 p) {
    return Vec2{size * 0.5 + (p.x - centre.x) * scale, size * 0.5 - (p.y - centre.y) * scale};
  };
  Canvas canvas(size);
  for (const Line& l : lines) canvas.line(toPixel(l.a), toPixel(l.b), l.rgb);

  return canvas.rgb8();
}

std::vector<uint8_t> thumbnailPng(const std::vector<doc::Entity>& entities, int size) {
  const std::vector<uint8_t> rgb = thumbnailRgb(entities, size);
  if (rgb.empty()) return {};
  size_t len = 0;
  void* png = tdefl_write_image_to_png_file_in_memory_ex(rgb.data(), size, size, 3, &len, MZ_DEFAULT_LEVEL, MZ_FALSE);
  if (!png) throw Error(ErrorKind::Internal, "thumbnail: PNG encoding failed");
  std::vector<uint8_t> out(static_cast<uint8_t*>(png), static_cast<uint8_t*>(png) + len);
  mz_free(png);
  return out;
}

std::vector<uint8_t> readThumbnail(const std::string& path) {
  std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
  if (!in) throw Error(ErrorKind::Io, "can't open '" + path + "'");
  in.seekg(0, std::ios::end);
  const auto fileSize = static_cast<mz_uint64>(in.tellg());

  mz_zip_archive zip{};
  zip.m_pIO_opaque = &in;
  zip.m_pRead = [](void* opaque, mz_uint64 pos, void* buf, size_t n) -> size_t {
    auto& f = *static_cast<std::ifstream*>(opaque);
    f.clear();
    f.seekg(static_cast<std::streamoff>(pos));
    f.read(static_cast<char*>(buf), static_cast<std::streamsize>(n));
    return static_cast<size_t>(f.gcount());
  };
  if (!mz_zip_reader_init(&zip, fileSize, 0)) throw Error(ErrorKind::Format, "'" + path + "' is not an AIO-CAD file");
  std::vector<uint8_t> out;
  const int idx = mz_zip_reader_locate_file(&zip, "thumb.png", nullptr, 0);
  if (idx >= 0) {
    mz_zip_archive_file_stat st{};
    if (mz_zip_reader_file_stat(&zip, mz_uint(idx), &st) && st.m_uncomp_size <= kMaxThumbnailBytes) {
      out.resize(static_cast<size_t>(st.m_uncomp_size));
      if (!out.empty() && !mz_zip_reader_extract_to_mem(&zip, mz_uint(idx), out.data(), out.size(), 0)) out.clear();
    }
  }
  mz_zip_reader_end(&zip);
  return out;
}

}  // namespace aiocad::io
