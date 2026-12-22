// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * aiocad_core.h — the only public interface of the AIO-CAD engine (ADR-002).
 *
 * Rules:
 *  - Plain C99. No C++ types, no exceptions across this boundary, no enum-typed parameters.
 *  - Functions return AC_OK (0) or a negative AC_ERR_* code; details via ac_last_error()
 *    (thread-local, valid until the next failing call on the same thread).
 *  - Opaque handles are created/destroyed only through this API.
 *  - Functions marked [any thread] may be called from any thread; others say otherwise.
 *
 * Dart bindings are generated from this file by ffigen (bindings/ffigen.yaml).
 */
#ifndef AIOCAD_CORE_H
#define AIOCAD_CORE_H

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32)
#  if defined(AIOCAD_CORE_BUILD)
#    define AC_API __declspec(dllexport)
#  else
#    define AC_API __declspec(dllimport)
#  endif
#else
#  define AC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ status */

/* Status codes returned as int32_t. */
enum {
  AC_OK = 0,
  AC_ERR_INVALID_ARGUMENT = -1,
  AC_ERR_GEOMETRY = -2,
  AC_ERR_RENDER = -3,
  AC_ERR_IO = -4,
  AC_ERR_INTERNAL = -100
};

/** Message for the last failure on the calling thread, or "" if none. [any thread] */
AC_API const char* ac_last_error(void);

/* ----------------------------------------------------------------- version */

/** Engine version string, e.g. "0.0.1". Static storage. [any thread] */
AC_API const char* ac_version(void);
/** OCCT version string, e.g. "7.9.3". Static storage. [any thread] */
AC_API const char* ac_occt_version(void);
/** Filament version string, e.g. "1.82.0" (or "none" if built without rendering). [any thread] */
AC_API const char* ac_renderer_version(void);

/* ---------------------------------------------------------------- geometry */

/** Volume (mm^3) of an OCCT box of the given size (mm). M0 smoke test of the kernel. [any thread] */
AC_API int32_t ac_box_volume(double w, double h, double d, double* out_volume);

/** Triangle and edge-segment counts of the meshed box. [any thread] */
AC_API int32_t ac_box_mesh_stats(double w, double h, double d,
                                 int32_t* out_triangles, int32_t* out_edge_segments);

/* ---------------------------------------------------------------- viewport */

typedef struct ac_viewport ac_viewport;

/* Rendering backends. Passed as int32_t (enum sizes are implementation-defined across FFI). */
enum {
  AC_BACKEND_DEFAULT = 0, /* platform default: GLES on Android, Metal on Apple, Vulkan elsewhere */
  AC_BACKEND_OPENGL = 1,
  AC_BACKEND_VULKAN = 2,
  AC_BACKEND_METAL = 3
};

/** swapchain_flags: native_window is a CVPixelBufferRef (iOS/macOS). */
#define AC_SWAPCHAIN_APPLE_CVPIXELBUFFER ((uint64_t)1 << 0)

/**
 * Called on the engine's render thread after a new frame is available:
 *  - window/pixel-buffer mode: the frame was presented to native_window;
 *  - offscreen mode: ac_viewport_copy_rgba() now returns the new frame.
 * Must not call back into the viewport synchronously except ac_viewport_copy_rgba().
 */
typedef void (*ac_frame_callback)(void* user_data, uint64_t frame_number);

typedef struct ac_viewport_desc {
  int32_t backend; /* AC_BACKEND_* */
  /** ANativeWindow* (Android), CVPixelBufferRef (Apple, with the flag below), or NULL for offscreen. */
  void* native_window;
  uint64_t swapchain_flags;
  uint32_t width;   /* pixels */
  uint32_t height;  /* pixels */
  ac_frame_callback on_frame; /* may be NULL */
  void* user_data;
} ac_viewport_desc;

/** Create a viewport showing the M0 demo part (a box). [any thread] */
AC_API int32_t ac_viewport_create(const ac_viewport_desc* desc, ac_viewport** out);
/** Destroy a viewport; blocks until the render thread has shut down. [any thread, not from on_frame] */
AC_API void ac_viewport_destroy(ac_viewport* vp);

/** Which backend was actually created (after fallbacks). [any thread] */
AC_API int32_t ac_viewport_backend(const ac_viewport* vp);

/** Replace the native window (e.g. Android surface recreated). NULL detaches. Blocks until done. [any thread] */
AC_API int32_t ac_viewport_set_native_window(ac_viewport* vp, void* native_window,
                                             uint64_t swapchain_flags, uint32_t width, uint32_t height);
/** Resize (offscreen mode, or window mode after the platform resized the surface). [any thread] */
AC_API int32_t ac_viewport_resize(ac_viewport* vp, uint32_t width, uint32_t height);

/** Replace the shown part with a box of the given size in mm. [any thread] */
AC_API int32_t ac_viewport_set_box(ac_viewport* vp, double w, double h, double d);

/** Orbit the camera by yaw/pitch in degrees. Schedules a frame. [any thread] */
AC_API int32_t ac_viewport_orbit(ac_viewport* vp, float yaw_deg, float pitch_deg);
/** Multiply camera distance by factor (>1 zooms out). Schedules a frame. [any thread] */
AC_API int32_t ac_viewport_zoom(ac_viewport* vp, float factor);

/** Schedule a frame (no-op if one is pending). [any thread] */
AC_API int32_t ac_viewport_request_frame(ac_viewport* vp);
/** Render one frame and wait until it is available. For tests and first frames. [any thread] */
AC_API int32_t ac_viewport_render_sync(ac_viewport* vp);

/** Number of frames produced so far. [any thread] */
AC_API uint64_t ac_viewport_frame_count(const ac_viewport* vp);

/** Offscreen mode: size of the latest frame (0x0 if none yet). [any thread] */
AC_API int32_t ac_viewport_frame_size(ac_viewport* vp, uint32_t* out_w, uint32_t* out_h);

/**
 * Offscreen mode: copy the latest frame as tightly packed RGBA8, top row first.
 * dst_size must be >= width*height*4. Writes the frame size to out_w/out_h. [any thread]
 */
AC_API int32_t ac_viewport_copy_rgba(ac_viewport* vp, uint8_t* dst, size_t dst_size,
                                     uint32_t* out_w, uint32_t* out_h);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* AIOCAD_CORE_H */
