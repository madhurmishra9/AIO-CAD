// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI implementation (ADR-002). Every function catches all exceptions and converts them.
#include "aiocad_core.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>

#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>

#include "capi/guard.h"
#include "capi/handles.h"
#include "document/shapes.h"
#include "error.h"
#include "geom/mesh.h"
#include "platform/crash_log.h"

#if AIOCAD_WITH_RENDER
#include "render/document_view.h"
#include "render/viewport.h"
#endif

using aiocad::Error;
using aiocad::ErrorKind;

using aiocad::capi::fail;
using aiocad::capi::guarded;

std::string& aiocad::capi::lastError() {
  thread_local std::string message;
  return message;
}

#if AIOCAD_WITH_RENDER
struct ac_viewport {
  std::unique_ptr<aiocad::render::Viewport> impl;
  std::unique_ptr<aiocad::render::DocumentView> view;  // destroyed first (declared last)
};
#endif

extern "C" {

const char* ac_last_error(void) { return aiocad::capi::lastError().c_str(); }

const char* ac_version(void) { return AIOCAD_VERSION; }

int32_t ac_crash_log_start(const char* path) {
  return guarded([&] {
    if (!path) throw Error(ErrorKind::InvalidArgument, "null path");
    aiocad::platform::startCrashLog(path);
  });
}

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
  return guarded([&] {
    auto mesh = aiocad::geom::meshShape(aiocad::geom::makeBox(w, h, d));
    vp->view.reset();
    vp->impl->setMesh(std::move(mesh));
  });
}

int32_t ac_viewport_set_document(ac_viewport* vp, ac_document* doc) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] {
    vp->view.reset();
    if (doc) {
      vp->view = std::make_unique<aiocad::render::DocumentView>(*vp->impl, doc->impl, doc->parts());
    } else {
      vp->impl->clearItems();
    }
  });
}

int32_t ac_viewport_fit_all(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->fitAll(); });
}

int32_t ac_viewport_wait_idle(ac_viewport* vp, int32_t timeout_ms) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return AC_OK;
  // Camera changes still queued may ask the view to regenerate curves: let them run first.
  if (int32_t rc = guarded([&] { vp->impl->flush(); }); rc != AC_OK) return rc;
  const auto timeout = timeout_ms < 0 ? std::chrono::hours(24 * 365) : std::chrono::milliseconds(timeout_ms);
  return vp->view->waitIdle(std::chrono::duration_cast<std::chrono::milliseconds>(timeout))
             ? AC_OK
             : fail(AC_ERR_STATE, "viewport still updating");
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

int32_t ac_viewport_look_from(ac_viewport* vp, double yaw_deg, double pitch_deg) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->lookFrom(yaw_deg, pitch_deg); });
}

int32_t ac_viewport_set_dimmed(ac_viewport* vp, int32_t on) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setDimmed(on != 0); });
}

int32_t ac_viewport_get_camera(const ac_viewport* vp, ac_camera* out) {
  if (!vp || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const aiocad::part::Camera c = vp->impl->camera();
    *out = ac_camera{};
    for (int i = 0; i < 3; ++i) {
      out->eye[i] = c.eye[i];
      out->forward[i] = c.forward[i];
      out->right[i] = c.right[i];
      out->up[i] = c.up[i];
    }
    out->pixels_per_unit = c.pixelsPerUnit;
    out->width = c.width;
    out->height = c.height;
    out->seq = c.seq;
    out->parallel = c.perspective ? 0 : 1;
  });
}

int32_t ac_viewport_pick_3d(ac_viewport* vp, double x, double y, double tolerance, char* buf, size_t capacity,
                            size_t* out_len) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] {
    std::string text = "[";
    for (const auto& h : vp->view->pick3d(x, y, tolerance)) {
      const std::string ref = aiocad::doc::shapesText({h.ref});  // "[{...}]"
      char at[160];
      std::snprintf(at, sizeof at, ",\"owner\":%llu,\"point\":[%.9g,%.9g,%.9g],\"pixels\":%.3f}",
                    static_cast<unsigned long long>(h.owner), h.point[0], h.point[1], h.point[2], h.pixels);
      text += (text.size() > 1 ? ",{\"ref\":" : "{\"ref\":") + ref.substr(1, ref.size() - 2) + at;
    }
    aiocad::capi::copyOut(text + "]", buf, capacity, out_len);
  });
}

