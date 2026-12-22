// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI implementation (ADR-002). Every function catches all exceptions and converts them.
#include "aiocad_core.h"

#include <cmath>
#include <exception>
#include <memory>
#include <new>
#include <string>

#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>

#include "error.h"
#include "geom/mesh.h"

#if AIOCAD_WITH_RENDER
#include "render/viewport.h"
#endif

using aiocad::Error;
using aiocad::ErrorKind;

namespace {

thread_local std::string tlsError;

int32_t fail(int32_t s, const std::string& msg) {
  tlsError = msg;
  return s;
}

int32_t toStatus(ErrorKind k) {
  switch (k) {
    case ErrorKind::InvalidArgument: return AC_ERR_INVALID_ARGUMENT;
    case ErrorKind::Geometry: return AC_ERR_GEOMETRY;
    case ErrorKind::Render: return AC_ERR_RENDER;
    case ErrorKind::Io: return AC_ERR_IO;
    case ErrorKind::Internal: break;
  }
  return AC_ERR_INTERNAL;
}

template <typename F>
int32_t guarded(F&& f) {
  try {
    f();
    return AC_OK;
  } catch (const Error& e) {
    return fail(toStatus(e.kind()), e.what());
  } catch (const Standard_Failure& e) {
    return fail(AC_ERR_GEOMETRY, std::string("OCCT: ") + e.GetMessageString());
  } catch (const std::bad_alloc&) {
    return fail(AC_ERR_INTERNAL, "out of memory");
  } catch (const std::exception& e) {
    return fail(AC_ERR_INTERNAL, e.what());
  } catch (...) {
    return fail(AC_ERR_INTERNAL, "unknown error");
  }
}

}  // namespace

#if AIOCAD_WITH_RENDER
struct ac_viewport {
  std::unique_ptr<aiocad::render::Viewport> impl;
};
#endif

extern "C" {

const char* ac_last_error(void) { return tlsError.c_str(); }

const char* ac_version(void) { return AIOCAD_VERSION; }

const char* ac_occt_version(void) { return OCC_VERSION_COMPLETE; }

const char* ac_renderer_version(void) {
#if AIOCAD_WITH_RENDER
  return aiocad::render::filamentVersion();
#else
  return "none";
#endif
}

int32_t ac_box_volume(double w, double h, double d, double* out_volume) {
  if (!out_volume) return fail(AC_ERR_INVALID_ARGUMENT, "out_volume is null");
  return guarded([&] { *out_volume = aiocad::geom::volume(aiocad::geom::makeBox(w, h, d)); });
}

int32_t ac_box_mesh_stats(double w, double h, double d, int32_t* out_triangles, int32_t* out_edge_segments) {
  if (!out_triangles || !out_edge_segments) return fail(AC_ERR_INVALID_ARGUMENT, "null output pointer");
  return guarded([&] {
    const aiocad::geom::Mesh m = aiocad::geom::meshShape(aiocad::geom::makeBox(w, h, d));
    *out_triangles = static_cast<int32_t>(m.triangleCount());
    *out_edge_segments = static_cast<int32_t>(m.edgeSegmentCount());
  });
}

#if AIOCAD_WITH_RENDER

int32_t ac_viewport_create(const ac_viewport_desc* desc, ac_viewport** out) {
  if (!desc || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    aiocad::render::ViewportDesc d;
    switch (desc->backend) {
      case AC_BACKEND_OPENGL: d.backend = aiocad::render::Backend::OpenGL; break;
      case AC_BACKEND_VULKAN: d.backend = aiocad::render::Backend::Vulkan; break;
      case AC_BACKEND_METAL: d.backend = aiocad::render::Backend::Metal; break;
      default: d.backend = aiocad::render::Backend::Default; break;
    }
    d.nativeWindow = desc->native_window;
    d.appleCVPixelBuffer = (desc->swapchain_flags & AC_SWAPCHAIN_APPLE_CVPIXELBUFFER) != 0;
    if (desc->width == 0 || desc->height == 0 || desc->width > 16384 || desc->height > 16384) {
      throw Error(ErrorKind::InvalidArgument, "bad viewport size");
    }
    d.width = desc->width;
    d.height = desc->height;
    if (desc->on_frame) {
      ac_frame_callback cb = desc->on_frame;
      void* user = desc->user_data;
      d.onFrame = [cb, user](uint64_t n) { cb(user, n); };
    }
    auto vp = std::make_unique<ac_viewport>();
    vp->impl = std::make_unique<aiocad::render::Viewport>(d);
    vp->impl->setMesh(aiocad::geom::meshShape(aiocad::geom::makeBox(40, 30, 20)));
    *out = vp.release();
  });
}

