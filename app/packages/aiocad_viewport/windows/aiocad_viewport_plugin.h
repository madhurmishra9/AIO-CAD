// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_
#define FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_

#include <flutter/encodable_value.h>
#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/texture_registrar.h>

#include <cstdint>
#include <map>
#include <memory>

namespace aiocad_viewport {

struct Instance;

// Windows glue for the AIO-CAD viewport (ADR-006): the engine renders offscreen (Vulkan), and
// each frame is copied into a FlutterDesktopPixelBuffer texture, as on Linux.
class AiocadViewportPlugin : public flutter::Plugin {
 public:
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar);

  explicit AiocadViewportPlugin(flutter::TextureRegistrar* textures);
  ~AiocadViewportPlugin() override;
  AiocadViewportPlugin(const AiocadViewportPlugin&) = delete;
  AiocadViewportPlugin& operator=(const AiocadViewportPlugin&) = delete;

 private:
  void HandleMethodCall(const flutter::MethodCall<flutter::EncodableValue>& call,
                        std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);
  void Create(const flutter::EncodableMap& args, flutter::MethodResult<flutter::EncodableValue>& result);
  void Resize(const flutter::EncodableMap& args, flutter::MethodResult<flutter::EncodableValue>& result);
  bool Dispose(int64_t handle);

  flutter::TextureRegistrar* textures_;
  std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>> channel_;
  std::map<int64_t, std::unique_ptr<Instance>> instances_;
  int64_t next_handle_ = 1;
};

}  // namespace aiocad_viewport

#endif  // FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_
