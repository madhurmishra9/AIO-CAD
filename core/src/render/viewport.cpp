// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/viewport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

#if defined(__ANDROID__)
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <sys/system_properties.h>
#endif

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <filament/Camera.h>
#include <filament/ColorGrading.h>
#include <filament/ToneMapper.h>
#include <filament/Engine.h>
#include <filament/Fence.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/TextureSampler.h>
#include <filament/TransformManager.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>
#include <geometry/SurfaceOrientation.h>
#include <math/mat4.h>
#include <math/norm.h>
#include <backend/PixelBufferDescriptor.h>
#include <math/vec3.h>
#include <math/vec4.h>
#include <utils/EntityManager.h>

#include "error.h"
#include "render/vulkan_probe.h"
#include "aiocad_materials.h"  // generated: embedded .filamat packages

namespace aiocad::render {

using namespace filament;
using filament::math::float3;
using filament::math::float4;
using filament::math::double4;
using filament::math::mat4;
using filament::math::mat4f;
using filament::math::short4;
using filament::math::double3;

namespace {

constexpr double kPi = 3.14159265358979323846;

Engine::Backend toFilament(Backend b) {
  switch (b) {
    case Backend::OpenGL: return Engine::Backend::OPENGL;
    case Backend::Vulkan: return Engine::Backend::VULKAN;
    case Backend::Metal: return Engine::Backend::METAL;
    case Backend::Default: break;
  }
#if defined(__ANDROID__)
  // Vulkan where the device has a 1.1 driver (Filament's minimum), GLES otherwise (ADR-006).
  return probeVulkan().usable ? Engine::Backend::VULKAN : Engine::Backend::OPENGL;
#elif defined(__APPLE__)
  return Engine::Backend::METAL;
#else
  // Desktop: Vulkan only. Filament's GL path on drivers without Vulkan exits or crashes the
  // process (KNOWN_GAPS G13), so without Vulkan the viewport is unavailable instead.
  return Engine::Backend::VULKAN;
#endif
}

Backend fromFilament(Engine::Backend b) {
  switch (b) {
    case Engine::Backend::OPENGL: return Backend::OpenGL;
    case Engine::Backend::VULKAN: return Backend::Vulkan;
    case Engine::Backend::METAL: return Backend::Metal;
    default: return Backend::Default;
  }
}

// Diagnostics: logcat on Android, stderr elsewhere.
void logInfo(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
#if defined(__ANDROID__)
  __android_log_vprint(ANDROID_LOG_INFO, "AIO-CAD", fmt, args);
#else
  std::fputs("AIO-CAD: ", stderr);
  std::vfprintf(stderr, fmt, args);
  std::fputc('\n', stderr);
#endif
  va_end(args);
}

// Rendering switches for diagnosing GPU-specific problems (KNOWN_GAPS G16). On Android they are
// debug.aiocad.* system properties, which only adb can set; elsewhere they are always on.
bool debugSwitch(const char* name) {
#if defined(__ANDROID__)
  char value[PROP_VALUE_MAX] = {0};
  if (__system_property_get(name, value) > 0) return std::strcmp(value, "0") != 0;
#else
  (void)name;
#endif
  return true;
}

// Android diagnostics only: "debug.aiocad.backend" = "vulkan" or "opengl" overrides the default
// backend (KNOWN_GAPS G16). Elsewhere returns the default.
Engine::Backend debugBackend(Engine::Backend fallback) {
#if defined(__ANDROID__)
  char value[PROP_VALUE_MAX] = {0};
  if (__system_property_get("debug.aiocad.backend", value) > 0) {
    if (std::strcmp(value, "vulkan") == 0) return Engine::Backend::VULKAN;
    if (std::strcmp(value, "opengl") == 0) return Engine::Backend::OPENGL;
  }
#endif
  return fallback;
}

// Fills and pictures have one place in the drawing order; among them, pictures come first.
constexpr uint16_t kFillOrder = 30000;

template <typename T>
void freeVector(void*, size_t, void* user) {
  delete static_cast<std::vector<T>*>(user);
}

}  // namespace

const char* filamentVersion() { return AIOCAD_FILAMENT_VERSION; }

// ----------------------------------------------------------------------------- Impl

constexpr double kFov = 35.0;  // of the orbit camera, vertical, degrees

// A frame that was handed to the GPU. While it draws, tasks run and the next frame is prepared.
struct Viewport::Frame {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> pixels;  // offscreen: where it is read back to
  bool done = false;
  Fence* fence = nullptr;  // window: signals once it was presented
  std::chrono::steady_clock::time_point since;
};

struct Viewport::Impl {
  Engine* engine = nullptr;
  Renderer* renderer = nullptr;
  Scene* scene = nullptr;
  View* view = nullptr;
  Camera* camera = nullptr;
  SwapChain* swapChain = nullptr;
  Material* litMat = nullptr;
  Material* edgeMat = nullptr;
  MaterialInstance* unlitMi = nullptr;  // diagnostics: items drawn unlit (debug.aiocad.lit=0)
  IndirectLight* ibl = nullptr;
  ColorGrading* grading = nullptr;
  utils::Entity cameraEntity, sun;
  Viewport* owner = nullptr;
  Material* lineMat = nullptr;
  Material* fillMat = nullptr;
  Material* imageMat = nullptr;
  Material* glassMat = nullptr;  // null on GLES: glass drawn opaque
  Material* edge3Mat = nullptr;
  Material* tintMat = nullptr;
  bool dimmed = false;
  float pixelRatio = 1;

  // 2D plan view (Draft mode).
  bool mode2d = false;
  std::optional<Plane> plane;
  bool grid = true;
  double cx = 0, cy = 0, mmPerPx = 1;
  double widthsFor = 0;  // the mmPerPx that lines with a real width are set for
  std::optional<std::array<double, 3>> aside;  // cx, cy and mmPerPx before frameAside()
  // What frameAside() framed. A new size frames it again until the view is moved: a sketch's bar
  // and command line take their room only once it is shown.
  std::optional<geom2d::Box2> framed;
  double gridMinor = 10;

  struct Lines {
    utils::Entity entity;
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    MaterialInstance* mi = nullptr;
    geom2d::Box2 bounds;  // world
    LineStyle style;
    bool inScene = false;
  };
  std::map<uint64_t, Lines> lines;
  Lines gridLines[3];  // minor, major, axes
  struct Fills {
    utils::Entity entity;
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    MaterialInstance* mi = nullptr;
    geom2d::Box2 bounds;  // world
    FillStyle style;
    bool inScene = false;
  };
  std::map<uint64_t, Fills> fills;
  struct Shown {  // a picture
    Fills quad;
    PictureStyle style;
  };
  std::map<uint64_t, Shown> pictures;
  std::map<std::string, Texture*> pixels;

  struct Item {
    utils::Entity part, edges;
    VertexBuffer* partVb = nullptr;
    IndexBuffer* partIb = nullptr;
    VertexBuffer* edgeVb = nullptr;
    IndexBuffer* edgeIb = nullptr;
    MaterialInstance* mi = nullptr;
    MaterialInstance* edgeMi = nullptr;
    ItemStyle style;
    bool glass = false;  // mi is a glass instance
    bool inScene = false;  // visible and in 3D mode: 3D items aren't drawn in the 2D view
    Box bounds;
    bool hasBounds = false;
    bool visible = true;
  };
  std::map<uint64_t, Item> items;

  bool offscreen = true;
  bool windowMode = false;  // created with a native window: detaching leaves no swapchain (no readback)
  uint32_t width = 1, height = 1;

  // Orbit camera (Z up).
  float3 target{0, 0, 0};
  float3 centre{0, 0, 0};  // of what was framed
  float radius = 1.f;
  double yaw = -55.0, pitch = 28.0, distance = 3.0;
  // The 3D camera is where fitAll() put it: a new size frames the scene again (the first fit can
  // come before the view has its final size, and a phone can turn), until the camera is orbited or
  // zoomed. Sizes come from resize() and, on Android and Apple, with each native window.
  bool autoFramed = false;
  // Walk camera (plan preview).
  bool walk = false;
  double3 walkEye{0, 0, 0};
  double walkYaw = 90, walkPitch = 0;

  // OpenGL returns the bottom row first; Vulkan (verified headless on lavapipe) returns the top
  // row first. Metal/Windows readback paths must be verified when they are enabled (M1).
  bool readbackBottomUp = false;
  // Window swapchains: the first frames read back the centre pixel and log it, so a device or
  // emulator log shows whether the engine drew into the window (as opposed to the compositor
  // not showing it).
  int probeFrames = 0;
  uint8_t probe[4] = {0, 0, 0, 0};
  bool probeDone = false;