int32_t ac_viewport_set_shapes(ac_viewport* vp, const char* selected, const char* hovered) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] {
    const auto of = [](const char* s) { return s && *s ? aiocad::doc::parseShapes(s) : aiocad::doc::Shapes{}; };
    vp->view->setShapes(of(selected), of(hovered));
  });
}

int32_t ac_viewport_set_sketch(ac_viewport* vp, uint64_t sketch) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setSketch(sketch); });
}

int32_t ac_viewport_set_assembly(ac_viewport* vp, uint64_t assembly) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setAssembly(assembly); });
}

int32_t ac_viewport_set_sheet(ac_viewport* vp, uint64_t sheet) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setSheet(sheet); });
}

int32_t ac_viewport_set_floor(ac_viewport* vp, uint64_t level, int32_t up_to) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setFloor(level, up_to != 0); });
}

int32_t ac_viewport_set_plan_by_layer(ac_viewport* vp, int32_t on) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setPlanByLayer(on != 0); });
}

int32_t ac_viewport_view_at(ac_viewport* vp, double x, double y, uint64_t* out) {
  if (!vp || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { *out = vp->view->viewAt(x, y); });
}

int32_t ac_viewport_drawn_points(ac_viewport* vp, uint64_t entity, double* xy, size_t capacity, size_t* out_count) {
  if (!vp || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] {
    const auto points = vp->view->drawnPoints(entity);
    *out_count = points.size();
    for (size_t i = 0; xy && i < std::min(capacity, points.size()); ++i) xy[2 * i] = points[i].x, xy[2 * i + 1] = points[i].y;
  });
}

int32_t ac_viewport_shape_at(ac_viewport* vp, double x, double y, double tolerance, char* buf, size_t capacity,
                             size_t* out_len) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] {
    std::string text = "null";
    if (const auto h = vp->view->shapeAt(x, y, tolerance)) {
      const std::string ref = aiocad::doc::shapesText({h->ref});  // "[{...}]"
      std::string target = "null";
      char num[256];
      if (const auto& t = h->target) {
        constexpr const char* kKinds[] = {"point", "line", "circle"};
        std::snprintf(num, sizeof num, "{\"kind\":\"%s\",\"a\":[%.17g,%.17g],\"b\":[%.17g,%.17g],\"radius\":%.17g}", kKinds[t->kind],
                      t->a.x, t->a.y, t->b.x, t->b.y, t->radius);
        target = num;
      }
      std::snprintf(num, sizeof num, ",\"distance\":%.9g,\"target\":", h->distance);
      text = "{\"view\":" + std::to_string(h->view) + ",\"ref\":" + ref.substr(1, ref.size() - 2) + num + target + "}";
    }
    aiocad::capi::copyOut(text, buf, capacity, out_len);
  });
}

int32_t ac_viewport_set_mode_2d(ac_viewport* vp, int32_t on) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setMode2D(on != 0); });
}

int32_t ac_viewport_pan(ac_viewport* vp, float dx, float dy) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->pan(dx, dy); });
}

int32_t ac_viewport_zoom_at(ac_viewport* vp, float factor, float px, float py) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->zoomAt(factor, px, py); });
}

int32_t ac_viewport_set_view_2d(ac_viewport* vp, double cx, double cy, double mmPerPixel) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setView2D(cx, cy, mmPerPixel); });
}

int32_t ac_viewport_walk_begin(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->walkBegin(); });
}

int32_t ac_viewport_walk(ac_viewport* vp, double forward_mm, double right_mm, double turn_deg, double look_deg) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->walk(forward_mm, right_mm, turn_deg, look_deg); });
}

