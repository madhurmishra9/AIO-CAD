// Linux glue for the OmniCAD viewport (ADR-006): the engine renders offscreen, and frames are
// copied into an FlPixelBufferTexture. Zero-copy GL/dmabuf sharing is an M8 item (KNOWN_GAPS).
#include "include/omnicad_viewport/omnicad_viewport_plugin.h"

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "omnicad_core.h"

static constexpr char kChannel[] = "dev.omnicad/viewport";

// ------------------------------------------------------------------ texture

G_DECLARE_FINAL_TYPE(OmniTexture, omni_texture, OMNI, TEXTURE, FlPixelBufferTexture)

struct _OmniTexture {
  FlPixelBufferTexture parent_instance;
  oc_viewport* viewport;
  std::mutex* mutex;
  std::vector<uint8_t>* pixels;  // last frame handed to Flutter; valid until the next copy
};

G_DEFINE_TYPE(OmniTexture, omni_texture, fl_pixel_buffer_texture_get_type())

static gboolean omni_texture_copy_pixels(FlPixelBufferTexture* texture, const uint8_t** out_buffer,
                                         uint32_t* width, uint32_t* height, GError** error) {
  OmniTexture* self = OMNI_TEXTURE(texture);
  std::lock_guard<std::mutex> lock(*self->mutex);
  if (self->viewport == nullptr) {
    g_set_error(error, g_quark_from_static_string("omnicad"), 1, "viewport destroyed");
    return FALSE;
  }
  uint32_t w = 0, h = 0;
  int32_t rc = OC_ERR_RENDER;
  for (int attempt = 0; attempt < 2 && rc != OC_OK; ++attempt) {  // a resize can race us once
    oc_viewport_frame_size(self->viewport, &w, &h);
    if (w == 0 || h == 0) {
      // Flutter may ask before the first frame is rendered: show one transparent pixel.
      self->pixels->assign(4, 0);
      *out_buffer = self->pixels->data();
      *width = *height = 1;
      return TRUE;
    }
    self->pixels->resize(size_t(w) * h * 4);
    rc = oc_viewport_copy_rgba(self->viewport, self->pixels->data(), self->pixels->size(), &w, &h);
  }
  if (rc != OC_OK) {
    g_set_error(error, g_quark_from_static_string("omnicad"), 2, "no frame: %s", oc_last_error());
    return FALSE;
  }
  *out_buffer = self->pixels->data();
  *width = w;
  *height = h;
  return TRUE;
}

static void omni_texture_finalize(GObject* object) {
  OmniTexture* self = OMNI_TEXTURE(object);
  delete self->pixels;
  delete self->mutex;
  G_OBJECT_CLASS(omni_texture_parent_class)->finalize(object);
}

static void omni_texture_class_init(OmniTextureClass* klass) {
  FL_PIXEL_BUFFER_TEXTURE_CLASS(klass)->copy_pixels = omni_texture_copy_pixels;
  G_OBJECT_CLASS(klass)->finalize = omni_texture_finalize;
}

static void omni_texture_init(OmniTexture* self) {
  self->viewport = nullptr;
  self->mutex = new std::mutex();
  self->pixels = new std::vector<uint8_t>();
}

// ------------------------------------------------------------------ plugin

#define OMNICAD_VIEWPORT_PLUGIN(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), omnicad_viewport_plugin_get_type(), OmnicadViewportPlugin))

struct _OmnicadViewportPlugin {
  GObject parent_instance;
  FlTextureRegistrar* registrar;
};

G_DEFINE_TYPE(OmnicadViewportPlugin, omnicad_viewport_plugin, g_object_get_type())