  void createSwapChain(void* window, bool cvPixelBuffer) {
    if (swapChain) {
      if (owner) owner->land(*this);
      engine->destroy(swapChain);
      swapChain = nullptr;
      engine->flushAndWait();
    }
    offscreen = (window == nullptr);
    if (offscreen && windowMode) return;  // surface gone (e.g. app backgrounded): render nothing
    if (offscreen) {
      swapChain = engine->createSwapChain(width, height, SwapChain::CONFIG_READABLE);
    } else {
      uint64_t flags = cvPixelBuffer ? SwapChain::CONFIG_APPLE_CVPIXELBUFFER : 0;
      if (engine->getBackend() == Engine::Backend::OPENGL) flags |= SwapChain::CONFIG_READABLE;  // probe
      swapChain = engine->createSwapChain(window, flags);
      probeFrames = engine->getBackend() == Engine::Backend::OPENGL ? 3 : 0;
#if defined(__ANDROID__)
      auto* w = static_cast<ANativeWindow*>(window);
      logInfo("swapchain %p for window %p: buffers %dx%d format %d, view %ux%u", static_cast<void*>(swapChain),
              window, ANativeWindow_getWidth(w), ANativeWindow_getHeight(w), ANativeWindow_getFormat(w), width,
              height);
#else
      logInfo("swapchain %p for window %p, view %ux%u", static_cast<void*>(swapChain), window, width, height);
#endif
    }
  }

  // Up for a camera that looks this way (radians). Exact: given just "Z is up", Filament picks
  // another direction when looking almost straight up or down.
  static double3 upAt(double yaw, double pitch) {
    return {-std::sin(pitch) * std::cos(yaw), -std::sin(pitch) * std::sin(yaw), std::cos(pitch)};
  }

  void updateCamera() {
    if (mode2d) {
      mmPerPx = std::clamp(mmPerPx, 1e-6, 1e7);
      const double hw = width * mmPerPx / 2, hh = height * mmPerPx / 2;
      const double away = plane ? std::max(100.0, reach() * 1.1) + 1 : 1e4;
      camera->lookAt(double3{cx, cy, away}, double3{cx, cy, 0}, double3{0, 1, 0});
      camera->setProjection(Camera::Projection::ORTHO, -hw, hw, -hh, hh, 0.5, 2 * away);
      updateGrid();
      if (widthsFor != mmPerPx) {
        widthsFor = mmPerPx;
        for (auto& [k, l] : lines) {
          if (l.mi && l.style.widthMm > 0) l.mi->setParameter("halfWidth", halfWidth(l.style));
        }
      }
      if (!owner) return;
      owner->publishView(*this);
      if (plane) owner->publishCamera(*this, away);
      return;
    }
    const double aspectW = double(width) / double(std::max(1u, height));
    if (walk) {
      const double wy = walkYaw * kPi / 180.0, wp = walkPitch * kPi / 180.0;
      const double3 look{std::cos(wp) * std::cos(wy), std::cos(wp) * std::sin(wy), std::sin(wp)};
      camera->lookAt(walkEye, walkEye + look, upAt(wy, wp));
      camera->setProjection(55.0, aspectW, 20.0, 5e5, Camera::Fov::VERTICAL);  // mm: 2 cm to 500 m
      if (owner) owner->publishCamera(*this, {walkEye.x, walkEye.y, walkEye.z}, wy, wp, 55.0);
      return;
    }
    const double y = yaw * kPi / 180.0, p = pitch * kPi / 180.0;
    const double3 dir{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
    const double3 t{target.x, target.y, target.z};
    const double3 eye = t + dir * distance;
    camera->lookAt(eye, t, upAt(y + kPi, -p));
    const double toCentre = length(eye - double3{centre.x, centre.y, centre.z});
    const double farP = toCentre + radius * 4.0;
    const double nearP = std::max({0.01, farP * 1e-4, toCentre - radius * 4.0});
    camera->setProjection(kFov, aspectW, nearP, farP, Camera::Fov::VERTICAL);
    if (owner) owner->publishCamera(*this, {eye.x, eye.y, eye.z}, y + kPi, -p, kFov);
  }
  bool faded() const { return dimmed || (mode2d && plane); }
  // From the sheet's plane to the 2D view, where it is z = 0.
  mat4 toSheet() const {
    if (!mode2d || !plane) return mat4{};
    const double3 o{plane->origin[0], plane->origin[1], plane->origin[2]}, x{plane->x[0], plane->x[1], plane->x[2]},
        y{plane->y[0], plane->y[1], plane->y[2]}, z = cross(x, y);
    // Columns: where the axes of space go.
    return mat4{double4{x.x, y.x, z.x, 0}, double4{x.y, y.y, z.y, 0}, double4{x.z, y.z, z.z, 0},
                double4{-dot(o, x), -dot(o, y), -dot(o, z), 1}};
  }
  // The furthest any solid is from the sheet.
  double reach() const {
    const mat4 m = toSheet();
    double out = 0;
    for (const auto& [k, it] : items) {
      if (!it.hasBounds) continue;
      const Box b = rigidTransform(Box(it.bounds), mat4f(m));
      out = std::max(out, double(std::abs(b.center.z) + b.halfExtent.z));
    }
    return out;
  }
  static float srgbToLinear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
  }

  void applyStyle(Item& it, const ItemStyle& st) {
    it.style = st;
    float3 lin{srgbToLinear(st.rgb[0]), srgbToLinear(st.rgb[1]), srgbToLinear(st.rgb[2])};
    const auto fade = [&](float3 c, float by) { return faded() && !st.overlay ? c * (1 - by) + float3{0.70f} * by : c; };
    lin = fade(lin, 0.55f);
    if (st.overlay) {
      it.mi->setParameter("color", float4{lin, std::clamp(st.alpha, 0.0f, 1.0f)});
    } else if (it.glass) {
      const float a = std::clamp(st.alpha, 0.0f, 1.0f);
      it.mi->setParameter("baseColor", float4{lin * a, a});  // premultiplied
    } else {
      // Translucent without a glass material: opaque, mixed halfway to white.
      if (st.alpha < 1.0f) lin = lin * 0.5f + float3{0.5f};
      it.mi->setParameter(unlitMi ? "color" : "baseColor", lin);
    }
    const float3 e{srgbToLinear(st.edgeRgb[0]), srgbToLinear(st.edgeRgb[1]), srgbToLinear(st.edgeRgb[2])};
    it.edgeMi->setParameter("color", float4{fade(e, 0.5f), 1.0f});
    it.edgeMi->setParameter("halfWidth", st.edgeWidthPx * pixelRatio / 2);
    it.visible = st.visible;
    placeItem(it);
  }
  void placeItem(Item& it) {
    const bool want = it.visible && (!mode2d || plane);
    if (want) {
      auto& tcm = engine->getTransformManager();
      auto& rm = engine->getRenderableManager();
      const mat4f m(toSheet());
      for (utils::Entity e : {it.part, it.edges}) {
        if (e.isNull()) continue;
        if (!tcm.hasComponent(e)) tcm.create(e);
        tcm.setTransform(tcm.getInstance(e), m);
      }
      // Under the drawing, but over its grid.
      const auto priority = [&](utils::Entity e, uint8_t normal) {
        if (!e.isNull()) rm.setPriority(rm.getInstance(e), mode2d ? 2 : normal);
      };
      priority(it.part, 4);
      priority(it.edges, it.style.overlay ? 6 : 5);
    }
    if (want == it.inScene) return;
    for (utils::Entity e : {it.part, it.edges}) {
      if (e.isNull()) continue;
      if (want) {
        scene->addEntity(e);
      } else {
        scene->remove(e);
      }
    }
    it.inScene = want;
  }

  // After the mode or the plane changed.
  void placeItems() {
    for (auto& [k, it] : items) applyStyle(it, ItemStyle(it.style));  // some fade
  }

  void destroyItem(Item& it) {
    auto& em = utils::EntityManager::get();
    for (utils::Entity* e : {&it.part, &it.edges}) {
      if (e->isNull()) continue;
      scene->remove(*e);
      engine->destroy(*e);
      em.destroy(*e);
      *e = {};
    }
    if (it.partVb) engine->destroy(it.partVb), it.partVb = nullptr;
    if (it.partIb) engine->destroy(it.partIb), it.partIb = nullptr;
    if (it.edgeVb) engine->destroy(it.edgeVb), it.edgeVb = nullptr;
    if (it.edgeIb) engine->destroy(it.edgeIb), it.edgeIb = nullptr;
    if (it.mi) engine->destroy(it.mi), it.mi = nullptr;
    if (it.edgeMi) engine->destroy(it.edgeMi), it.edgeMi = nullptr;
  }

