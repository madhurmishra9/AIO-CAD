// SPDX-License-Identifier: GPL-3.0-or-later
// Filament-backed viewport (ADR-006). All Filament calls happen on the viewport's own render
// thread; public methods are thread-safe and post work to that thread.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "geom/mesh.h"

namespace aiocad::render {

enum class Backend { Default, OpenGL, Vulkan, Metal };

// How one item is drawn. Colours are sRGB 0..1 (as shown in the UI); the viewport converts.
struct ItemStyle {
  float rgb[3] = {0.357f, 0.498f, 0.710f};
  bool visible = true;
  bool operator==(const ItemStyle&) const = default;
};

struct ViewportDesc {
  Backend backend = Backend::Default;
  void* nativeWindow = nullptr;  // nullptr => offscreen with CPU readback
  bool appleCVPixelBuffer = false;
  uint32_t width = 640;
  uint32_t height = 480;
  std::function<void(uint64_t frame)> onFrame;  // called on the render thread
};

class Viewport {
 public:
  explicit Viewport(const ViewportDesc& desc);  // throws aiocad::Error
  ~Viewport();
  Viewport(const Viewport&) = delete;
  Viewport& operator=(const Viewport&) = delete;

  Backend backend() const { return backend_; }

  // Replaces the scene with one mesh and frames it (M0 test scene).
  void setMesh(geom::Mesh mesh);

  // Scene items, keyed by the caller (document entity ids). Edges are drawn with every item.
  void setItem(uint64_t key, geom::Mesh mesh, const ItemStyle& style);
  void setItemStyle(uint64_t key, const ItemStyle& style);
  void removeItem(uint64_t key);
  void clearItems();
  // Frames all visible items (all items if none is visible).
  void fitAll();
  size_t itemCount();  // blocking (tests, diagnostics)
  void orbit(float yawDeg, float pitchDeg);
  void zoom(float factor);
  void resize(uint32_t w, uint32_t h);
  void setNativeWindow(void* window, bool appleCVPixelBuffer, uint32_t w, uint32_t h);  // blocking
  void requestFrame();
  void renderSync();  // blocking: renders one frame and waits until it is available

  uint64_t frameCount() const { return frames_.load(); }
  // Offscreen mode: copies the latest frame (RGBA8, top row first). Returns false if none yet.
  bool copyRgba(uint8_t* dst, size_t dstSize, uint32_t* w, uint32_t* h);
  void frameSize(uint32_t* w, uint32_t* h);

 private:
  struct Impl;  // Filament objects; touched only on the render thread

  void post(std::function<void(Impl&)> task);
  void postAndWait(std::function<void(Impl&)> task);
  void threadMain(ViewportDesc desc, std::promise<void>* ready);
  void publish(Impl& i);  // render thread only

  std::function<void(uint64_t)> onFrame_;

  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void(Impl&)>> queue_;
  bool quit_ = false;
  bool framePending_ = false;
  std::exception_ptr startupError_;

  Backend backend_ = Backend::Default;
  std::atomic<uint64_t> frames_{0};

  // Front buffer for offscreen readback, guarded by frameMutex_.
  std::mutex frameMutex_;
  std::vector<uint8_t> front_;
  uint32_t frontW_ = 0, frontH_ = 0;

  std::unique_ptr<Impl> impl_;
};

const char* filamentVersion();

}  // namespace aiocad::render
