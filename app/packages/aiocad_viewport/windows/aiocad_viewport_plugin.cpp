// SPDX-License-Identifier: GPL-3.0-or-later
#include "aiocad_viewport_plugin.h"

#include <windows.h>

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>

#include <memory>

namespace aiocad_viewport {

// static
void AiocadViewportPlugin::RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar) {
  auto channel = std::make_unique<flutter::MethodChannel<flutter::EncodableValue>>(
      registrar->messenger(), "io.github.madhurmishra9.aiocad/viewport", &flutter::StandardMethodCodec::GetInstance());
  channel->SetMethodCallHandler([](const auto& call, auto result) {
    result->Error("unsupported", "The 3D viewport is not implemented on Windows yet (M1).");
  });
  auto plugin = std::make_unique<AiocadViewportPlugin>();
  // Keep the channel alive as long as the registrar.
  static std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>> keep;
  keep = std::move(channel);
  registrar->AddPlugin(std::move(plugin));
}

}  // namespace aiocad_viewport