  // ------------------------------------------------------------- 2D lines
  float halfWidth(const LineStyle& st) const {
    if (!(st.widthMm > 0)) return std::max(1.5f, st.widthPx * pixelRatio) * 0.5f;
    // From afar thick lines still look thicker than thin ones.
    const float least = std::max(1.f, pixelRatio * (0.6f + 1.6f * st.widthMm));
    return std::max(least, float(double(st.widthMm) / mmPerPx)) * 0.5f;
  }
  void applyLineStyle(Lines& l, const LineStyle& st) {
    l.style = st;
    if (!l.mi) return;
    float r = st.rgba[0], g = st.rgba[1], b = st.rgba[2];
    if (r >= 0.99f && g >= 0.99f && b >= 0.99f) {
      // White (AutoCAD colour 7) on our light paper: the foreground colour.
      r = 0.08f;
      g = 0.09f;
      b = 0.11f;
    }
    l.mi->setParameter("color", float4{srgbToLinear(r), srgbToLinear(g), srgbToLinear(b), std::clamp(st.rgba[3], 0.f, 1.f)});
    // At least 0.75 px: a 1 px line straddling two pixel rows still reads as solid when anti-aliased.
    l.mi->setParameter("halfWidth", halfWidth(st));
    const int n = std::clamp(st.patternCount, 0, 6);
    float total = 0;
    for (int k = 0; k < n; ++k) total += std::abs(st.pattern[k]);
    l.mi->setParameter("dashA", float4{st.pattern[0], st.pattern[1], st.pattern[2], st.pattern[3]});
    l.mi->setParameter("dashB", float4{st.pattern[4], st.pattern[5], float(total > 0 ? n : 0), total});
    l.mi->setParameter("minRepeat", st.minRepeatPx * pixelRatio);
    auto& rm = engine->getRenderableManager();
    rm.setPriority(rm.getInstance(l.entity), std::min<uint8_t>(st.priority, 7));
    l.style = st;
    placeLines(l);
  }
  // Drawing lines and fills show in the 2D view only (in 3D they'd lie flat on the floor).
  void placeLines(Lines& l) {
    const bool show = l.style.visible && mode2d;
    if (show != l.inScene) {
      if (show) {
        scene->addEntity(l.entity);
      } else {
        scene->remove(l.entity);
      }
      l.inScene = show;
    }
  }
  void placeFills(Fills& f) {
    const bool show = f.style.visible && mode2d;
    if (show != f.inScene) {
      if (show) {
        scene->addEntity(f.entity);
      } else {
        scene->remove(f.entity);
      }
      f.inScene = show;
    }
  }

  void destroyLines(Lines& l) {
    if (!l.entity.isNull()) {
      scene->remove(l.entity);
      engine->destroy(l.entity);
      utils::EntityManager::get().destroy(l.entity);
      l.entity = {};
    }
    if (l.vb) engine->destroy(l.vb), l.vb = nullptr;
    if (l.ib) engine->destroy(l.ib), l.ib = nullptr;
    if (l.mi) engine->destroy(l.mi), l.mi = nullptr;
    l.inScene = false;
    l.bounds = {};
  }

  void buildLines(Lines& l, draw2d::LineMesh&& m, const LineStyle& st) {
    destroyLines(l);
    l.style = st;
    if (m.vertices.empty()) return;
    const size_t nv = m.vertices.size(), ni = m.indices.size();
    auto* verts = new std::vector<draw2d::LineVertex>(std::move(m.vertices));
    auto* idx = new std::vector<uint32_t>(std::move(m.indices));
    constexpr uint8_t stride = sizeof(draw2d::LineVertex);
    l.vb = VertexBuffer::Builder()
               .vertexCount(uint32_t(nv))
               .bufferCount(1)
               .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT2, 0, stride)
               .attribute(VertexAttribute::CUSTOM0, 0, VertexBuffer::AttributeType::FLOAT4, 8, stride)
               .build(*engine);
    l.vb->setBufferAt(*engine, 0,
                      VertexBuffer::BufferDescriptor(verts->data(), nv * stride, freeVector<draw2d::LineVertex>, verts));
    l.ib = IndexBuffer::Builder().indexCount(uint32_t(ni)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
    l.ib->setBuffer(*engine,
                    IndexBuffer::BufferDescriptor(idx->data(), ni * sizeof(uint32_t), freeVector<uint32_t>, idx));
    l.mi = lineMat->createInstance();
    l.entity = utils::EntityManager::get().create();
    const float3 lo{float(m.bounds.min.x - m.origin.x), float(m.bounds.min.y - m.origin.y), -1.f};
    const float3 hi{float(m.bounds.max.x - m.origin.x), float(m.bounds.max.y - m.origin.y), 1.f};
    RenderableManager::Builder(1)
        .boundingBox(Box().set(lo, hi))
        .material(0, l.mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, l.vb, l.ib, 0, ni)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .priority(std::min<uint8_t>(st.priority, 7))
        .build(*engine, l.entity);
    auto& tcm = engine->getTransformManager();
    tcm.create(l.entity);
    tcm.setTransform(tcm.getInstance(l.entity), mat4::translation(double3{m.origin.x, m.origin.y, 0.0}));
    l.bounds = m.bounds;
    applyLineStyle(l, st);
  }

  void clearLines() {
    for (auto& [k, l] : lines) destroyLines(l);
    lines.clear();
    for (auto& [k, f] : fills) destroyFills(f);
    fills.clear();
    for (auto& [k, p] : pictures) destroyFills(p.quad);
    pictures.clear();
  }

  // ------------------------------------------------------------- 2D fills
  void applyFillStyle(Fills& f, const FillStyle& st) {
    f.style = st;
    if (!f.mi) return;
    float r = st.rgba[0], g = st.rgba[1], b = st.rgba[2];
    if (r >= 0.99f && g >= 0.99f && b >= 0.99f) {  // as lines: white is the foreground colour
      r = 0.08f;
      g = 0.09f;
      b = 0.11f;
    }
    f.mi->setParameter("color", float4{srgbToLinear(r), srgbToLinear(g), srgbToLinear(b), std::clamp(st.rgba[3], 0.f, 1.f)});
    auto& rm = engine->getRenderableManager();
    rm.setPriority(rm.getInstance(f.entity), std::min<uint8_t>(st.priority, 7));
    f.style = st;
    placeFills(f);
  }

  void destroyFills(Fills& f) {
    if (!f.entity.isNull()) {
      scene->remove(f.entity);
      engine->destroy(f.entity);
      utils::EntityManager::get().destroy(f.entity);
      f.entity = {};
    }
    if (f.vb) engine->destroy(f.vb), f.vb = nullptr;
    if (f.ib) engine->destroy(f.ib), f.ib = nullptr;
    if (f.mi) engine->destroy(f.mi), f.mi = nullptr;
    f.inScene = false;
    f.bounds = {};
  }

  void buildFills(Fills& f, draw2d::FillMesh&& m, const FillStyle& st) {
    destroyFills(f);
    f.style = st;
    if (m.indices.empty()) return;
    const size_t nv = m.xy.size() / 2, ni = m.indices.size();
    auto* verts = new std::vector<float>(std::move(m.xy));
    auto* idx = new std::vector<uint32_t>(std::move(m.indices));
    f.vb = VertexBuffer::Builder()
               .vertexCount(uint32_t(nv))
               .bufferCount(1)
               .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT2, 0, 8)
               .build(*engine);
    f.vb->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(verts->data(), nv * 8, freeVector<float>, verts));
    f.ib = IndexBuffer::Builder().indexCount(uint32_t(ni)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
    f.ib->setBuffer(*engine,
                    IndexBuffer::BufferDescriptor(idx->data(), ni * sizeof(uint32_t), freeVector<uint32_t>, idx));
    f.mi = fillMat->createInstance();
    f.entity = utils::EntityManager::get().create();
    const float3 lo{float(m.bounds.min.x - m.origin.x), float(m.bounds.min.y - m.origin.y), -1.f};
    const float3 hi{float(m.bounds.max.x - m.origin.x), float(m.bounds.max.y - m.origin.y), 1.f};
    RenderableManager::Builder(1)
        .boundingBox(Box().set(lo, hi))
        .material(0, f.mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, f.vb, f.ib, 0, ni)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .priority(std::min<uint8_t>(st.priority, 7))
        .blendOrder(0, kFillOrder)
        .globalBlendOrderEnabled(0, true)
        .build(*engine, f.entity);
    auto& tcm = engine->getTransformManager();
    tcm.create(f.entity);
    tcm.setTransform(tcm.getInstance(f.entity), mat4::translation(double3{m.origin.x, m.origin.y, 0.0}));
    f.bounds = m.bounds;
    applyFillStyle(f, st);
  }

  // ------------------------------------------------------------- pictures
  void applyPictureStyle(Shown& p, const PictureStyle& st) {
    p.style = st;
    if (!p.quad.mi) return;
    p.quad.mi->setParameter("opacity", std::clamp(st.opacity, 0.f, 1.f));
    auto& rm = engine->getRenderableManager();
    rm.setBlendOrderAt(rm.getInstance(p.quad.entity), 0, std::min<uint16_t>(st.order, kFillOrder - 1));
    p.quad.style.visible = st.visible;
    placeFills(p.quad);
  }

