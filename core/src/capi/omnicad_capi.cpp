// C ABI implementation (ADR-002). Every function catches all exceptions and converts them.
#include "omnicad_core.h"

#include <cmath>
#include <exception>
#include <memory>
#include <new>
#include <string>

#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>

#include "error.h"
#include "geom/mesh.h"

#if OMNICAD_WITH_RENDER
#include "render/viewport.h"
#endif

using omnicad::Error;
using omnicad::ErrorKind;

namespace {

thread_local std::string tlsError;

int32_t fail(int32_t s, const std::string& msg) {
  tlsError = msg;
  return s;
}

int32_t toStatus(ErrorKind k) {
  switch (k) {
    case ErrorKind::InvalidArgument: return OC_ERR_INVALID_ARGUMENT;
    case ErrorKind::Geometry: return OC_ERR_GEOMETRY;
    case ErrorKind::Render: return OC_ERR_RENDER;
    case ErrorKind::Io: return OC_ERR_IO;
    case ErrorKind::Internal: break;
  }
  return OC_ERR_INTERNAL;
}

template <typename F>
int32_t guarded(F&& f) {
  try {
    f();
    return OC_OK;
  } catch (const Error& e) {
    return fail(toStatus(e.kind()), e.what());
  } catch (const Standard_Failure& e) {
    return fail(OC_ERR_GEOMETRY, std::string("OCCT: ") + e.GetMessageString());
  } catch (const std::bad_alloc&) {
    return fail(OC_ERR_INTERNAL, "out of memory");
  } catch (const std::exception& e) {
    return fail(OC_ERR_INTERNAL, e.what());
  } catch (...) {
    return fail(OC_ERR_INTERNAL, "unknown error");
  }
}

}  // namespace

#if OMNICAD_WITH_RENDER
struct oc_viewport {
  std::unique_ptr<omnicad::render::Viewport> impl;
};
#endif

extern "C" {

const char* oc_last_error(void) { return tlsError.c_str(); }

const char* oc_version(void) { return OMNICAD_VERSION; }

const char* oc_occt_version(void) { return OCC_VERSION_COMPLETE; }

const char* oc_renderer_version(void) {
#if OMNICAD_WITH_RENDER
  return omnicad::render::filamentVersion();
#else
  return "none";
#endif
}

int32_t oc_box_volume(double w, double h, double d, double* out_volume) {
  if (!out_volume) return fail(OC_ERR_INVALID_ARGUMENT, "out_volume is null");
  return guarded([&] { *out_volume = omnicad::geom::volume(omnicad::geom::makeBox(w, h, d)); });
}

int32_t oc_box_mesh_stats(double w, double h, double d, int32_t* out_triangles, int32_t* out_edge_segments) {
  if (!out_triangles || !out_edge_segments) return fail(OC_ERR_INVALID_ARGUMENT, "null output pointer");
  return guarded([&] {
    const omnicad::geom::Mesh m = omnicad::geom::meshShape(omnicad::geom::makeBox(w, h, d));
    *out_triangles = static_cast<int32_t>(m.triangleCount());
    *out_edge_segments = static_cast<int32_t>(m.edgeSegmentCount());
  });
}

#if OMNICAD_WITH_RENDER

int32_t oc_viewport_create(const oc_viewport_desc* desc, oc_viewport** out) {
  if (!desc || !out) return fail(OC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    omnicad::render::ViewportDesc d;
    switch (desc->backend) {
      case OC_BACKEND_OPENGL: d.backend = omnicad::render::Backend::OpenGL; break;
      case OC_BACKEND_VULKAN: d.backend = omnicad::render::Backend::Vulkan; break;
      case OC_BACKEND_METAL: d.backend = omnicad::render::Backend::Metal; break;
      default: d.backend = omnicad::render::Backend::Default; break;
    }
    d.nativeWindow = desc->native_window;
    d.appleCVPixelBuffer = (desc->swapchain_flags & OC_SWAPCHAIN_APPLE_CVPIXELBUFFER) != 0;
    if (desc->width == 0 || desc->height == 0 || desc->width > 16384 || desc->height > 16384) {
      throw Error(ErrorKind::InvalidArgument, "bad viewport size");
    }
    d.width = desc->width;
    d.height = desc->height;
    if (desc->on_frame) {
      oc_frame_callback cb = desc->on_frame;
      void* user = desc->user_data;
      d.onFrame = [cb, user](uint64_t n) { cb(user, n); };
    }
    auto vp = std::make_unique<oc_viewport>();
    vp->impl = std::make_unique<omnicad::render::Viewport>(d);
    vp->impl->setMesh(omnicad::geom::meshShape(omnicad::geom::makeBox(40, 30, 20)));
    *out = vp.release();
  });
}

