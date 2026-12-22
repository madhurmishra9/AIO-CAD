// SPDX-License-Identifier: GPL-3.0-or-later
// Windows glue for the AIO-CAD viewport (ADR-006): the engine renders offscreen, and frames are
// copied into a FlutterDesktopPixelBuffer texture. Zero-copy (D3D/ANGLE shared textures) is an
// M8 item (docs/KNOWN_GAPS.md). Without a Vulkan driver, create answers with the engine's
// "3D viewport unavailable" error and the app keeps working (G13).
#include "aiocad_viewport_plugin.h"

#include <flutter/standard_method_codec.h>

#include <atomic>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "aiocad_core.h"

namespace aiocad_viewport {

namespace {

constexpr char kChannel[] = "io.github.madhurmishra9.aiocad/viewport";
constexpr int64_t kMaxSide = 16384;

int64_t ArgInt(const flutter::EncodableMap& args, const char* key) {
  auto it = args.find(flutter::EncodableValue(key));
  if (it == args.end()) return 0;
  if (const auto* v = std::get_if<int32_t>(&it->second)) return *v;
  if (const auto* v = std::get_if<int64_t>(&it->second)) return *v;
  if (const auto* v = std::get_if<double>(&it->second)) return static_cast<int64_t>(*v);
  return 0;
}

bool BadSize(int64_t w, int64_t h) { return w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide; }

}  // namespace

struct Instance {
  ac_viewport* viewport = nullptr;  // read by the texture callback under `mutex`
  std::mutex mutex;                 // held from CopyFrame until Flutter releases the buffer
  std::vector<uint8_t> pixels;
  FlutterDesktopPixelBuffer buffer{};
  std::unique_ptr<flutter::TextureVariant> texture;
  flutter::TextureRegistrar* textures = nullptr;
  int64_t texture_id = -1;
  std::atomic<int64_t> notify_id{-1};  // texture to mark on new frames; -1 while not registered
};

namespace {

// Flutter's raster thread. The returned buffer stays valid (and `mutex` locked) until Flutter
// calls release_callback after copying it.
const FlutterDesktopPixelBuffer* CopyFrame(Instance* inst) {
  inst->mutex.lock();
  if (inst->viewport == nullptr) {
    inst->mutex.unlock();
    return nullptr;
  }
  uint32_t w = 0, h = 0;
  int32_t rc = AC_ERR_RENDER;
  for (int attempt = 0; attempt < 2 && rc != AC_OK; ++attempt) {  // a resize can race us once
    ac_viewport_frame_size(inst->viewport, &w, &h);
    if (w == 0 || h == 0) {  // no frame yet
      inst->mutex.unlock();
      return nullptr;
    }
    inst->pixels.resize(size_t(w) * h * 4);
    rc = ac_viewport_copy_rgba(inst->viewport, inst->pixels.data(), inst->pixels.size(), &w, &h);
  }
  if (rc != AC_OK) {
    inst->mutex.unlock();
    return nullptr;
  }
  inst->buffer.buffer = inst->pixels.data();
  inst->buffer.width = w;
  inst->buffer.height = h;
  inst->buffer.release_context = &inst->mutex;
  inst->buffer.release_callback = [](void* mutex) { static_cast<std::mutex*>(mutex)->unlock(); };
  return &inst->buffer;
}

// The engine's render thread. MarkTextureFrameAvailable may be called from any thread.
void OnEngineFrame(void* user, uint64_t) {
  auto* inst = static_cast<Instance*>(user);
  const int64_t id = inst->notify_id.load();
  if (id >= 0) inst->textures->MarkTextureFrameAvailable(id);
}

}  // namespace

// static
void AiocadViewportPlugin::RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar) {
  auto plugin = std::make_unique<AiocadViewportPlugin>(registrar->texture_registrar());
  plugin->channel_ = std::make_unique<flutter::MethodChannel<flutter::EncodableValue>>(
      registrar->messenger(), kChannel, &flutter::StandardMethodCodec::GetInstance());
  plugin->channel_->SetMethodCallHandler([p = plugin.get()](const auto& call, auto result) {
    p->HandleMethodCall(call, std::move(result));
  });
  registrar->AddPlugin(std::move(plugin));
}

AiocadViewportPlugin::AiocadViewportPlugin(flutter::TextureRegistrar* textures) : textures_(textures) {}

