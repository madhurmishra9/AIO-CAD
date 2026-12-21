#ifndef FLUTTER_PLUGIN_OMNICAD_VIEWPORT_PLUGIN_H_
#define FLUTTER_PLUGIN_OMNICAD_VIEWPORT_PLUGIN_H_

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>

#include <memory>

namespace omnicad_viewport {

// M0: the Windows viewport (Filament offscreen + FlutterDesktopPixelBuffer) lands in M1.
// Until then every call answers "unsupported" and the app shows the viewport as unavailable
// (docs/KNOWN_GAPS.md G1).
class OmnicadViewportPlugin : public flutter::Plugin {
 public:
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar);

  OmnicadViewportPlugin() = default;
  ~OmnicadViewportPlugin() override = default;
  OmnicadViewportPlugin(const OmnicadViewportPlugin&) = delete;
  OmnicadViewportPlugin& operator=(const OmnicadViewportPlugin&) = delete;
};

}  // namespace omnicad_viewport

#endif  // FLUTTER_PLUGIN_OMNICAD_VIEWPORT_PLUGIN_H_