  void buildPicture(Shown& p, PictureMesh&& m, const std::string& name, const PictureStyle& st) {
    Fills& q = p.quad;
    destroyFills(q);
    p.style = st;
    const auto image = pixels.find(name);
    if (m.indices.empty() || image == pixels.end()) return;
    const size_t nv = m.corners.size() / 4, ni = m.indices.size();
    auto* verts = new std::vector<float>(std::move(m.corners));
    auto* idx = new std::vector<uint32_t>(std::move(m.indices));
    q.vb = VertexBuffer::Builder()
               .vertexCount(uint32_t(nv))
               .bufferCount(1)
               .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT2, 0, 16)
               .attribute(VertexAttribute::CUSTOM0, 0, VertexBuffer::AttributeType::FLOAT2, 8, 16)
               .build(*engine);
    q.vb->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(verts->data(), nv * 16, freeVector<float>, verts));
    q.ib = IndexBuffer::Builder().indexCount(uint32_t(ni)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
    q.ib->setBuffer(*engine, IndexBuffer::BufferDescriptor(idx->data(), ni * sizeof(uint32_t), freeVector<uint32_t>, idx));
    q.mi = imageMat->createInstance();
    q.mi->setParameter("image", image->second,
                       TextureSampler(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR));
    q.entity = utils::EntityManager::get().create();
    const float3 lo{float(m.bounds.min.x - m.origin.x), float(m.bounds.min.y - m.origin.y), -1.f};
    const float3 hi{float(m.bounds.max.x - m.origin.x), float(m.bounds.max.y - m.origin.y), 1.f};
    RenderableManager::Builder(1)
        .boundingBox(Box().set(lo, hi))
        .material(0, q.mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, q.vb, q.ib, 0, ni)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .priority(FillStyle{}.priority)
        .globalBlendOrderEnabled(0, true)
        .build(*engine, q.entity);
    auto& tcm = engine->getTransformManager();
    tcm.create(q.entity);
    tcm.setTransform(tcm.getInstance(q.entity), mat4::translation(double3{m.origin.x, m.origin.y, 0.0}));
    q.bounds = m.bounds;
    applyPictureStyle(p, st);
  }

  void setPixels(const std::string& name, media::Pixels&& from) {
    removePixels(name);
    if (from.rgba.empty()) return;
    auto* kept = new std::vector<uint8_t>(std::move(from.rgba));
    Texture* t = Texture::Builder()
                     .width(uint32_t(from.width))
                     .height(uint32_t(from.height))
                     .levels(0xFF)
                     .sampler(Texture::Sampler::SAMPLER_2D)
                     .format(Texture::InternalFormat::SRGB8_A8)
                     .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
                     .build(*engine);
    t->setImage(*engine, 0, Texture::PixelBufferDescriptor(kept->data(), kept->size(), Texture::Format::RGBA, Texture::Type::UBYTE,
                                                           freeVector<uint8_t>, kept));
    t->generateMipmaps(*engine);
    pixels[name] = t;
  }

  void removePixels(const std::string& name) {
    const auto it = pixels.find(name);
    if (it == pixels.end()) return;
    engine->destroy(it->second);
    pixels.erase(it);
  }

  // The grid of the plan view: minor lines at least 8 logical pixels apart (a power of ten mm),
  // major lines every ten, and the axes. Rebuilt on every camera change (a few hundred lines).
  void updateGrid() {
    const bool show = mode2d && grid;
    if (!show) {
      for (auto& g : gridLines) {
        if (g.inScene) {
          scene->remove(g.entity);
          g.inScene = false;
        }
      }
      return;
    }
    const double minPx = 8.0 * pixelRatio;
    double s = std::pow(10.0, std::ceil(std::log10(std::max(1e-9, minPx * mmPerPx))));
    gridMinor = s;
    const double hw = width * mmPerPx / 2, hh = height * mmPerPx / 2;
    const double x0 = cx - hw, x1 = cx + hw, y0 = cy - hh, y1 = cy + hh;
    const geom2d::Vec2 origin{std::floor(cx / (10 * s)) * 10 * s, std::floor(cy / (10 * s)) * 10 * s};
    draw2d::LineMesh minor, major, axes;
    minor.origin = major.origin = axes.origin = origin;
    const auto i0 = static_cast<int64_t>(std::floor(x0 / s)), i1 = static_cast<int64_t>(std::ceil(x1 / s));
    const auto j0 = static_cast<int64_t>(std::floor(y0 / s)), j1 = static_cast<int64_t>(std::ceil(y1 / s));
    if (i1 - i0 < 4000 && j1 - j0 < 4000) {
      for (int64_t i = i0; i <= i1; ++i) {
        const double x = double(i) * s;
        (i == 0 ? axes : i % 10 == 0 ? major : minor).append({{x, y0}, {x, y1}});
      }
      for (int64_t j = j0; j <= j1; ++j) {
        const double y = double(j) * s;
        (j == 0 ? axes : j % 10 == 0 ? major : minor).append({{x0, y}, {x1, y}});
      }
    }
    LineStyle st[3];
    st[0].rgba[3] = 0.06f;
    st[1].rgba[3] = 0.14f;
    st[2].rgba[0] = 0.25f;
    st[2].rgba[1] = 0.32f;
    st[2].rgba[2] = 0.45f;
    st[2].rgba[3] = 0.45f;
    draw2d::LineMesh* meshes[3] = {&minor, &major, &axes};
    for (int k = 0; k < 3; ++k) {
      st[k].priority = 0;  // under a sheet's paper
      buildLines(gridLines[k], std::move(*meshes[k]), st[k]);
    }
  }

  void removeItem(uint64_t key) {
    auto found = items.find(key);
    if (found == items.end()) return;
    destroyItem(found->second);
    items.erase(found);
  }

  void clearItems() {
    for (auto& [k, it] : items) destroyItem(it);
    items.clear();
  }

  void setItem(uint64_t key, geom::Mesh&& m, const ItemStyle& style) {
    removeItem(key);
    Item it;  // applyStyle puts its entities in the scene
    it.glass = !style.overlay && style.alpha < 1.0f && glassMat && !unlitMi;
    it.mi = (style.overlay ? tintMat : it.glass ? glassMat : unlitMi ? edgeMat : litMat)->createInstance();
    if (!style.overlay) it.mi->setPolygonOffset(1.0f, 1.0f);  // keep faces behind what lies on them
    it.edgeMi = edge3Mat->createInstance();
    const size_t nv = m.positions.size() / 3;
    auto& em = utils::EntityManager::get();
    const float3 bmin{m.boundsMin[0], m.boundsMin[1], m.boundsMin[2]};
    const float3 bmax{m.boundsMax[0], m.boundsMax[1], m.boundsMax[2]};
    const Box aabb = Box().set(bmin, bmax);
    it.bounds = aabb;
    it.hasBounds = !style.overlay && (nv > 0 || !m.edgePositions.empty());

    if (nv > 0) {
      // Tangent frames from normals (required by lit materials).
      auto* quats = new std::vector<short4>(nv);
      {
        geometry::SurfaceOrientation* so = geometry::SurfaceOrientation::Builder()
                                               .vertexCount(nv)
                                               .normals(reinterpret_cast<const float3*>(m.normals.data()))
                                               .build();
        so->getQuats(quats->data(), nv);
        delete so;
      }
      auto* pos = new std::vector<float>(std::move(m.positions));
      auto* idx = new std::vector<uint32_t>(std::move(m.indices));
      it.partVb = VertexBuffer::Builder()
                      .vertexCount(uint32_t(nv))
                      .bufferCount(2)
                      .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3)
                      .attribute(VertexAttribute::TANGENTS, 1, VertexBuffer::AttributeType::SHORT4)
                      .normalized(VertexAttribute::TANGENTS)
                      .build(*engine);
      it.partVb->setBufferAt(*engine, 0,
                             VertexBuffer::BufferDescriptor(pos->data(), pos->size() * sizeof(float),
                                                            freeVector<float>, pos));
      it.partVb->setBufferAt(*engine, 1,
                             VertexBuffer::BufferDescriptor(quats->data(), quats->size() * sizeof(short4),
                                                            freeVector<short4>, quats));
      const size_t ni = idx->size();
      it.partIb =
          IndexBuffer::Builder().indexCount(uint32_t(ni)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
      it.partIb->setBuffer(*engine, IndexBuffer::BufferDescriptor(idx->data(), ni * sizeof(uint32_t),
                                                                  freeVector<uint32_t>, idx));
      it.part = em.create();
      RenderableManager::Builder(1)
          .boundingBox(aabb)
          .material(0, it.mi)
          .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, it.partVb, it.partIb, 0, ni)
          .culling(false)
          .castShadows(false)
          .receiveShadows(false)
          .build(*engine, it.part);
    }

    const size_t segments = style.edgeWidthPx > 0 ? m.edgePositions.size() / 6 : 0;
    if (segments > 0) {
      struct V {
        float at[3], other[3], side;
      };
      auto* verts = new std::vector<V>;
      auto* eidx = new std::vector<uint32_t>;
      verts->reserve(4 * segments);
      eidx->reserve(6 * segments);
      for (size_t k = 0; k < segments; ++k) {
        const float *a = &m.edgePositions[6 * k], *b = a + 3;
        const uint32_t v = uint32_t(verts->size());
        verts->push_back({{a[0], a[1], a[2]}, {b[0], b[1], b[2]}, 1});
        verts->push_back({{a[0], a[1], a[2]}, {b[0], b[1], b[2]}, -1});
        verts->push_back({{b[0], b[1], b[2]}, {a[0], a[1], a[2]}, 1});
        verts->push_back({{b[0], b[1], b[2]}, {a[0], a[1], a[2]}, -1});
        // Seen from each end the sides are swapped: the quad is 0, 1, 2, 3 around.
        eidx->insert(eidx->end(), {v, v + 1, v + 2, v, v + 2, v + 3});
      }
      const size_t nev = verts->size(), nei = eidx->size();
      it.edgeVb = VertexBuffer::Builder()
                      .vertexCount(uint32_t(nev))
                      .bufferCount(1)
                      .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
                      .attribute(VertexAttribute::CUSTOM0, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(V))
                      .build(*engine);
      it.edgeVb->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(verts->data(), nev * sizeof(V), freeVector<V>, verts));
      it.edgeIb =
          IndexBuffer::Builder().indexCount(uint32_t(nei)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
      it.edgeIb->setBuffer(*engine, IndexBuffer::BufferDescriptor(eidx->data(), nei * sizeof(uint32_t),
                                                                  freeVector<uint32_t>, eidx));
      it.edges = em.create();
      RenderableManager::Builder(1)
          .boundingBox(aabb)
          .material(0, it.edgeMi)
          .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, it.edgeVb, it.edgeIb, 0, nei)
          .culling(false)
          .castShadows(false)
          .receiveShadows(false)
          .priority(style.overlay ? 6 : 5)
          .build(*engine, it.edges);
    }
    applyStyle(it, style);
    const bool deeper = it.hasBounds && mode2d && plane;
    items.emplace(key, it);
    if (deeper) updateCamera();  // it may reach further from the sheet
  }

  geom2d::Box2 fitAll2d() {
    geom2d::Box2 b;
    for (const auto& [k, l] : lines) {
      if (l.inScene) b.add(l.bounds);
    }
    for (const auto& [k, f] : fills) {
      if (f.inScene) b.add(f.bounds);
    }
    const mat4f sheet(toSheet());
    for (const auto& [k, it] : items) {
      if (!plane || !it.hasBounds || !it.visible) continue;  // solids show behind a sketch only
      const Box at = rigidTransform(Box(it.bounds), sheet);
      const float3 lo = at.getMin(), hi = at.getMax();
      b.add(geom2d::Vec2{lo.x, lo.y});
      b.add(geom2d::Vec2{hi.x, hi.y});
    }
    if (b.empty()) b = geom2d::Box2{{-100, -100}, {100, 100}};
    frame2d(b);
    return b;
  }

  void frame2d(const geom2d::Box2& b) {
    const double w = std::max(b.max.x - b.min.x, 1e-3), h = std::max(b.max.y - b.min.y, 1e-3);
    cx = (b.min.x + b.max.x) / 2;
    cy = (b.min.y + b.max.y) / 2;
    mmPerPx = std::max(w / (std::max(1u, width) * 0.9), h / (std::max(1u, height) * 0.9));
    updateCamera();
  }

  // After the view's size changed (resize, or a new native window on Android and Apple).
  void sizeChanged() {
    if (autoFramed && !mode2d && !walk) {
      fitAll();
    } else if (framed && mode2d) {
      frame2d(*framed);
    } else {
      updateCamera();
    }
  }

  void fitAll() {
    if (mode2d) {
      framed.reset();
      fitAll2d();
      return;
    }
    bool any = false;
    float3 lo{0, 0, 0}, hi{0, 0, 0};
    for (int pass = 0; pass < 2 && !any; ++pass) {
      for (const auto& [k, it] : items) {
        if (!it.hasBounds || (pass == 0 && !it.visible)) continue;
        const float3 a = it.bounds.getMin(), b = it.bounds.getMax();
        if (!any) {
          lo = a;
          hi = b;
          any = true;
        } else {
          lo = min(lo, a);
          hi = max(hi, b);
        }
      }
    }
    if (!any) {
      lo = float3{-50, -50, -50};
      hi = float3{50, 50, 50};
    }
    centre = target = (lo + hi) * 0.5f;
    radius = std::max(1e-3f, length(hi - lo) * 0.5f);
    // The narrower of the two fields of view (35° vertical) decides: tall, narrow panes too.
    const double aspect = double(width) / double(std::max(1u, height));
    const double half = std::min(kFov * kPi / 360.0, std::atan(std::tan(kFov * kPi / 360.0) * aspect));
    distance = radius / std::sin(half) * 1.15;
    autoFramed = true;
    updateCamera();
  }

  // ------------------------------------------------------------------ frames
  // More would only show an older camera.
  static constexpr size_t kInFlight = 2;
  std::deque<std::unique_ptr<Frame>> flying;
  std::vector<uint8_t> spare;  // a buffer to use again

  static void onReadback(void*, size_t, void* user) { static_cast<Frame*>(user)->done = true; }
  static void onProbe(void*, size_t, void* user) { static_cast<Impl*>(user)->probeDone = true; }

  // Hands a frame to the GPU. False if it has no room for one yet (or there is no surface).
  bool submit() {
    if (!swapChain || !renderer->beginFrame(swapChain)) return false;
    auto f = std::make_unique<Frame>();
    f->width = width, f->height = height;
    f->since = std::chrono::steady_clock::now();
    renderer->render(view);
    if (offscreen) {
      f->pixels = std::move(spare);
      f->pixels.resize(size_t(width) * height * 4);
      renderer->readPixels(0, 0, width, height,
                           backend::PixelBufferDescriptor(f->pixels.data(), f->pixels.size(),
                                                          backend::PixelDataFormat::RGBA,
                                                          backend::PixelDataType::UBYTE, &onReadback, f.get()));
    }
    const bool probing = !offscreen && probeFrames > 0;
    if (probing) {
      probeDone = false;
      renderer->readPixels(width / 2, height / 2, 1, 1,
                           backend::PixelBufferDescriptor(probe, sizeof(probe), backend::PixelDataFormat::RGBA,
                                                          backend::PixelDataType::UBYTE, &onProbe, this));
    }
    renderer->endFrame();
    // Comes after the driver has presented (eglSwapBuffers or vkQueuePresent ran), so that the image is
    // in the platform's surface when on_frame tells the UI to redraw.
    if (!offscreen) f->fence = engine->createFence();
    engine->flush();
    flying.push_back(std::move(f));
    if (probing) {
      --probeFrames;
      for (int i = 0; i < 100 && !probeDone; ++i) {
        engine->flushAndWait();
        engine->pumpMessageQueues();
      }
      if (probeDone) {
        logInfo("window frame probe: centre pixel rgba(%u,%u,%u,%u) of %ux%u", probe[0], probe[1], probe[2],
                probe[3], width, height);
      } else {
        logInfo("window frame probe: readback did not complete");
      }
    }
    return true;
  }

  // The oldest frame, if the GPU is done with it.
  std::unique_ptr<Frame> finished() {
    if (flying.empty()) return nullptr;
    engine->pumpMessageQueues();  // calls onReadback
    Frame& f = *flying.front();
    if (f.fence && f.fence->wait(Fence::Mode::DONT_FLUSH, 0) != Fence::FenceStatus::TIMEOUT_EXPIRED) {
      engine->destroy(f.fence);
      f.fence = nullptr;
      f.done = true;
    }
    if (!f.done) return nullptr;
    auto out = std::move(flying.front());
    flying.pop_front();
    return out;
  }
};

