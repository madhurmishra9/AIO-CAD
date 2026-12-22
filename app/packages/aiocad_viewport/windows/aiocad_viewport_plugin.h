// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_
#define FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>

#include <memory>

namespace aiocad_viewport {

// M0: the Windows viewport (Filament offscreen + FlutterDesktopPixelBuffer) lands in M1.
// Until then every call answers "unsupported" and the app shows the viewport as unavailable
// (docs/KNOWN_GAPS.md G1).
class AiocadViewportPlugin : public flutter::Plugin {
 public:
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar);

  AiocadViewportPlugin() = default;
  ~AiocadViewportPlugin() override = default;
  AiocadViewportPlugin(const AiocadViewportPlugin&) = delete;
  AiocadViewportPlugin& operator=(const AiocadViewportPlugin&) = delete;
};

}  // namespace aiocad_viewport

#endif  // FLUTTER_PLUGIN_AIOCAD_VIEWPORT_PLUGIN_H_
