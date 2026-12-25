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
#include <optional>
#include <mutex>
#include <thread>
#include <vector>

#include "draw2d/drawing.h"
#include "geom/mesh.h"
#include "media/picture.h"
#include "part/camera.h"

namespace aiocad::render {

enum class Backend { Default, OpenGL, Vulkan, Metal };

// How one item is drawn. Colours are sRGB 0..1 (as shown in the UI); the viewport converts.
struct ItemStyle {
  float rgb[3] = {0.357f, 0.498f, 0.710f};
  // Below 1: translucent (the plan preview's glass). On the GLES backend, where blending renders
  // wrongly on the emulator (KNOWN_GAPS G16), it is drawn opaque, paler.
  float alpha = 1.0f;
  bool visible = true;
  float edgeRgb[3] = {0.24f, 0.29f, 0.35f};
  float edgeWidthPx = 1.3f;  // logical pixels; 0: no edges
  // A plain colour over what is there (highlights, sketch areas): unlit, in front of faces in the
  // same place, not counted when framing the scene.
  bool overlay = false;
  bool operator==(const ItemStyle&) const = default;
};

// How one batch of 2D lines is drawn (ADR-007).
struct LineStyle {
  float rgba[4] = {0, 0, 0, 1};  // sRGB, straight alpha. Pure white shows as the foreground colour.
  float widthPx = 1;             // logical pixels; the viewport multiplies by the pixel ratio
  float widthMm = 0;             // > 0: this wide in the world instead, but never too thin to see
  float pattern[6] = {};         // world mm: dash > 0, gap < 0, dot 0
  int patternCount = 0;          // 0: continuous
  float minRepeatPx = 0;         // logical pixels: finer patterns are drawn coarser, to this at least
  bool visible = true;
  uint8_t priority = 4;  // draw order, 0 first .. 7 last (highlights under lines: 3)
  bool operator==(const LineStyle&) const = default;
};

// How one batch of 2D fills is drawn (solid hatches, wall poché).
struct FillStyle {
  float rgba[4] = {0, 0, 0, 1};  // sRGB, straight alpha. Pure white shows as the foreground colour.
  bool visible = true;
  uint8_t priority = 2;  // under highlights (3) and lines (4)
  bool operator==(const FillStyle&) const = default;
};

// Part of a picture, as triangles: x, y (mm from the origin) and its place in the picture, from the
// left and from the top (0-1), for each corner.
struct PictureMesh {
  geom2d::Vec2 origin;
  std::vector<float> corners;
  std::vector<uint32_t> indices;
  geom2d::Box2 bounds;  // world
};
struct PictureStyle {
  float opacity = 1;
  bool visible = true;
  uint16_t order = 0;  // among pictures: later ones cover earlier ones
  bool operator==(const PictureStyle&) const = default;
};

// The plan view (Draft mode): world point (cx, cy) at the centre of the frame.
struct View2D {
  double cx = 0, cy = 0;
  double mmPerPixel = 1;      // world mm per device pixel
  uint32_t width = 0, height = 0;  // device pixels
  double gridMinor = 10;      // grid spacing in mm (minor lines; major lines every 10)
  bool active = false;        // the viewport is in 2D mode
  uint32_t seq = 0;           // incremented on every change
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
  // 2D drawing lines, keyed by the caller. clearItems() removes them too.
  void setLines(uint64_t key, draw2d::LineMesh mesh, const LineStyle& style);
  void setLineStyle(uint64_t key, const LineStyle& style);
  void removeLines(uint64_t key);
  // 2D fills, keyed separately from lines.
  void setFills(uint64_t key, draw2d::FillMesh mesh, const FillStyle& style);
  void setFillStyle(uint64_t key, const FillStyle& style);
  void removeFills(uint64_t key);
  // Pictures lie under the fills and lines. Their pixels are given once, by name, with the colours
  // multiplied by alpha (in linear light); clearItems() leaves those.
  void setPixels(const std::string& name, media::Pixels pixels);
  void removePixels(const std::string& name);  // after the pictures that show them
  void setPicture(uint64_t key, PictureMesh mesh, const std::string& pixels, const PictureStyle& style);
  void setPictureStyle(uint64_t key, const PictureStyle& style);
  void removePicture(uint64_t key);