void oc_viewport_destroy(oc_viewport* vp) {
  try {
    delete vp;
  } catch (...) {
  }
}

int32_t oc_viewport_backend(const oc_viewport* vp) {
  if (!vp) return OC_BACKEND_DEFAULT;
  switch (vp->impl->backend()) {
    case omnicad::render::Backend::OpenGL: return OC_BACKEND_OPENGL;
    case omnicad::render::Backend::Vulkan: return OC_BACKEND_VULKAN;
    case omnicad::render::Backend::Metal: return OC_BACKEND_METAL;
    default: return OC_BACKEND_DEFAULT;
  }
}

int32_t oc_viewport_set_native_window(oc_viewport* vp, void* native_window, uint64_t swapchain_flags,
                                      uint32_t width, uint32_t height) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] {
    vp->impl->setNativeWindow(native_window, (swapchain_flags & OC_SWAPCHAIN_APPLE_CVPIXELBUFFER) != 0, width,
                              height);
  });
}

int32_t oc_viewport_resize(oc_viewport* vp, uint32_t width, uint32_t height) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->resize(width, height); });
}

int32_t oc_viewport_set_box(oc_viewport* vp, double w, double h, double d) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setMesh(omnicad::geom::meshShape(omnicad::geom::makeBox(w, h, d))); });
}

int32_t oc_viewport_orbit(oc_viewport* vp, float yaw_deg, float pitch_deg) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!std::isfinite(yaw_deg) || !std::isfinite(pitch_deg)) return fail(OC_ERR_INVALID_ARGUMENT, "non-finite angle");
  return guarded([&] { vp->impl->orbit(yaw_deg, pitch_deg); });
}

int32_t oc_viewport_zoom(oc_viewport* vp, float factor) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->zoom(factor); });
}

int32_t oc_viewport_request_frame(oc_viewport* vp) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->requestFrame(); });
}

int32_t oc_viewport_render_sync(oc_viewport* vp) {
  if (!vp) return fail(OC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->renderSync(); });
}

uint64_t oc_viewport_frame_count(const oc_viewport* vp) { return vp ? vp->impl->frameCount() : 0; }

int32_t oc_viewport_frame_size(oc_viewport* vp, uint32_t* out_w, uint32_t* out_h) {
  if (!vp || !out_w || !out_h) return fail(OC_ERR_INVALID_ARGUMENT, "null argument");
  vp->impl->frameSize(out_w, out_h);
  return OC_OK;
}

int32_t oc_viewport_copy_rgba(oc_viewport* vp, uint8_t* dst, size_t dst_size, uint32_t* out_w, uint32_t* out_h) {
  if (!vp || !dst) return fail(OC_ERR_INVALID_ARGUMENT, "null argument");
  int32_t rc = OC_OK;
  rc = guarded([&] {
    if (!vp->impl->copyRgba(dst, dst_size, out_w, out_h)) throw Error(ErrorKind::Render, "no frame yet");
  });
  return rc;
}

#else  // !OMNICAD_WITH_RENDER

int32_t oc_viewport_create(const oc_viewport_desc*, oc_viewport** out) {
  if (out) *out = nullptr;
  return fail(OC_ERR_RENDER, "built without rendering");
}
void oc_viewport_destroy(oc_viewport*) {}
int32_t oc_viewport_backend(const oc_viewport*) { return OC_BACKEND_DEFAULT; }
int32_t oc_viewport_set_native_window(oc_viewport*, void*, uint64_t, uint32_t, uint32_t) {
  return fail(OC_ERR_RENDER, "built without rendering");
}
int32_t oc_viewport_resize(oc_viewport*, uint32_t, uint32_t) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_set_box(oc_viewport*, double, double, double) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_orbit(oc_viewport*, float, float) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_zoom(oc_viewport*, float) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_request_frame(oc_viewport*) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_render_sync(oc_viewport*) { return fail(OC_ERR_RENDER, "built without rendering"); }
uint64_t oc_viewport_frame_count(const oc_viewport*) { return 0; }
int32_t oc_viewport_frame_size(oc_viewport*, uint32_t*, uint32_t*) { return fail(OC_ERR_RENDER, "built without rendering"); }
int32_t oc_viewport_copy_rgba(oc_viewport*, uint8_t*, size_t, uint32_t*, uint32_t*) {
  return fail(OC_ERR_RENDER, "built without rendering");
}

#endif

}  // extern "C"