int32_t ac_viewport_walk_end(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return AC_OK;
  return guarded([&] { vp->view->walkEnd(); });
}

int32_t ac_viewport_get_walk(const ac_viewport* vp, ac_walk* out) {
  if (!vp || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = ac_walk{};
  if (!vp->view) return AC_OK;
  return guarded([&] {
    const auto w = vp->view->walkState();
    *out = ac_walk{w.active ? 1 : 0, w.x, w.y, w.z, w.yaw, w.pitch};
  });
}

int32_t ac_viewport_get_view_2d(const ac_viewport* vp, ac_view_2d* out) {
  if (!vp || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  return guarded([&] {
    const aiocad::render::View2D v = vp->impl->view2d();
    *out = ac_view_2d{};
    out->cx = v.cx;
    out->cy = v.cy;
    out->mm_per_pixel = v.mmPerPixel;
    out->grid_minor = v.gridMinor;
    out->width = v.width;
    out->height = v.height;
    out->active = v.active ? 1 : 0;
    out->seq = v.seq;
  });
}

int32_t ac_viewport_set_grid(ac_viewport* vp, int32_t on) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setGrid(on != 0); });
}

int32_t ac_viewport_set_pixel_ratio(ac_viewport* vp, float ratio) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->setPixelRatio(ratio); });
}

int32_t ac_viewport_pick(ac_viewport* vp, double x, double y, double tolerance, uint64_t* out_id) {
  if (!vp || !out_id) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  if (!(tolerance >= 0) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(tolerance)) {
    return fail(AC_ERR_INVALID_ARGUMENT, "bad pick point or tolerance");
  }
  return guarded([&] { *out_id = vp->view->pick(x, y, tolerance); });
}

int32_t ac_viewport_pick_box(ac_viewport* vp, double x0, double y0, double x1, double y1, int32_t crossing,
                             uint64_t* out_ids, size_t capacity, size_t* out_count) {
  if (!vp || !out_count) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
    return fail(AC_ERR_INVALID_ARGUMENT, "bad box");
  }
  return guarded([&] {
    aiocad::geom2d::Box2 box;
    box.add(aiocad::geom2d::Vec2{x0, y0});
    box.add(aiocad::geom2d::Vec2{x1, y1});
    const auto ids = vp->view->pickBox(box, crossing != 0);
    if (out_ids) std::copy_n(ids.begin(), std::min(capacity, ids.size()), out_ids);
    *out_count = ids.size();
  });
}

int32_t ac_viewport_snap(ac_viewport* vp, double x, double y, double aperture, uint32_t kinds, int32_t has_from,
                         double fx, double fy, double grid, ac_snap* out) {
  if (!vp || !out) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  if (!std::isfinite(x) || !std::isfinite(y) || !(aperture >= 0) || !std::isfinite(aperture) || !std::isfinite(grid) ||
      (has_from && (!std::isfinite(fx) || !std::isfinite(fy)))) {
    return fail(AC_ERR_INVALID_ARGUMENT, "bad snap query");
  }
  return guarded([&] {
    aiocad::draw2d::SnapQuery q;
    q.cursor = {x, y};
    q.aperture = aperture;
    q.kinds = kinds & aiocad::draw2d::kSnapAll;
    if (has_from) q.from = aiocad::geom2d::Vec2{fx, fy};
    q.grid = grid;
    const auto r = vp->view->snap(q);
    *out = ac_snap{};
    out->x = r.point.x;
    out->y = r.point.y;
    out->kind = r.kind;
    out->id = r.id;
    out->id2 = r.id2;
  });
}

int32_t ac_viewport_set_selection(ac_viewport* vp, const uint64_t* ids, size_t count) {
  if (!vp || (count && !ids)) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setSelection(std::vector<uint64_t>(ids, ids + count)); });
}