// ----------------------------------------------------------------------------- Viewport

Viewport::Viewport(const ViewportDesc& desc) {
  std::promise<void> ready;
  std::future<void> started = ready.get_future();
  thread_ = std::thread([this, desc, &ready] { threadMain(desc, &ready); });
  started.wait();
  if (startupError_) {
    thread_.join();
    std::rethrow_exception(startupError_);
  }
}

Viewport::~Viewport() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    quit_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void Viewport::post(std::function<void(Impl&)> task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back(std::move(task));
  }
  cv_.notify_all();
}

void Viewport::postAndWait(std::function<void(Impl&)> task) {
  std::promise<void> done;
  std::future<void> f = done.get_future();
  post([&task, &done](Impl& impl) {
    try {
      task(impl);
      done.set_value();
    } catch (...) {
      done.set_exception(std::current_exception());
    }
  });
  f.get();  // rethrows
}

void Viewport::setMesh(geom::Mesh mesh) {
  auto shared = std::make_shared<geom::Mesh>(std::move(mesh));
  post([shared](Impl& i) {
    i.clearItems();
    ItemStyle style;
    style.rgb[0] = 0.65f;  // the M0 test part colour
    style.rgb[1] = 0.77f;
    style.rgb[2] = 0.89f;
    i.setItem(0, std::move(*shared), style);
    i.fitAll();
  });
  requestFrame();
}

void Viewport::setItem(uint64_t key, geom::Mesh mesh, const ItemStyle& style) {
  auto shared = std::make_shared<geom::Mesh>(std::move(mesh));
  post([key, shared, style](Impl& i) { i.setItem(key, std::move(*shared), style); });
  requestFrame();
}

void Viewport::setItemStyle(uint64_t key, const ItemStyle& style) {
  post([key, style](Impl& i) {
    auto found = i.items.find(key);
    if (found != i.items.end()) i.applyStyle(found->second, style);
  });
  requestFrame();
}

