#include "include/omnicad_viewport/omnicad_viewport_plugin_c_api.h"

#include <flutter/plugin_registrar_windows.h>

#include "omnicad_viewport_plugin.h"

void OmnicadViewportPluginCApiRegisterWithRegistrar(
    FlutterDesktopPluginRegistrarRef registrar) {
  omnicad_viewport::OmnicadViewportPlugin::RegisterWithRegistrar(
      flutter::PluginRegistrarManager::GetInstance()
          ->GetRegistrar<flutter::PluginRegistrarWindows>(registrar));
}