  // Where the 2D view's sheet lies in space, for sketches: origin, X and Y (unit, square to each
  // other). Solids then show behind the drawing, faded, and camera() is square to the sheet. None:
  // solids don't show in the 2D view.
  struct Plane {
    double origin[3] = {0, 0, 0}, x[3] = {1, 0, 0}, y[3] = {0, 1, 0};
    bool operator==(const Plane&) const = default;
  };
  void setPlane(std::optional<Plane> plane);

  // 2D mode: an orthographic plan view with a grid, panned and zoomed in pixels. 3D mode is the
  // orbit camera. Both show the same scene.
  void setMode2D(bool on);
  void pan(float dxPx, float dyPx);  // moves the drawing with the pointer; in 3D, what is orbited about
  void zoomAt(float factor, float px, float py);  // mm per pixel × factor, keeping (px, py) still
  void setView2D(double cx, double cy, double mmPerPixel);
  // On: remembers the 2D view and frames what is shown, or frames again. Off: back to that view.
  void frameAside(bool on);
  View2D view2d() const;  // as of the last camera change
  void setGrid(bool on);
  void setPixelRatio(float ratio);  // device pixels per logical pixel (line widths)
  // Called on the render thread after every 2D camera change (DocumentView regenerates curves).
  void setView2DListener(std::function<void(const View2D&)> fn);

  void orbit(float yawDeg, float pitchDeg);
  // Looks from this direction (degrees; yaw from +X anticlockwise, pitch up) and frames the scene.
  void lookFrom(double yawDeg, double pitchDeg);
  part::Camera camera() const;  // of the 3D view, or of a 2D view with a plane; as of its last change
  void setDimmed(bool on);      // solids are out of date: they fade
  // First-person camera (the plan's walk mode): the eye in mm, yaw from +X anticlockwise, pitch
  // up from level, degrees. Orbiting and fitting don't move it; endWalk returns to the orbit.
  void setWalkCamera(double x, double y, double z, double yawDeg, double pitchDeg);
  void endWalk();
  void zoom(float factor);
  void resize(uint32_t w, uint32_t h);
  void setNativeWindow(void* window, bool appleCVPixelBuffer, uint32_t w, uint32_t h);  // blocking
  void requestFrame();
  void flush();  // blocking: runs the tasks posted so far
  void renderSync();  // blocking: renders one frame and waits until it is available

  // Blocking: the view as it is now, on a surface of its own, so also where frames go straight to a window.
  // RGBA8, top row first, opaque.
  std::vector<uint8_t> picture(uint32_t* w, uint32_t* h);

  uint64_t frameCount() const { return frames_.load(); }
  // Offscreen mode: copies the latest frame (RGBA8, top row first). Returns false if none yet.
  bool copyRgba(uint8_t* dst, size_t dstSize, uint32_t* w, uint32_t* h);
  void frameSize(uint32_t* w, uint32_t* h);

 private:
  struct Impl;  // Filament objects; touched only on the render thread
  struct Frame;

  void post(std::function<void(Impl&)> task);
  void postAndWait(std::function<void(Impl&)> task);
  void threadMain(ViewportDesc desc, std::promise<void>* ready);
  void publish(Impl& i, Frame& f);  // render thread only
  void topRowFirst(Impl& i, Frame& f);
  void land(Impl& i);               // waits until the GPU is done with all frames, and publishes them
  void publishView(Impl& i);  // render thread only
  void publishCamera(Impl& i, const double (&eye)[3], double yaw, double pitch, double fov);
  void publishCamera(Impl& i, double distance);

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

  mutable std::mutex viewMutex_;
  View2D view_;
  part::Camera camera_;
  std::function<void(const View2D&)> viewListener_;  // render thread

  std::unique_ptr<Impl> impl_;
};

const char* filamentVersion();

}  // namespace aiocad::render
