/*
 * omnicad_core.h — the only public interface of the OmniCAD engine (ADR-002).
 *
 * Rules:
 *  - Plain C99. No C++ types, no exceptions across this boundary, no enum-typed parameters.
 *  - Functions return OC_OK (0) or a negative OC_ERR_* code; details via oc_last_error()
 *    (thread-local, valid until the next failing call on the same thread).
 *  - Opaque handles are created/destroyed only through this API.
 *  - Functions marked [any thread] may be called from any thread; others say otherwise.
 *
 * Dart bindings are generated from this file by ffigen (bindings/ffigen.yaml).
 */
#ifndef OMNICAD_CORE_H
#define OMNICAD_CORE_H

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32)
#  if defined(OMNICAD_CORE_BUILD)
#    define OC_API __declspec(dllexport)
#  else
#    define OC_API __declspec(dllimport)
#  endif
#else
#  define OC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ status */

/* Status codes returned as int32_t. */
enum {
  OC_OK = 0,
  OC_ERR_INVALID_ARGUMENT = -1,
  OC_ERR_GEOMETRY = -2,
  OC_ERR_RENDER = -3,
  OC_ERR_IO = -4,
  OC_ERR_INTERNAL = -100
};

/** Message for the last failure on the calling thread, or "" if none. [any thread] */
OC_API const char* oc_last_error(void);

/* ----------------------------------------------------------------- version */

/** Engine version string, e.g. "0.0.1". Static storage. [any thread] */
OC_API const char* oc_version(void);
/** OCCT version string, e.g. "7.9.3". Static storage. [any thread] */
OC_API const char* oc_occt_version(void);
/** Filament version string, e.g. "1.82.0" (or "none" if built without rendering). [any thread] */
OC_API const char* oc_renderer_version(void);

/* ---------------------------------------------------------------- geometry */

/** Volume (mm^3) of an OCCT box of the given size (mm). M0 smoke test of the kernel. [any thread] */
OC_API int32_t oc_box_volume(double w, double h, double d, double* out_volume);

/** Triangle and edge-segment counts of the meshed box. [any thread] */
OC_API int32_t oc_box_mesh_stats(double w, double h, double d,
                                 int32_t* out_triangles, int32_t* out_edge_segments);

/* ---------------------------------------------------------------- viewport */

typedef struct oc_viewport oc_viewport;

/* Rendering backends. Passed as int32_t (enum sizes are implementation-defined across FFI). */
enum {
  OC_BACKEND_DEFAULT = 0, /* platform default: GLES on Android, Metal on Apple, Vulkan elsewhere */
  OC_BACKEND_OPENGL = 1,
  OC_BACKEND_VULKAN = 2,
  OC_BACKEND_METAL = 3
};

/** swapchain_flags: native_window is a CVPixelBufferRef (iOS/macOS). */
#define OC_SWAPCHAIN_APPLE_CVPIXELBUFFER ((uint64_t)1 << 0)

/**
 * Called on the engine's render thread after a new frame is available:
 *  - window/pixel-buffer mode: the frame was presented to native_window;
 *  - offscreen mode: oc_viewport_copy_rgba() now returns the new frame.
 * Must not call back into the viewport synchronously except oc_viewport_copy_rgba().
 */
typedef void (*oc_frame_callback)(void* user_data, uint64_t frame_number);

typedef struct oc_viewport_desc {
  int32_t backend; /* OC_BACKEND_* */
  /** ANativeWindow* (Android), CVPixelBufferRef (Apple, with the flag below), or NULL for offscreen. */
  void* native_window;
  uint64_t swapchain_flags;
  uint32_t width;   /* pixels */
  uint32_t height;  /* pixels */
  oc_frame_callback on_frame; /* may be NULL */
  void* user_data;
} oc_viewport_desc;

/** Create a viewport showing the M0 demo part (a box). [any thread] */
OC_API int32_t oc_viewport_create(const oc_viewport_desc* desc, oc_viewport** out);
/** Destroy a viewport; blocks until the render thread has shut down. [any thread, not from on_frame] */
OC_API void oc_viewport_destroy(oc_viewport* vp);

/** Which backend was actually created (after fallbacks). [any thread] */
OC_API int32_t oc_viewport_backend(const oc_viewport* vp);

/** Replace the native window (e.g. Android surface recreated). NULL detaches. Blocks until done. [any thread] */
OC_API int32_t oc_viewport_set_native_window(oc_viewport* vp, void* native_window,
                                             uint64_t swapchain_flags, uint32_t width, uint32_t height);
/** Resize (offscreen mode, or window mode after the platform resized the surface). [any thread] */
OC_API int32_t oc_viewport_resize(oc_viewport* vp, uint32_t width, uint32_t height);

/** Replace the shown part with a box of the given size in mm. [any thread] */
OC_API int32_t oc_viewport_set_box(oc_viewport* vp, double w, double h, double d);

/** Orbit the camera by yaw/pitch in degrees. Schedules a frame. [any thread] */
OC_API int32_t oc_viewport_orbit(oc_viewport* vp, float yaw_deg, float pitch_deg);
/** Multiply camera distance by factor (>1 zooms out). Schedules a frame. [any thread] */
OC_API int32_t oc_viewport_zoom(oc_viewport* vp, float factor);

/** Schedule a frame (no-op if one is pending). [any thread] */
OC_API int32_t oc_viewport_request_frame(oc_viewport* vp);
/** Render one frame and wait until it is available. For tests and first frames. [any thread] */
OC_API int32_t oc_viewport_render_sync(oc_viewport* vp);

/** Number of frames produced so far. [any thread] */
OC_API uint64_t oc_viewport_frame_count(const oc_viewport* vp);

/** Offscreen mode: size of the latest frame (0x0 if none yet). [any thread] */
OC_API int32_t oc_viewport_frame_size(oc_viewport* vp, uint32_t* out_w, uint32_t* out_h);

/**
 * Offscreen mode: copy the latest frame as tightly packed RGBA8, top row first.
 * dst_size must be >= width*height*4. Writes the frame size to out_w/out_h. [any thread]
 */
OC_API int32_t oc_viewport_copy_rgba(oc_viewport* vp, uint8_t* dst, size_t dst_size,
                                     uint32_t* out_w, uint32_t* out_h);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* OMNICAD_CORE_H */
