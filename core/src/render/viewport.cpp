// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/viewport.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <future>
#include <vector>

#if defined(__ANDROID__)
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <sys/system_properties.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#endif

#include <filament/Camera.h>
#include <filament/ColorGrading.h>
#include <filament/ToneMapper.h>
#include <filament/Engine.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/SwapChain.h>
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
#include "aiocad_materials.h"  // generated: embedded .filamat packages

namespace aiocad::render {

using namespace filament;
using filament::math::float3;
using filament::math::short4;
using filament::math::double3;

namespace {

constexpr double kPi = 3.14159265358979323846;

#if defined(__ANDROID__)
// Android default backend (ADR-006): Vulkan when the device has a Vulkan 1.1 driver, which
// Filament requires; GLES otherwise. Probed with the loader directly, because Filament aborts
// rather than failing softly when Vulkan is unusable. Result cached for the process.
bool androidVulkanUsable() {
  static const bool usable = [] {
    void* lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
    bool ok = false;
    auto getProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    auto version = getProc ? reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
                                 getProc(nullptr, "vkEnumerateInstanceVersion"))
                           : nullptr;
    auto create = getProc ? reinterpret_cast<PFN_vkCreateInstance>(getProc(nullptr, "vkCreateInstance")) : nullptr;
    uint32_t instanceVersion = 0;
    if (version && create && version(&instanceVersion) == VK_SUCCESS && instanceVersion >= VK_API_VERSION_1_1) {
      VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
      app.apiVersion = VK_API_VERSION_1_1;
      VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
      info.pApplicationInfo = &app;
      VkInstance instance = VK_NULL_HANDLE;
      if (create(&info, nullptr, &instance) == VK_SUCCESS) {
        auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
            getProc(instance, "vkEnumeratePhysicalDevices"));
        auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
            getProc(instance, "vkGetPhysicalDeviceProperties"));
        auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(getProc(instance, "vkDestroyInstance"));
        uint32_t n = 0;
        if (enumerate && props && enumerate(instance, &n, nullptr) == VK_SUCCESS && n > 0) {
          std::vector<VkPhysicalDevice> devices(n);
          const VkResult listed = enumerate(instance, &n, devices.data());
          if (listed == VK_SUCCESS || listed == VK_INCOMPLETE) {
            for (uint32_t k = 0; k < n && !ok; ++k) {
              VkPhysicalDeviceProperties p{};
              props(devices[k], &p);
              ok = p.apiVersion >= VK_API_VERSION_1_1;
            }
          }
        }
        if (destroy) destroy(instance, nullptr);
      }
    }
    dlclose(lib);
    return ok;
  }();
  return usable;
}
#endif

Engine::Backend toFilament(Backend b) {
  switch (b) {
    case Backend::OpenGL: return Engine::Backend::OPENGL;
    case Backend::Vulkan: return Engine::Backend::VULKAN;
    case Backend::Metal: return Engine::Backend::METAL;
    case Backend::Default: break;
  }
#if defined(__ANDROID__)
  return androidVulkanUsable() ? Engine::Backend::VULKAN : Engine::Backend::OPENGL;
#elif defined(__APPLE__)
  return Engine::Backend::METAL;
#else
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

template <typename T>
void freeVector(void*, size_t, void* user) {
  delete static_cast<std::vector<T>*>(user);
}

}  // namespace

const char* filamentVersion() { return AIOCAD_FILAMENT_VERSION; }

// ----------------------------------------------------------------------------- Impl

struct Viewport::Impl {
  Engine* engine = nullptr;
  Renderer* renderer = nullptr;
  Scene* scene = nullptr;
  View* view = nullptr;
  Camera* camera = nullptr;
  SwapChain* swapChain = nullptr;
  Material* litMat = nullptr;
  Material* edgeMat = nullptr;
  MaterialInstance* litMi = nullptr;
  MaterialInstance* edgeMi = nullptr;
  MaterialInstance* unlitMi = nullptr;  // diagnostics: part drawn unlit (debug.aiocad.lit=0)
  IndirectLight* ibl = nullptr;
  ColorGrading* grading = nullptr;
  utils::Entity cameraEntity, sun, part, edges;
  VertexBuffer* partVb = nullptr;
  IndexBuffer* partIb = nullptr;
  VertexBuffer* edgeVb = nullptr;
  IndexBuffer* edgeIb = nullptr;

