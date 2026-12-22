//
//  Generated file. Do not edit.
//

// clang-format off

#include "generated_plugin_registrant.h"

#include <aiocad_viewport/aiocad_viewport_plugin.h>

void fl_register_plugins(FlPluginRegistry* registry) {
  g_autoptr(FlPluginRegistrar) aiocad_viewport_registrar =
      fl_plugin_registry_get_registrar_for_plugin(registry, "AiocadViewportPlugin");
  aiocad_viewport_plugin_register_with_registrar(aiocad_viewport_registrar);
}
