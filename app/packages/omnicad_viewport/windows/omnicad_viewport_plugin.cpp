#include "omnicad_viewport_plugin.h"

#include <windows.h>

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>

#include <memory>

namespace omnicad_viewport {

// static
void OmnicadViewportPlugin::RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar) {
  auto channel = std::make_unique<flutter::MethodChannel<flutter::EncodableValue>>(
      registrar->messenger(), "dev.omnicad/viewport", &flutter::StandardMethodCodec::GetInstance());
  channel->SetMethodCallHandler([](const auto& call, auto result) {
    result->Error("unsupported", "The 3D viewport is not implemented on Windows yet (M1).");
  });
  auto plugin = std::make_unique<OmnicadViewportPlugin>();
  // Keep the channel alive as long as the registrar.
  static std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>> keep;
  keep = std::move(channel);
  registrar->AddPlugin(std::move(plugin));
}

}  // namespace omnicad_viewport