int32_t ac_viewport_set_tints(ac_viewport* vp, const uint64_t* ids, const uint32_t* colours, size_t count) {
  if (!vp || (count && (!ids || !colours))) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] {
    std::unordered_map<uint64_t, uint32_t> tints;
    for (size_t i = 0; i < count; ++i) tints[ids[i]] = colours[i];
    vp->view->setTints(std::move(tints));
  });
}

int32_t ac_viewport_set_hover(ac_viewport* vp, uint64_t id) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  if (!vp->view) return fail(AC_ERR_STATE, "no document");
  return guarded([&] { vp->view->setHover(id); });
}

int32_t ac_viewport_request_frame(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->requestFrame(); });
}

int32_t ac_viewport_render_sync(ac_viewport* vp) {
  if (!vp) return fail(AC_ERR_INVALID_ARGUMENT, "null viewport");
  return guarded([&] { vp->impl->renderSync(); });
}

int32_t ac_viewport_picture(ac_viewport* vp, ac_bytes** out, uint32_t* out_w, uint32_t* out_h) {
  if (!vp || !out || !out_w || !out_h) return fail(AC_ERR_INVALID_ARGUMENT, "null argument");
  *out = nullptr;
  return guarded([&] {
    auto bytes = std::make_unique<ac_bytes>();
    bytes->data = vp->impl->picture(out_w, out_h);
    *out = bytes.release();
  });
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
int32_t ac_viewport_set_document(ac_viewport*, ac_document*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_fit_all(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_wait_idle(ac_viewport*, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_orbit(ac_viewport*, float, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_zoom(ac_viewport*, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_look_from(ac_viewport*, double, double) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_dimmed(ac_viewport*, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_get_camera(const ac_viewport*, ac_camera*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_pick_3d(ac_viewport*, double, double, double, char*, size_t, size_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_set_shapes(ac_viewport*, const char*, const char*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_assembly(ac_viewport*, uint64_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_sketch(ac_viewport*, uint64_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_floor(ac_viewport*, uint64_t, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_plan_by_layer(ac_viewport*, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_sheet(ac_viewport*, uint64_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_view_at(ac_viewport*, double, double, uint64_t*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_drawn_points(ac_viewport*, uint64_t, double*, size_t, size_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_shape_at(ac_viewport*, double, double, double, char*, size_t, size_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_set_mode_2d(ac_viewport*, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_pan(ac_viewport*, float, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_zoom_at(ac_viewport*, float, float, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_view_2d(ac_viewport*, double, double, double) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_get_view_2d(const ac_viewport*, ac_view_2d*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_walk_begin(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_walk(ac_viewport*, double, double, double, double) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_walk_end(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_get_walk(const ac_viewport*, ac_walk*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_grid(ac_viewport*, int32_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_set_pixel_ratio(ac_viewport*, float) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_pick(ac_viewport*, double, double, double, uint64_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_pick_box(ac_viewport*, double, double, double, double, int32_t, uint64_t*, size_t, size_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_snap(ac_viewport*, double, double, double, uint32_t, int32_t, double, double, double, ac_snap*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_set_selection(ac_viewport*, const uint64_t*, size_t) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_set_tints(ac_viewport*, const uint64_t*, const uint32_t*, size_t) {
  return fail(AC_ERR_RENDER, "built without rendering");
}
int32_t ac_viewport_set_hover(ac_viewport*, uint64_t) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_request_frame(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_render_sync(ac_viewport*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_picture(ac_viewport*, ac_bytes**, uint32_t*, uint32_t*) { return fail(AC_ERR_RENDER, "built without rendering"); }
uint64_t ac_viewport_frame_count(const ac_viewport*) { return 0; }
int32_t ac_viewport_frame_size(ac_viewport*, uint32_t*, uint32_t*) { return fail(AC_ERR_RENDER, "built without rendering"); }
int32_t ac_viewport_copy_rgba(ac_viewport*, uint8_t*, size_t, uint32_t*, uint32_t*) {
  return fail(AC_ERR_RENDER, "built without rendering");
}

#endif

}  // extern "C"