  bool offscreen = true;
  bool windowMode = false;  // created with a native window: detaching leaves no swapchain (no readback)
  uint32_t width = 1, height = 1;

  // Orbit camera (Z up).
  float3 target{0, 0, 0};
  float radius = 1.f;
  double yaw = -55.0, pitch = 28.0, distance = 3.0;

  std::vector<uint8_t> readback;
  // OpenGL returns the bottom row first; Vulkan (verified headless on lavapipe) returns the top
  // row first. Metal/Windows readback paths must be verified when they are enabled (M1).
  bool readbackBottomUp = false;
  bool readbackDone = false;
  // Window swapchains: the first frames read back the centre pixel and log it, so a device or
  // emulator log shows whether the engine drew into the window (as opposed to the compositor
  // not showing it).
  int probeFrames = 0;
  uint8_t probe[4] = {0, 0, 0, 0};
  bool probeDone = false;

  void createSwapChain(void* window, bool cvPixelBuffer) {
    if (swapChain) {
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

  void updateCamera() {
    const double y = yaw * kPi / 180.0, p = pitch * kPi / 180.0;
    const double3 dir{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
    const double3 t{target.x, target.y, target.z};
    const double3 eye = t + dir * distance;
    camera->lookAt(eye, t, double3{0, 0, 1});
    const double aspect = double(width) / double(std::max(1u, height));
    const double nearP = std::max(0.01, distance - radius * 4.0);
    camera->setProjection(35.0, aspect, nearP, distance + radius * 4.0, Camera::Fov::VERTICAL);
  }
  void destroyMesh() {
    auto& em = utils::EntityManager::get();
    if (!part.isNull()) {
      scene->remove(part);
      engine->destroy(part);
      em.destroy(part);
      part = {};
    }
    if (!edges.isNull()) {
      scene->remove(edges);
      engine->destroy(edges);
      em.destroy(edges);
      edges = {};
    }
    if (partVb) engine->destroy(partVb), partVb = nullptr;
    if (partIb) engine->destroy(partIb), partIb = nullptr;
    if (edgeVb) engine->destroy(edgeVb), edgeVb = nullptr;
    if (edgeIb) engine->destroy(edgeIb), edgeIb = nullptr;
  }

  void setMesh(geom::Mesh&& m) {
    destroyMesh();
    const size_t nv = m.positions.size() / 3;
    if (nv == 0) return;
    auto& em = utils::EntityManager::get();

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

    partVb = VertexBuffer::Builder()
                 .vertexCount(uint32_t(nv))
                 .bufferCount(2)
                 .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3)
                 .attribute(VertexAttribute::TANGENTS, 1, VertexBuffer::AttributeType::SHORT4)
                 .normalized(VertexAttribute::TANGENTS)
                 .build(*engine);
    partVb->setBufferAt(*engine, 0,
                        VertexBuffer::BufferDescriptor(pos->data(), pos->size() * sizeof(float),
                                                       freeVector<float>, pos));
    partVb->setBufferAt(*engine, 1,
                        VertexBuffer::BufferDescriptor(quats->data(), quats->size() * sizeof(short4),
                                                       freeVector<short4>, quats));
    const size_t ni = idx->size();
    partIb = IndexBuffer::Builder().indexCount(uint32_t(ni)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
    partIb->setBuffer(*engine, IndexBuffer::BufferDescriptor(idx->data(), ni * sizeof(uint32_t),
                                                             freeVector<uint32_t>, idx));

    const float3 bmin{m.boundsMin[0], m.boundsMin[1], m.boundsMin[2]};
    const float3 bmax{m.boundsMax[0], m.boundsMax[1], m.boundsMax[2]};
    const Box aabb = Box().set(bmin, bmax);
    part = em.create();
    RenderableManager::Builder(1)
        .boundingBox(aabb)
        .material(0, unlitMi ? unlitMi : litMi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, partVb, partIb, 0, ni)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .build(*engine, part);
    scene->addEntity(part);

    const size_t ne = m.edgePositions.size() / 3;
    if (ne >= 2) {
      auto* epos = new std::vector<float>(std::move(m.edgePositions));
      auto* eidx = new std::vector<uint32_t>(ne);
      for (uint32_t i = 0; i < ne; ++i) (*eidx)[i] = i;
      edgeVb = VertexBuffer::Builder()
                   .vertexCount(uint32_t(ne))
                   .bufferCount(1)
                   .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3)
                   .build(*engine);
      edgeVb->setBufferAt(*engine, 0,
                          VertexBuffer::BufferDescriptor(epos->data(), epos->size() * sizeof(float),
                                                         freeVector<float>, epos));
      edgeIb = IndexBuffer::Builder().indexCount(uint32_t(ne)).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
      edgeIb->setBuffer(*engine, IndexBuffer::BufferDescriptor(eidx->data(), ne * sizeof(uint32_t),
                                                               freeVector<uint32_t>, eidx));
      edges = em.create();
      RenderableManager::Builder(1)
          .boundingBox(aabb)
          .material(0, edgeMi)
          .geometry(0, RenderableManager::PrimitiveType::LINES, edgeVb, edgeIb, 0, ne)
          .culling(false)
          .castShadows(false)
          .receiveShadows(false)
          .build(*engine, edges);
      scene->addEntity(edges);
    }

    // Frame the part.
    target = (bmin + bmax) * 0.5f;
    radius = std::max(1e-3f, length(bmax - bmin) * 0.5f);
    distance = radius / std::sin(35.0 * kPi / 360.0) * 1.15;
    updateCamera();
  }

  static void onReadback(void*, size_t, void* user) { static_cast<Impl*>(user)->readbackDone = true; }
  static void onProbe(void*, size_t, void* user) { static_cast<Impl*>(user)->probeDone = true; }

  // Renders one frame. Returns true if a frame was produced.
  bool renderFrame() {
    if (!swapChain) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (renderer->beginFrame(swapChain)) {
        renderer->render(view);
        if (offscreen) {
          readback.resize(size_t(width) * height * 4);
          readbackDone = false;
          renderer->readPixels(0, 0, width, height,
                               backend::PixelBufferDescriptor(readback.data(), readback.size(),
                                                              backend::PixelDataFormat::RGBA,
                                                              backend::PixelDataType::UBYTE, &onReadback, this));
        }
        const bool probing = !offscreen && probeFrames > 0;
        if (probing) {
          probeDone = false;
          renderer->readPixels(width / 2, height / 2, 1, 1,
                               backend::PixelBufferDescriptor(probe, sizeof(probe), backend::PixelDataFormat::RGBA,
                                                              backend::PixelDataType::UBYTE, &onProbe, this));
        }
        renderer->endFrame();
        if (!offscreen && !probing) {
          // Window mode: wait until the driver has presented (eglSwapBuffers/vkQueuePresent ran), so
          // the image is in the platform's surface when on_frame tells the UI to redraw. Costs a GPU
          // sync per frame; acceptable for on-demand rendering (KNOWN_GAPS G15).
          engine->flushAndWait();
        }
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
        if (offscreen) {
          // Wait for the GPU and deliver the readback callback on this thread.
          for (int i = 0; i < 100 && !readbackDone; ++i) {
            engine->flushAndWait();
            engine->pumpMessageQueues();
          }
          if (!readbackDone) throw Error(ErrorKind::Render, "readPixels did not complete");
        }
        return true;
      }
      // Frame skipped (GPU behind): drain and retry.
      engine->flushAndWait();
    }
    return false;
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
  post([shared](Impl& i) { i.setMesh(std::move(*shared)); });
  requestFrame();
}

void Viewport::orbit(float yawDeg, float pitchDeg) {
  post([yawDeg, pitchDeg](Impl& i) {
    i.yaw = std::fmod(i.yaw + yawDeg, 360.0);
    i.pitch = std::clamp(i.pitch + pitchDeg, -89.0, 89.0);
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::zoom(float factor) {
  if (!(factor > 0) || !std::isfinite(factor)) throw Error(ErrorKind::InvalidArgument, "zoom factor must be > 0");
  post([factor](Impl& i) {
    i.distance = std::clamp(i.distance * factor, double(i.radius) * 0.2, double(i.radius) * 200.0);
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
    i.updateCamera();
  });
  requestFrame();
}

void Viewport::setNativeWindow(void* window, bool cvPixelBuffer, uint32_t w, uint32_t h) {
  postAndWait([window, cvPixelBuffer, w, h](Impl& i) {
    if (w > 0 && h > 0) {
      i.width = w;
      i.height = h;
      i.view->setViewport({0, 0, w, h});
      i.updateCamera();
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

void Viewport::renderSync() {
  postAndWait([this](Impl& i) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      framePending_ = false;
    }
    if (!i.renderFrame()) throw Error(ErrorKind::Render, "no frame could be rendered (no surface?)");
    publish(i);
  });
}

void Viewport::publish(Impl& i) {
  if (i.offscreen) {
    std::lock_guard<std::mutex> lock(frameMutex_);
    const size_t row = size_t(i.width) * 4;
    front_.resize(row * i.height);
    if (i.readbackBottomUp) {
      for (uint32_t y = 0; y < i.height; ++y) {
        std::memcpy(front_.data() + row * y, i.readback.data() + row * (i.height - 1 - y), row);
      }
    } else {
      std::memcpy(front_.data(), i.readback.data(), row * i.height);
    }
    frontW_ = i.width;
    frontH_ = i.height;
  }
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
  try {
    i.width = std::max(1u, desc.width);
    i.height = std::max(1u, desc.height);
    Engine::Backend wanted = toFilament(desc.backend);
    if (desc.backend == Backend::Default) wanted = debugBackend(wanted);
    i.engine = Engine::Builder().backend(wanted).build();
#if !defined(__ANDROID__) && !defined(__APPLE__)
    if (!i.engine && desc.backend == Backend::Default) {
      i.engine = Engine::Builder().backend(Engine::Backend::OPENGL).build();  // no Vulkan driver
    }
#endif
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
    if (!i.litMat || !i.edgeMat) throw Error(ErrorKind::Render, "material package rejected (version mismatch?)");
    i.litMi = i.litMat->createInstance();
    i.litMi->setParameter("baseColor", float3{0.38f, 0.55f, 0.78f});
    i.litMi->setPolygonOffset(1.0f, 1.0f);  // keep faces behind their edges
    i.edgeMi = i.edgeMat->createInstance();
    i.edgeMi->setParameter("color", float3{0.05f, 0.07f, 0.10f});
#if defined(__ANDROID__)
    if (!debugSwitch("debug.aiocad.lit")) {
      i.unlitMi = i.edgeMat->createInstance();
      i.unlitMi->setParameter("color", float3{0.38f, 0.55f, 0.78f});
      i.unlitMi->setPolygonOffset(1.0f, 1.0f);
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

  for (;;) {
    std::deque<std::function<void(Impl&)>> tasks;
    bool frame = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return quit_ || !queue_.empty() || framePending_; });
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
    {
      std::lock_guard<std::mutex> lock(mutex_);
      frame = framePending_ && queue_.empty();
      if (frame) framePending_ = false;
    }
    if (frame) {
      try {
        if (i.renderFrame()) publish(i);
      } catch (...) {
        // Rendering errors are reported via renderSync(); async frames are best effort.
      }
    }
  }

  // Teardown on the render thread.
  i.destroyMesh();
  Engine* e = i.engine;
  if (i.swapChain) e->destroy(i.swapChain);
  e->destroy(i.litMi);
  e->destroy(i.edgeMi);
  if (i.unlitMi) e->destroy(i.unlitMi);
  e->destroy(i.litMat);
  e->destroy(i.edgeMat);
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