void Viewport::removeItem(uint64_t key) {
  post([key](Impl& i) { i.removeItem(key); });
  requestFrame();
}

void Viewport::clearItems() {
  post([](Impl& i) {
    i.clearItems();
    i.clearLines();
  });
  requestFrame();
}

void Viewport::setLines(uint64_t key, draw2d::LineMesh mesh, const LineStyle& style) {
  auto shared = std::make_shared<draw2d::LineMesh>(std::move(mesh));
  post([key, shared, style](Impl& i) { i.buildLines(i.lines[key], std::move(*shared), style); });
  requestFrame();
}

void Viewport::setLineStyle(uint64_t key, const LineStyle& style) {
  post([key, style](Impl& i) {
    auto found = i.lines.find(key);
    if (found != i.lines.end()) i.applyLineStyle(found->second, style);
  });
  requestFrame();
}

void Viewport::removeLines(uint64_t key) {
  post([key](Impl& i) {
    auto found = i.lines.find(key);
    if (found == i.lines.end()) return;
    i.destroyLines(found->second);
    i.lines.erase(found);
  });
  requestFrame();
}

void Viewport::setFills(uint64_t key, draw2d::FillMesh mesh, const FillStyle& style) {
  auto shared = std::make_shared<draw2d::FillMesh>(std::move(mesh));
  post([key, shared, style](Impl& i) { i.buildFills(i.fills[key], std::move(*shared), style); });
  requestFrame();
}

void Viewport::setFillStyle(uint64_t key, const FillStyle& style) {
  post([key, style](Impl& i) {
    auto found = i.fills.find(key);
    if (found != i.fills.end()) i.applyFillStyle(found->second, style);
  });
  requestFrame();
}

void Viewport::removeFills(uint64_t key) {
  post([key](Impl& i) {
    auto found = i.fills.find(key);
    if (found == i.fills.end()) return;
    i.destroyFills(found->second);
    i.fills.erase(found);
  });
  requestFrame();
}

void Viewport::setPixels(const std::string& name, media::Pixels pixels) {
  auto shared = std::make_shared<media::Pixels>(std::move(pixels));
  post([name, shared](Impl& i) { i.setPixels(name, std::move(*shared)); });
}

void Viewport::removePixels(const std::string& name) {
  post([name](Impl& i) { i.removePixels(name); });
}

void Viewport::setPicture(uint64_t key, PictureMesh mesh, const std::string& pixels, const PictureStyle& style) {
  auto shared = std::make_shared<PictureMesh>(std::move(mesh));
  post([key, shared, pixels, style](Impl& i) { i.buildPicture(i.pictures[key], std::move(*shared), pixels, style); });
  requestFrame();
}

void Viewport::setPictureStyle(uint64_t key, const PictureStyle& style) {
  post([key, style](Impl& i) {
    const auto found = i.pictures.find(key);
    if (found != i.pictures.end()) i.applyPictureStyle(found->second, style);
  });
  requestFrame();
}

void Viewport::removePicture(uint64_t key) {
  post([key](Impl& i) {
    const auto found = i.pictures.find(key);
    if (found == i.pictures.end()) return;
    i.destroyFills(found->second.quad);
    i.pictures.erase(found);
  });
  requestFrame();
}

void Viewport::setMode2D(bool on) {
  post([on](Impl& i) {
    if (i.mode2d == on) return;
    i.mode2d = on;
    i.placeItems();
    for (auto& [k, l] : i.lines) i.placeLines(l);
    for (auto& [k, f] : i.fills) i.placeFills(f);
    for (auto& [k, p] : i.pictures) i.placeFills(p.quad);
    if (!on) i.updateGrid();  // hides it
    if (on && i.framed) {
      i.framed = i.fitAll2d();  // framed before what it shows in 2D was there
    } else {
      i.updateCamera();
    }
    if (!on) i.owner->publishView(i);
  });
  requestFrame();
}

