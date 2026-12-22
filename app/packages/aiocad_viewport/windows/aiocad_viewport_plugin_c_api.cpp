// SPDX-License-Identifier: GPL-3.0-or-later
#include "include/aiocad_viewport/aiocad_viewport_plugin_c_api.h"

#include <flutter/plugin_registrar_windows.h>

#include "aiocad_viewport_plugin.h"

void AiocadViewportPluginCApiRegisterWithRegistrar(
    FlutterDesktopPluginRegistrarRef registrar) {
  aiocad_viewport::AiocadViewportPlugin::RegisterWithRegistrar(
      flutter::PluginRegistrarManager::GetInstance()
          ->GetRegistrar<flutter::PluginRegistrarWindows>(registrar));
}