namespace {

// Passed to the engine's frame callback (render thread) and bounced to the GTK main loop.
struct FrameTarget {
  FlTextureRegistrar* registrar;  // owned ref
  OmniTexture* texture;           // owned ref
};

gboolean mark_frame_on_main(gpointer data) {
  auto* t = static_cast<FrameTarget*>(data);
  fl_texture_registrar_mark_texture_frame_available(t->registrar, FL_TEXTURE(t->texture));
  return G_SOURCE_REMOVE;
}

void on_engine_frame(void* user, uint64_t) {
  // Runs on the render thread; FrameTarget outlives the viewport (freed after destroy).
  g_main_context_invoke(nullptr, mark_frame_on_main, user);
}

struct Instance {
  oc_viewport* viewport = nullptr;
  OmniTexture* texture = nullptr;
  FrameTarget* target = nullptr;
  int64_t texture_id = 0;
};

int64_t arg_int(FlValue* args, const char* key, int64_t fallback) {
  FlValue* v = args ? fl_value_lookup_string(args, key) : nullptr;
  if (v == nullptr) return fallback;
  if (fl_value_get_type(v) == FL_VALUE_TYPE_INT) return fl_value_get_int(v);
  if (fl_value_get_type(v) == FL_VALUE_TYPE_FLOAT) return static_cast<int64_t>(fl_value_get_float(v));
  return fallback;
}

FlMethodResponse* error_response(const char* code, const char* message) {
  return FL_METHOD_RESPONSE(fl_method_error_response_new(code, message, nullptr));
}

FlMethodResponse* handle_create(OmnicadViewportPlugin* self, FlValue* args) {
  const int64_t w = arg_int(args, "width", 0), h = arg_int(args, "height", 0);
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return error_response("bad_args", "width/height out of range");

  auto* inst = new Instance();
  inst->texture = OMNI_TEXTURE(g_object_new(omni_texture_get_type(), nullptr));
  inst->target = new FrameTarget{FL_TEXTURE_REGISTRAR(g_object_ref(self->registrar)),
                                 OMNI_TEXTURE(g_object_ref(inst->texture))};

  oc_viewport_desc desc{};
  desc.backend = OC_BACKEND_DEFAULT;
  desc.width = static_cast<uint32_t>(w);
  desc.height = static_cast<uint32_t>(h);
  desc.on_frame = on_engine_frame;
  desc.user_data = inst->target;
  if (oc_viewport_create(&desc, &inst->viewport) != OC_OK) {
    g_autofree gchar* msg = g_strdup(oc_last_error());
    g_object_unref(inst->target->registrar);
    g_object_unref(inst->target->texture);
    delete inst->target;
    g_object_unref(inst->texture);
    delete inst;
    return error_response("engine", msg);
  }
  {
    std::lock_guard<std::mutex> lock(*inst->texture->mutex);
    inst->texture->viewport = inst->viewport;
  }
  fl_texture_registrar_register_texture(self->registrar, FL_TEXTURE(inst->texture));
  inst->texture_id = fl_texture_get_id(FL_TEXTURE(inst->texture));
  oc_viewport_request_frame(inst->viewport);

  g_autoptr(FlValue) result = fl_value_new_map();
  fl_value_set_string_take(result, "textureId", fl_value_new_int(inst->texture_id));
  fl_value_set_string_take(result, "handle", fl_value_new_int(reinterpret_cast<int64_t>(inst)));
  fl_value_set_string_take(result, "viewport", fl_value_new_int(reinterpret_cast<int64_t>(inst->viewport)));
  fl_value_set_string_take(result, "backend", fl_value_new_int(oc_viewport_backend(inst->viewport)));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

Instance* lookup(FlValue* args) {
  const int64_t handle = arg_int(args, "handle", 0);
  return handle ? reinterpret_cast<Instance*>(handle) : nullptr;
}

FlMethodResponse* handle_resize(FlValue* args) {
  Instance* inst = lookup(args);
  if (!inst) return error_response("bad_args", "unknown handle");
  const int64_t w = arg_int(args, "width", 0), h = arg_int(args, "height", 0);
  if (oc_viewport_resize(inst->viewport, uint32_t(w), uint32_t(h)) != OC_OK) {
    return error_response("engine", oc_last_error());
  }
  return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}

FlMethodResponse* handle_dispose(OmnicadViewportPlugin* self, FlValue* args) {
  Instance* inst = lookup(args);
  if (!inst) return error_response("bad_args", "unknown handle");
  fl_texture_registrar_unregister_texture(self->registrar, FL_TEXTURE(inst->texture));
  {
    std::lock_guard<std::mutex> lock(*inst->texture->mutex);
    inst->texture->viewport = nullptr;
  }
  oc_viewport_destroy(inst->viewport);  // joins the render thread: no more frame callbacks
  // Pending main-loop callbacks may still reference target; release it on the next idle.
  g_idle_add(
      [](gpointer data) -> gboolean {
        auto* t = static_cast<FrameTarget*>(data);
        g_object_unref(t->registrar);
        g_object_unref(t->texture);
        delete t;
        return G_SOURCE_REMOVE;
      },
      inst->target);
  g_object_unref(inst->texture);
  delete inst;
  return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}

void method_call_cb(FlMethodChannel*, FlMethodCall* call, gpointer user_data) {
  auto* self = OMNICAD_VIEWPORT_PLUGIN(user_data);
  const gchar* method = fl_method_call_get_name(call);
  FlValue* args = fl_method_call_get_args(call);
  g_autoptr(FlMethodResponse) response = nullptr;
  if (strcmp(method, "create") == 0) {
    response = handle_create(self, args);
  } else if (strcmp(method, "resize") == 0) {
    response = handle_resize(args);
  } else if (strcmp(method, "dispose") == 0) {
    response = handle_dispose(self, args);
  } else {
    response = FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }
  fl_method_call_respond(call, response, nullptr);
}

}  // namespace

static void omnicad_viewport_plugin_dispose(GObject* object) {
  auto* self = OMNICAD_VIEWPORT_PLUGIN(object);
  g_clear_object(&self->registrar);
  G_OBJECT_CLASS(omnicad_viewport_plugin_parent_class)->dispose(object);
}

static void omnicad_viewport_plugin_class_init(OmnicadViewportPluginClass* klass) {
  G_OBJECT_CLASS(klass)->dispose = omnicad_viewport_plugin_dispose;
}

static void omnicad_viewport_plugin_init(OmnicadViewportPlugin* self) { self->registrar = nullptr; }

void omnicad_viewport_plugin_register_with_registrar(FlPluginRegistrar* registrar) {
  auto* plugin = OMNICAD_VIEWPORT_PLUGIN(g_object_new(omnicad_viewport_plugin_get_type(), nullptr));
  plugin->registrar = FL_TEXTURE_REGISTRAR(g_object_ref(fl_plugin_registrar_get_texture_registrar(registrar)));

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) channel =
      fl_method_channel_new(fl_plugin_registrar_get_messenger(registrar), kChannel, FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(channel, method_call_cb, g_object_ref(plugin), g_object_unref);
  g_object_unref(plugin);
}