AiocadViewportPlugin::~AiocadViewportPlugin() {
  if (channel_) channel_->SetMethodCallHandler(nullptr);
  // The engine is shutting down: stop the render threads, but don't unregister textures. The
  // instances are left allocated because the raster thread may still call CopyFrame, which
  // then finds no viewport and returns nothing.
  for (auto& entry : instances_) {
    auto& inst = entry.second;
    ac_viewport* vp = nullptr;
    {
      std::lock_guard<std::mutex> lock(inst->mutex);
      std::swap(vp, inst->viewport);
    }
    inst->notify_id = -1;
    ac_viewport_destroy(vp);
    (void)inst.release();
  }
}

void AiocadViewportPlugin::HandleMethodCall(
    const flutter::MethodCall<flutter::EncodableValue>& call,
    std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {
  static const flutter::EncodableMap kNoArgs;
  const auto* map = std::get_if<flutter::EncodableMap>(call.arguments());
  const flutter::EncodableMap& args = map ? *map : kNoArgs;
  const std::string& method = call.method_name();
  if (method == "create") {
    Create(args, *result);
  } else if (method == "resize") {
    Resize(args, *result);
  } else if (method == "dispose") {
    if (Dispose(ArgInt(args, "handle"))) {
      result->Success();
    } else {
      result->Error("bad_args", "unknown handle");
    }
  } else {
    result->NotImplemented();
  }
}

void AiocadViewportPlugin::Create(const flutter::EncodableMap& args,
                                  flutter::MethodResult<flutter::EncodableValue>& result) {
  const int64_t w = ArgInt(args, "width"), h = ArgInt(args, "height");
  if (BadSize(w, h)) {
    result.Error("bad_args", "width/height out of range");
    return;
  }
  auto inst = std::make_unique<Instance>();
  inst->textures = textures_;
  ac_viewport_desc desc{};
  desc.backend = AC_BACKEND_DEFAULT;
  desc.width = static_cast<uint32_t>(w);
  desc.height = static_cast<uint32_t>(h);
  desc.on_frame = OnEngineFrame;
  desc.user_data = inst.get();
  if (ac_viewport_create(&desc, &inst->viewport) != AC_OK) {
    result.Error("engine", ac_last_error());
    return;
  }
  Instance* raw = inst.get();
  inst->texture = std::make_unique<flutter::TextureVariant>(
      flutter::PixelBufferTexture([raw](size_t, size_t) { return CopyFrame(raw); }));
  inst->texture_id = textures_->RegisterTexture(inst->texture.get());
  inst->notify_id = inst->texture_id;
  ac_viewport_request_frame(inst->viewport);  // frames before registration were not announced

  const int64_t handle = next_handle_++;
  flutter::EncodableMap out{
      {flutter::EncodableValue("textureId"), flutter::EncodableValue(inst->texture_id)},
      {flutter::EncodableValue("handle"), flutter::EncodableValue(handle)},
      {flutter::EncodableValue("viewport"),
       flutter::EncodableValue(static_cast<int64_t>(reinterpret_cast<intptr_t>(inst->viewport)))},
      {flutter::EncodableValue("backend"), flutter::EncodableValue(ac_viewport_backend(inst->viewport))},
  };
  instances_.emplace(handle, std::move(inst));
  result.Success(flutter::EncodableValue(std::move(out)));
}

void AiocadViewportPlugin::Resize(const flutter::EncodableMap& args,
                                  flutter::MethodResult<flutter::EncodableValue>& result) {
  auto it = instances_.find(ArgInt(args, "handle"));
  if (it == instances_.end()) {
    result.Error("bad_args", "unknown handle");
    return;
  }
  const int64_t w = ArgInt(args, "width"), h = ArgInt(args, "height");
  if (BadSize(w, h)) {
    result.Error("bad_args", "width/height out of range");
    return;
  }
  if (ac_viewport_resize(it->second->viewport, static_cast<uint32_t>(w), static_cast<uint32_t>(h)) != AC_OK) {
    result.Error("engine", ac_last_error());
    return;
  }
  result.Success();
}

bool AiocadViewportPlugin::Dispose(int64_t handle) {
  auto it = instances_.find(handle);
  if (it == instances_.end()) return false;
  Instance* inst = it->second.release();
  instances_.erase(it);

  inst->notify_id = -1;
  ac_viewport* vp = nullptr;
  {
    // Waits while Flutter is copying a frame (the mutex is held until it releases the buffer).
    std::lock_guard<std::mutex> lock(inst->mutex);
    std::swap(vp, inst->viewport);
  }
  ac_viewport_destroy(vp);  // joins the render thread: no more frame callbacks
  // Flutter may still hold the texture until unregistration completes; free the instance then.
  textures_->UnregisterTexture(inst->texture_id, [inst] { delete inst; });
  return true;
}

}  // namespace aiocad_viewport