void ac_viewport_destroy(ac_viewport* vp) {
  try {
    delete vp;
  } catch (...) {
  }
}

int32_t ac_viewport_backend(const ac_viewport* vp) {
  if (!vp) return AC_BACKEND_DEFAULT;
  switch (vp->impl->backend()) {
    case aiocad::render::Backend::OpenGL: return AC_BACKEND_OPENGL;
    case aiocad::render::Backend::Vulkan: return AC_BACKEND_VULKAN;
    case aiocad::render::Backend::Metal: return AC_BACKEND_METAL;
    default: return AC_BACKEND_DEFAULT;
  }
}

int32_t ac_viewport_set_native_window(ac_viewport* vp, void* native_window, uint64_t swapchain_flags,
                                      uint32_t width, uint32_t height) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] {
    vp->impl->setNativeWindow(native_window, (swapchain_flags & AC_SWAPCHAIN_APPLE_CVPIXELBUFFER) != 0, width,
                              height);
  });
}

int32_t ac_viewport_resize(ac_viewport* vp, uint32_t width, uint32_t height) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->resize(width, height); });
}

int32_t ac_viewport_set_box(ac_viewport* vp, double w, double h, double d) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setMesh(aiocad::geom::meshShape(aiocad::geom::makeBox(w, h, d))); });
}

int32_t ac_viewport_orbit(ac_viewport* vp, float yaw_deg, float pitch_deg) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!std::isfinite(yaw_deg) || !std::isfinite(pitch_deg)) return fail(AC_ERR_INVALID_ARGUMENT, "non-finite angle");
  return guarded([&] { vp->impl->orbit(yaw_deg, pitch_deg); });
}

int32_t ac_viewport_zoom(ac_viewport* vp, float factor) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->zoom(factor); });
}

int32_t ac_viewport_request_frame(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->requestFrame(); });
}

int32_t ac_viewport_render_sync(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->renderSync(); });
}

uint64_t ac_viewport_frame_count(const ac_viewport* vp) { return vp ? vp->impl->frameCount() : 0; }

int32_t ac_viewport_frame_size(ac_viewport* vp, uint32_t* out_w, uint32_t* out_h) {
  if (!vp || !out_w || !out_h) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  vp->impl->frameSize(out_w, out_h);
  return AC_OK;
}

int32_t ac_viewport_copy_rgba(ac_viewport* vp, uint8_t* dst, size_t dst_size, uint32_t* out_w, uint32_t* out_h) {
  if (!vp || !dst) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  int32_t rc = AC_OK;
  rc = guarded([&] {
    if (!vp->impl->copyRgba(dst, dst_size, out_w, out_h)) throw Error(ErrorKind::Render, "no frame yet");
  });
  return rc;
}

#else  // !AIOCAD_WITH_RENDER

int32_t ac_viewport_create(const ac_viewport_desc*, ac_viewport** out) {
  if (out) *out = nullptr;
  return fail(AC_ERR_RENDER, "built without rendering");
}
void ac_viewport_destroy(ac_viewport*) {}
int32_t ac_viewport_backend(const ac_viewport*) { return AC_BACKEND_DEFAULT; }
int32_t ac_viewport_set_native_window(ac_viewport*, void*, uint64_t, uint32_t, uint32_t) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_resize(ac_viewport*, uint32_t, uint32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_box(ac_viewport*, double, double, double) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_orbit(ac_viewport*, float, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_zoom(ac_viewport*, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_request_frame(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_render_sync(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
uint64_t ac_viewport_frame_count(const ac_viewport*) { return 0; }
int32_t ac_viewport_frame_size(ac_viewport*, uint32_t*, uint32_t*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_copy_rgba(ac_viewport*, uint8_t*, size_t, uint32_t*, uint32_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}

#endif

}  // extern "C"