void Viewport::setPlane(std::optional<Plane> plane) {
  post([plane](Impl& i) {
    if (i.plane == plane) return;
    i.plane = plane;
    if (!i.mode2d) return;
    i.placeItems();
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::pan(float dxPx, float dyPx) {
  if (!std::isfinite(dxPx) || !std::isfinite(dyPx)) throw Error(ErrorKind::InvalidArgument, "pan must be finite");
  post([dxPx, dyPx](Impl& i) {
    if (!i.mode2d) {
      if (i.walk) return;
      const part::Camera c = i.owner->camera();
      const double mm = i.distance / c.pixelsPerUnit;  // per pixel, where the target is
      for (int k = 0; k < 3; ++k) i.target[size_t(k)] += float((-dxPx * c.right[k] + dyPx * c.up[k]) * mm);
      i.autoFramed = false;
      i.updateCamera();
      return;
    }
    // Screen y grows downwards, world y upwards.
    i.framed.reset();
    i.cx -= double(dxPx) * i.mmPerPx;
    i.cy += double(dyPx) * i.mmPerPx;
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::zoomAt(float factor, float px, float py) {
  if (!(factor > 0) || !std::isfinite(factor) || !std::isfinite(px) || !std::isfinite(py)) {
    throw Error(ErrorKind::InvalidArgument, "zoom factor must be > 0 and the point finite");
  }
  post([factor, px, py](Impl& i) {
    if (!i.mode2d) {
      // As in 2D, for what is as far away as the target.
      if (i.walk) return;
      const part::Camera c = i.owner->camera();
      const double before = i.distance;
      i.distance = std::clamp(before * double(factor), double(i.radius) * 0.02, double(i.radius) * 200.0);
      const double mm = (before - i.distance) / c.pixelsPerUnit, ox = double(px) - i.width / 2.0, oy = i.height / 2.0 - double(py);
      for (int k = 0; k < 3; ++k) i.target[size_t(k)] += float((ox * c.right[k] + oy * c.up[k]) * mm);
      i.autoFramed = false;
      i.updateCamera();
      return;
    }
    // The world point under (px, py) stays there.
    const double ox = double(px) - i.width / 2.0, oy = i.height / 2.0 - double(py);
    i.framed.reset();
    const double wx = i.cx + ox * i.mmPerPx, wy = i.cy + oy * i.mmPerPx;
    i.mmPerPx = std::clamp(i.mmPerPx * double(factor), 1e-6, 1e7);
    i.cx = wx - ox * i.mmPerPx;
    i.cy = wy - oy * i.mmPerPx;
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::setView2D(double cx, double cy, double mmPerPixel) {
  if (!std::isfinite(cx) || !std::isfinite(cy) || !(mmPerPixel > 0) || !std::isfinite(mmPerPixel)) {
    throw Error(ErrorKind::InvalidArgument, "bad 2D view");
  }
  post([cx, cy, mmPerPixel](Impl& i) {
    i.framed.reset();
    i.cx = cx;
    i.cy = cy;
    i.mmPerPx = mmPerPixel;
    if (i.mode2d) i.updateCamera();
  });
  requestFrame();
}

void Viewport::frameAside(bool on) {
  post([on](Impl& i) {
    if (on) {
      if (!i.aside) i.aside = {i.cx, i.cy, i.mmPerPx};
      i.framed = i.fitAll2d();
      return;
    }
    i.framed.reset();
    if (!i.aside) return;
    std::tie(i.cx, i.cy, i.mmPerPx) = std::tuple((*i.aside)[0], (*i.aside)[1], (*i.aside)[2]);
    i.aside.reset();
    i.updateCamera();
  });
  requestFrame();
}

View2D Viewport::view2d() const {
  std::lock_guard lock(viewMutex_);
  return view_;
}

void Viewport::publishView(Impl& i) {
  View2D v;
  v.cx = i.cx;
  v.cy = i.cy;
  v.mmPerPixel = i.mmPerPx;
  v.width = i.width;
  v.height = i.height;
  v.gridMinor = i.gridMinor;
  v.active = i.mode2d;
  {
    std::lock_guard lock(viewMutex_);
    v.seq = view_.seq + 1;
    view_ = v;
  }
  if (v.active && viewListener_) viewListener_(v);
}

void Viewport::publishCamera(Impl& i, const double (&eye)[3], double yaw, double pitch, double fov) {
  part::Camera c;
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const double fwd[3] = {cp * cy, cp * sy, sp}, right[3] = {sy, -cy, 0}, up[3] = {-sp * cy, -sp * sy, cp};
  for (int k = 0; k < 3; ++k) {
    c.eye[k] = eye[k];
    c.forward[k] = fwd[k];
    c.right[k] = right[k];
    c.up[k] = up[k];
  }
  c.width = i.width;
  c.height = i.height;
  c.pixelsPerUnit = i.height / 2.0 / std::tan(fov * kPi / 360.0);
  std::lock_guard lock(viewMutex_);
  c.seq = camera_.seq + 1;
  camera_ = c;
}

// The 2D view's, square to its plane and `distance` from it.
void Viewport::publishCamera(Impl& i, double distance) {
  part::Camera c;
  const Plane& p = *i.plane;
  const double n[3] = {p.x[1] * p.y[2] - p.x[2] * p.y[1], p.x[2] * p.y[0] - p.x[0] * p.y[2], p.x[0] * p.y[1] - p.x[1] * p.y[0]};
  for (int k = 0; k < 3; ++k) {
    c.eye[k] = p.origin[k] + p.x[k] * i.cx + p.y[k] * i.cy + n[k] * distance;
    c.forward[k] = -n[k];
    c.right[k] = p.x[k];
    c.up[k] = p.y[k];
  }
  c.perspective = false;
  c.pixelsPerUnit = 1 / i.mmPerPx;
  c.width = i.width;
  c.height = i.height;
  std::lock_guard lock(viewMutex_);
  c.seq = camera_.seq + 1;
  camera_ = c;
}

part::Camera Viewport::camera() const {
  std::lock_guard lock(viewMutex_);
  return camera_;
}

void Viewport::setDimmed(bool on) {
  post([on](Impl& i) {
    if (i.dimmed == on) return;
    i.dimmed = on;
    for (auto& [k, it] : i.items) i.applyStyle(it, ItemStyle(it.style));
  });
  requestFrame();
}

void Viewport::lookFrom(double yawDeg, double pitchDeg) {
  if (!std::isfinite(yawDeg) || !std::isfinite(pitchDeg)) throw Error(ErrorKind::InvalidArgument, "angles must be finite");
  post([=](Impl& i) {
    i.yaw = std::fmod(yawDeg, 360.0);
    i.pitch = std::clamp(pitchDeg, -90.0, 90.0);
    if (!i.mode2d && !i.walk) i.fitAll();
  });
  requestFrame();
}

void Viewport::setGrid(bool on) {
  post([on](Impl& i) {
    i.grid = on;
    i.updateGrid();
  });
  requestFrame();
}

void Viewport::setPixelRatio(float ratio) {
  if (!(ratio > 0) || !std::isfinite(ratio) || ratio > 16) throw Error(ErrorKind::InvalidArgument, "bad pixel ratio");
  post([ratio](Impl& i) {
    i.pixelRatio = ratio;
    for (auto& [k, l] : i.lines) i.applyLineStyle(l, l.style);
    for (auto& [k, it] : i.items) i.applyStyle(it, ItemStyle(it.style));
    if (i.mode2d) i.updateCamera();
  });
  requestFrame();
}

void Viewport::setView2DListener(std::function<void(const View2D&)> fn) {
  postAndWait([this, &fn](Impl&) { viewListener_ = std::move(fn); });
}

void Viewport::fitAll() {
  post([](Impl& i) { i.fitAll(); });
  requestFrame();
}

size_t Viewport::itemCount() {
  size_t n = 0;
  postAndWait([&n](Impl& i) { n = i.items.size(); });
  return n;
}

void Viewport::setWalkCamera(double x, double y, double z, double yawDeg, double pitchDeg) {
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(yawDeg) || !std::isfinite(pitchDeg)) {
    throw Error(ErrorKind::InvalidArgument, "walk camera must be finite");
  }
  post([=](Impl& i) {
    i.walk = true;
    i.walkEye = double3{x, y, z};
    i.walkYaw = yawDeg;
    i.walkPitch = std::clamp(pitchDeg, -89.0, 89.0);
    if (!i.mode2d) i.updateCamera();
  });
  requestFrame();
}

void Viewport::endWalk() {
  post([](Impl& i) {
    if (!i.walk) return;
    i.walk = false;
    if (!i.mode2d) i.updateCamera();
  });
  requestFrame();
}

void Viewport::orbit(float yawDeg, float pitchDeg) {
  post([yawDeg, pitchDeg](Impl& i) {
    i.yaw = std::fmod(i.yaw + yawDeg, 360.0);
    i.pitch = std::clamp(i.pitch + pitchDeg, -90.0, 90.0);
    i.autoFramed = false;
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::zoom(float factor) {
  if (!(factor > 0) || !std::isfinite(factor)) throw Error(ErrorKind::InvalidArgument, "zoom factor must be > 0");
  post([factor](Impl& i) {
    i.distance = std::clamp(i.distance * factor, double(i.radius) * 0.2, double(i.radius) * 200.0);
    i.autoFramed = false;
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::resize(uint32_t w, uint32_t h) {
  if (w == 0 || h == 0 || w > 16384 || h > 16384) throw Error(ErrorKind::InvalidArgument, "bad viewport size");
  post([w, h](Impl& i) {
    if (i.width == w && i.height == h) return;
    i.width = w;
    i.height = h;
    i.view->setViewport({0, 0, w, h});
    if (i.offscreen) i.createSwapChain(nullptr, false);
    i.sizeChanged();
  });
  requestFrame();
}

void Viewport::setNativeWindow(void* window, bool cvPixelBuffer, uint32_t w, uint32_t h) {
  postAndWait([window, cvPixelBuffer, w, h](Impl& i) {
    if (w > 0 && h > 0) {
      i.width = w;
      i.height = h;
      i.view->setViewport({0, 0, w, h});
      i.sizeChanged();
    }
    i.createSwapChain(window, cvPixelBuffer);
  });
  requestFrame();
}

void Viewport::requestFrame() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    framePending_ = true;
  }
  cv_.notify_all();
}

void Viewport::flush() {
  postAndWait([](Impl&) {});
}

void Viewport::renderSync() {
  postAndWait([this](Impl& i) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      framePending_ = false;
    }
    land(i);
    if (!i.swapChain) throw Error(ErrorKind::Render, "no frame could be rendered (no surface?)");
    for (int attempt = 0; !i.submit(); ++attempt) {
      if (attempt == 4) throw Error(ErrorKind::Render, "no frame could be rendered");
      i.engine->flushAndWait();  // the GPU is behind
    }
    land(i);
  });
}

std::vector<uint8_t> Viewport::picture(uint32_t* w, uint32_t* h) {
  std::vector<uint8_t> out;
  postAndWait([&](Impl& i) {
    land(i);
    SwapChain* const shown = i.swapChain;
    const bool offscreen = i.offscreen;
    i.swapChain = i.engine->createSwapChain(i.width, i.height, SwapChain::CONFIG_READABLE);
    i.offscreen = true;
    const auto restore = [&] {
      i.engine->flushAndWait();
      i.engine->destroy(i.swapChain);
      i.swapChain = shown, i.offscreen = offscreen;
      i.engine->flushAndWait();
    };
    try {
      for (int attempt = 0; !i.submit(); ++attempt) {
        if (attempt == 4) throw Error(ErrorKind::Render, "no frame could be rendered");
        i.engine->flushAndWait();
      }
      std::unique_ptr<Frame> f;
      for (int k = 0; k < 100 && !f; ++k) {
        i.engine->flushAndWait();
        f = i.finished();
      }
      if (!f) throw Error(ErrorKind::Render, "the frame did not complete");
      topRowFirst(i, *f);
      out = std::move(f->pixels);
      *w = f->width, *h = f->height;
    } catch (...) {
      restore();
      throw;
    }
    restore();
  });
  for (size_t k = 3; k < out.size(); k += 4) out[k] = 255;
  requestFrame();
  return out;
}

void Viewport::topRowFirst(Impl& i, Frame& f) {
  if (!i.readbackBottomUp) return;
  const size_t row = size_t(f.width) * 4;
  for (uint32_t y = 0; y < f.height / 2; ++y) {
    std::swap_ranges(f.pixels.data() + row * y, f.pixels.data() + row * (y + 1), f.pixels.data() + row * (f.height - 1 - y));
  }
}

void Viewport::land(Impl& i) {
  // Waiting for the GPU also lets the backend deliver what was read back.
  for (int k = 0; k < 100 && !i.flying.empty(); ++k) {
    i.engine->flushAndWait();
    while (auto f = i.finished()) publish(i, *f);
  }
  if (!i.flying.empty()) throw Error(ErrorKind::Render, "a frame did not complete");
}

void Viewport::publish(Impl& i, Frame& f) {
  if (!f.pixels.empty()) {
    topRowFirst(i, f);
    std::lock_guard<std::mutex> lock(frameMutex_);
    front_.swap(f.pixels);
    frontW_ = f.width;
    frontH_ = f.height;
  }
  i.spare = std::move(f.pixels);
  const uint64_t n = ++frames_;
  if (onFrame_) onFrame_(n);
}

bool Viewport::copyRgba(uint8_t* dst, size_t dstSize, uint32_t* w, uint32_t* h) {
  std::lock_guard<std::mutex> lock(frameMutex_);
  if (front_.empty()) return false;
  if (dstSize < front_.size()) throw Error(ErrorKind::InvalidArgument, "destination buffer too small");
  std::memcpy(dst, front_.data(), front_.size());
  if (w) *w = frontW_;
  if (h) *h = frontH_;
  return true;
}

void Viewport::frameSize(uint32_t* w, uint32_t* h) {
  std::lock_guard<std::mutex> lock(frameMutex_);
  *w = front_.empty() ? 0 : frontW_;
  *h = front_.empty() ? 0 : frontH_;
}

void Viewport::threadMain(ViewportDesc desc, std::promise<void>* ready) {
  onFrame_ = desc.onFrame;
  auto impl = std::make_unique<Impl>();
  Impl& i = *impl;
  i.owner = this;
  try {
    i.width = std::max(1u, desc.width);
    i.height = std::max(1u, desc.height);
    Engine::Backend wanted = toFilament(desc.backend);
    if (desc.backend == Backend::Default) wanted = debugBackend(wanted);
    if (wanted == Engine::Backend::VULKAN && !probeVulkan().usable) {
      // Filament would abort the process; fail softly so the app can say why.
      throw Error(ErrorKind::Render, "3D viewport unavailable: " + probeVulkan().detail);
    }
    if (wanted == Engine::Backend::VULKAN) logInfo("Vulkan device: %s", probeVulkan().detail.c_str());
#if defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR
    // Filament's Metal backend makes the iOS Simulator's Metal host (SimMetalHost) exit, which
    // then aborts the app at Flutter's next frame (KNOWN_GAPS G25). Devices are unaffected.
    // AIOCAD_SIMULATOR_METAL=1 tries anyway.
    if (const char* v = std::getenv("AIOCAD_SIMULATOR_METAL"); !v || std::strcmp(v, "1") != 0) {
      throw Error(ErrorKind::Render, "3D viewport unavailable in the iOS Simulator (Metal host crashes)");
    }
#endif
    i.engine = Engine::Builder().backend(wanted).build();
    if (!i.engine) throw Error(ErrorKind::Render, "could not create a Filament engine");
    backend_ = fromFilament(i.engine->getBackend());
    i.readbackBottomUp = i.engine->getBackend() == Engine::Backend::OPENGL;

    i.renderer = i.engine->createRenderer();
    Renderer::ClearOptions clear;
    clear.clearColor = {0.92, 0.93, 0.95, 1.0};
    clear.clear = true;
    clear.discard = true;
    i.renderer->setClearOptions(clear);

    i.scene = i.engine->createScene();
    i.view = i.engine->createView();
    i.cameraEntity = utils::EntityManager::get().create();
    i.camera = i.engine->createCamera(i.cameraEntity);
    i.view->setScene(i.scene);
    i.view->setCamera(i.camera);
    i.view->setViewport({0, 0, i.width, i.height});
    i.view->setShadowingEnabled(false);
    // CAD colours must be predictable: linear tone mapping (no filmic shift of the background).
    const bool postProcessing = debugSwitch("debug.aiocad.postprocess");
    const bool colorGrading = debugSwitch("debug.aiocad.colorgrading");
    i.view->setPostProcessingEnabled(postProcessing);
    if (colorGrading) {
      LinearToneMapper linear;
      i.grading = ColorGrading::Builder().toneMapper(&linear).build(*i.engine);
      i.view->setColorGrading(i.grading);
    }
    logInfo("engine: backend %d, feature level %d, post-processing %d, colour grading %d",
            int(i.engine->getBackend()), int(i.engine->getActiveFeatureLevel()), int(postProcessing),
            int(colorGrading));
    i.camera->setExposure(16.0f, 1.0f / 125.0f, 100.0f);

    i.litMat = Material::Builder().package(AIOCAD_MAT_CAD_LIT, AIOCAD_MAT_CAD_LIT_SIZE).build(*i.engine);
    i.edgeMat = Material::Builder().package(AIOCAD_MAT_CAD_EDGE, AIOCAD_MAT_CAD_EDGE_SIZE).build(*i.engine);
    i.lineMat = Material::Builder().package(AIOCAD_MAT_CAD_LINE, AIOCAD_MAT_CAD_LINE_SIZE).build(*i.engine);
    i.fillMat = Material::Builder().package(AIOCAD_MAT_CAD_FILL, AIOCAD_MAT_CAD_FILL_SIZE).build(*i.engine);
    i.edge3Mat = Material::Builder().package(AIOCAD_MAT_CAD_EDGE3, AIOCAD_MAT_CAD_EDGE3_SIZE).build(*i.engine);
    i.tintMat = Material::Builder().package(AIOCAD_MAT_CAD_TINT, AIOCAD_MAT_CAD_TINT_SIZE).build(*i.engine);
    i.imageMat = Material::Builder().package(AIOCAD_MAT_CAD_IMAGE, AIOCAD_MAT_CAD_IMAGE_SIZE).build(*i.engine);
    if (i.engine->getBackend() != Engine::Backend::OPENGL) {
      i.glassMat = Material::Builder().package(AIOCAD_MAT_CAD_GLASS, AIOCAD_MAT_CAD_GLASS_SIZE).build(*i.engine);
    }
    // Drawings far from the origin (site coordinates): batch origins in double precision.
    i.engine->getTransformManager().setAccurateTranslationsEnabled(true);
    if (!i.litMat || !i.edgeMat || !i.lineMat || !i.fillMat || !i.edge3Mat || !i.tintMat || !i.imageMat) throw Error(ErrorKind::Render, "material package rejected (version mismatch?)");
#if defined(__ANDROID__)
    if (!debugSwitch("debug.aiocad.lit")) {
      i.unlitMi = i.edgeMat->createInstance();  // marker: items use the unlit material
      logInfo("part material: unlit (debug.aiocad.lit=0)");
    }
#endif

    i.sun = utils::EntityManager::get().create();
    LightManager::Builder(LightManager::Type::DIRECTIONAL)
        .color({1.0f, 0.98f, 0.95f})
        .intensity(75000.0f)
        .direction({-0.35f, 0.55f, -0.76f})
        .castShadows(false)
        .build(*i.engine, i.sun);
    i.scene->addEntity(i.sun);
    const float3 sh[1] = {float3{1.0f, 1.0f, 1.0f}};
    i.ibl = IndirectLight::Builder().irradiance(1, sh).intensity(11000.0f).build(*i.engine);
    i.scene->setIndirectLight(i.ibl);

    i.windowMode = desc.nativeWindow != nullptr;
    i.createSwapChain(desc.nativeWindow, desc.appleCVPixelBuffer);
    i.updateCamera();
  } catch (...) {
    startupError_ = std::current_exception();
    if (i.engine) Engine::destroy(&i.engine);
    ready->set_value();
    return;
  }
  impl_ = std::move(impl);
  ready->set_value();

  using Ms = std::chrono::milliseconds;
  int refused = 0;  // times in a row that the GPU had no room for a frame
  for (;;) {
    std::deque<std::function<void(Impl&)>> tasks;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      const bool full = i.flying.size() >= Impl::kInFlight || refused > 0;
      const auto something = [&] { return quit_ || !queue_.empty() || (framePending_ && !full); };
      if (i.flying.empty() && refused == 0) {
        cv_.wait(lock, something);
      } else {
        cv_.wait_for(lock, Ms(1), something);  // then see whether the GPU is done
      }
      if (quit_) break;
      tasks.swap(queue_);
    }
    for (auto& t : tasks) {
      // Tasks posted with postAndWait carry their own error channel; others must not throw.
      try {
        t(i);
      } catch (...) {
      }
    }
    // Rendering errors are reported via renderSync(); async frames are best effort.
    try {
      while (auto f = i.finished()) publish(i, *f);
      // Not every backend goes on by itself.
      if (!i.flying.empty() && std::chrono::steady_clock::now() - i.flying.front()->since > Ms(250)) land(i);
      bool draw = false;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        draw = framePending_ && queue_.empty() && i.flying.size() < Impl::kInFlight;
        if (draw) framePending_ = false;
      }
      if (draw && !i.submit()) {
        if (!i.swapChain || ++refused > 100) {
          refused = 0;  // no surface: there is nothing to draw on
        } else {
          if (i.flying.empty()) i.engine->flushAndWait();
          std::lock_guard<std::mutex> lock(mutex_);
          framePending_ = true;
        }
      } else if (draw) {
        refused = 0;
      }
    } catch (...) {
    }
  }

  // Teardown on the render thread. What is still being read back must arrive before its buffers go.
  onFrame_ = nullptr;
  try {
    land(i);
  } catch (...) {
  }
  i.clearItems();
  i.clearLines();
  for (auto& g : i.gridLines) i.destroyLines(g);
  Engine* e = i.engine;
  if (i.swapChain) e->destroy(i.swapChain);
  if (i.unlitMi) e->destroy(i.unlitMi);
  e->destroy(i.litMat);
  e->destroy(i.edgeMat);
  e->destroy(i.lineMat);
  e->destroy(i.edge3Mat);
  e->destroy(i.tintMat);
  e->destroy(i.fillMat);
  for (auto& [name, t] : i.pixels) e->destroy(t);
  e->destroy(i.imageMat);
  if (i.glassMat) e->destroy(i.glassMat);
  e->destroy(i.ibl);
  if (i.grading) e->destroy(i.grading);
  e->destroy(i.sun);
  utils::EntityManager::get().destroy(i.sun);
  e->destroyCameraComponent(i.cameraEntity);
  utils::EntityManager::get().destroy(i.cameraEntity);
  e->destroy(i.view);
  e->destroy(i.scene);
  e->destroy(i.renderer);
  Engine::destroy(&e);
  impl_.reset();
}

}  // namespace aiocad::render
